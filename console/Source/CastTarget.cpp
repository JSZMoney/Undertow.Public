#include "CastTarget.h"

#include <cerrno>
#include <deque>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

using upnp::now;
using upnp::sendAll;
using upnp::sendFlags;

namespace
{
constexpr const char* pcmMime = "audio/L16;rate=44100;channels=2";
constexpr const char* pcmFeatures = "DLNA.ORG_PN=LPCM;DLNA.ORG_OP=00;DLNA.ORG_CI=1;"
                                    "DLNA.ORG_FLAGS=01700000000000000000000000000000";
constexpr const char* wavFeatures = "DLNA.ORG_OP=00;DLNA.ORG_CI=1;DLNA.ORG_FLAGS=01700000000000000000000000000000";
constexpr double streamRate = 44100.0;
}

std::vector<float> probe::make (double sampleRate)
{
    std::vector<float> out ((size_t) (length * sampleRate), 0.0f);
    constexpr double chirp = 0.15, low = 800.0, high = 4000.0;
    for (const double start : { 0.0, 0.7, 1.6 })
        for (int i = 0; i < (int) (chirp * sampleRate); ++i)
        {
            const double t = i / sampleRate, edge = juce::jmin (1.0, t / 0.01, (chirp - t) / 0.01);
            const double phase = juce::MathConstants<double>::twoPi * (low * t + (high - low) * t * t / (2.0 * chirp));
            out[(size_t) (start * sampleRate) + (size_t) i] = (float) (0.35 * edge * std::sin (phase));
        }
    return out;
}

double probe::find (const std::vector<float>& recording, double sampleRate, double& confidence)
{
    confidence = 0.0;
    const auto wanted = make (sampleRate);
    if (recording.size() <= wanted.size())
        return 0.0;

    int order = 1;
    while ((size_t) (1 << order) < recording.size() + wanted.size())
        ++order;
    const auto size = (size_t) (1 << order);
    juce::dsp::FFT fft (order);
    std::vector<float> a (size * 2, 0.0f), b (size * 2, 0.0f);
    std::copy (recording.begin(), recording.end(), a.begin());
    std::copy (wanted.begin(), wanted.end(), b.begin());
    fft.performRealOnlyForwardTransform (a.data());
    fft.performRealOnlyForwardTransform (b.data());

    for (size_t k = 0; k <= size / 2; ++k)
    {
        const double hz = (double) k * sampleRate / (double) size;
        std::complex<float> x (a[2 * k], a[2 * k + 1]), y (b[2 * k], b[2 * k + 1]);
        auto z = hz > 700.0 && hz < 4300.0 ? x * std::conj (y) : std::complex<float>();
        const float m = std::abs (x);
        if (m > 1.0e-9f)
            z /= m;
        a[2 * k] = z.real();
        a[2 * k + 1] = z.imag();
        if (k > 0 && k < size / 2)
        {
            a[2 * (size - k)] = z.real();
            a[2 * (size - k) + 1] = -z.imag();
        }
    }
    fft.performRealOnlyInverseTransform (a.data());

    const size_t lags = recording.size() - wanted.size();
    size_t best = 0;
    double sum = 0.0;
    for (size_t i = 0; i < lags; ++i)
    {
        sum += (double) a[i] * a[i];
        if (std::abs (a[i]) > std::abs (a[best]))
            best = i;
    }
    const double level = std::sqrt (sum / (double) lags);
    confidence = level > 0.0 ? std::abs (a[best]) / level : 0.0;
    const size_t back = (size_t) (0.03 * sampleRate), from = best > back ? best - back : 0;
    for (size_t i = from; i < best; ++i)
        if (std::abs (a[i]) > 0.5f * std::abs (a[best]))
            return (double) i / sampleRate;
    return (double) best / sampleRate;
}

class CastTarget::Server final : public juce::Thread
{
public:
    Server (CastTarget& s, const juce::String& onlyHost, const juce::String& localIp, int fixedPort, Format f)
        : Thread ("Cast stream"), owner (s), host (onlyHost), ip (localIp), port (fixedPort), format (f),
          route ("/" + juce::Uuid().toString() + (f == Format::pcm ? ".pcm" : ".wav"))
    {
    }

    ~Server() override { stopThread (4000); }

    bool open()
    {
        return ip.isNotEmpty() && listener.createListener (port, ip) && startThread (Priority::high);
    }

    juce::String url (const juce::String& h) const { return "http://" + (h.isNotEmpty() ? h : ip) + ":" + juce::String (listener.getBoundPort()) + route; }
    void accepted() { acceptedAt = now(); }

    void run() override
    {
        while (! threadShouldExit())
        {
            if (listener.waitUntilReady (true, client != nullptr ? 0 : 50) == 1)
                if (std::unique_ptr<juce::StreamingSocket> c { listener.waitForNextConnection() })
                    if (host.isEmpty() || c->getHostName() == host)
                        answer (std::move (c));

            if (client != nullptr)
            {
                pump();
                wait (5);
                continue;
            }

            const double t = now();
            if (lostAt > 0.0 && t - lostAt > 5.0)
            {
                owner.state = State::idle;
                break;
            }
            if (lostAt == 0.0 && acceptedAt > 0.0 && t - acceptedAt > 20.0)
            {
                owner.fail (owner.getName() + " took the request but never asked for the audio. Check that the Mac's "
                            "firewall allows Undertow Rack, and that UPnP is on in your router's settings.");
                break;
            }
        }
        drop();
        listener.close();
    }

private:
    void answer (std::unique_ptr<juce::StreamingSocket> c)
    {
        juce::String request;
        const double deadline = now() + 1.0;
        while (! request.contains ("\r\n\r\n"))
        {
            char chunk[1024];
            if (threadShouldExit() || now() > deadline || request.length() > 8192)
                return;
            const int ready = c->waitUntilReady (true, 50);
            if (ready == 0)
                continue;
            const int got = ready > 0 ? c->read (chunk, sizeof (chunk), false) : -1;
            if (got <= 0)
                return;
            request << juce::String::fromUTF8 (chunk, got);
        }

        const auto words = juce::StringArray::fromTokens (request.upToFirstOccurrenceOf ("\r\n", false, false), " ", {});
        if (words.size() < 2 || words[1] != route || (words[0] != "GET" && words[0] != "HEAD"))
        {
            sendAll (*c, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            return;
        }

        juce::String head;
        head << "HTTP/1.1 200 OK\r\nContent-Type: " << (format == Format::pcm ? pcmMime : "audio/wav") << "\r\nConnection: close\r\n"
             << "contentFeatures.dlna.org: " << (format == Format::pcm ? pcmFeatures : wavFeatures)
             << "\r\ntransferMode.dlna.org: Streaming\r\n\r\n";
        if (! sendAll (*c, head) || words[0] == "HEAD")
            return;

        const int fd = c->getRawSocketHandle(), one = 1, buffer = 65536;
        setsockopt (fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof (one));
        setsockopt (fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof (buffer));

        client = std::move (c);
        pending.clear();
        sent = 0;
        if (format == Format::wav)
            writeWavHeader();
        delayed.clear();
        level = owner.gain.load();
        probeAt = -1;
        skip = 0;
        inL.clear();
        inR.clear();
        owner.fifo.finishedRead (owner.fifo.getNumReady());
        owner.framesOut = 0;
        owner.trim = 0.0;
        owner.jump = 0.0;
        ++owner.connection;
        lastAudio = lastTick = now();
        lostAt = 0.0;
        owner.wanted = true;
        owner.state = State::live;
    }

    void drop()
    {
        owner.wanted = false;
        client.reset();
    }

    void pump()
    {
        if (pending.size() - sent < 32768)
            convert();

        const int fd = client->getRawSocketHandle();
        char peek;
        bool gone = recv (fd, &peek, 1, MSG_PEEK | MSG_DONTWAIT) == 0;
        while (! gone && sent < pending.size())
        {
            const auto n = send (fd, pending.data() + sent, pending.size() - sent, sendFlags (fd) | MSG_DONTWAIT);
            if (n > 0)
                sent += (size_t) n;
            else if (n < 0 && errno == EINTR)
                continue;
            else
            {
                gone = n < 0 && errno != EAGAIN && errno != EWOULDBLOCK;
                break;
            }
        }
        if (sent == pending.size())
        {
            pending.clear();
            sent = 0;
        }
        if (gone)
        {
            drop();
            lostAt = now();
        }
    }

    void convert()
    {
        const double t = now(), rate = owner.rate.load();
        if (! juce::exactlyEqual (rate, currentRate))
        {
            currentRate = rate;
            resampleL.reset();
            resampleR.reset();
            inL.clear();
            inR.clear();
        }

        int ready = owner.fifo.getNumReady();
        if (ready > (int) (rate * 0.75))
        {
            owner.fifo.finishedRead (ready - (int) (rate * 0.05));
            ready = owner.fifo.getNumReady();
        }
        if (ready > 0)
        {
            const auto scope = owner.fifo.read (ready);
            scope.forEach ([this] (int i) {
                inL.push_back (owner.fifoL[(size_t) i]);
                inR.push_back (owner.fifoR[(size_t) i]);
            });
            lastAudio = t;

            const double ratio = rate / streamRate * (1.0 + owner.trim.load());
            const int count = (int) (((double) inL.size() - 2.0) / ratio);
            if (count > 0)
            {
                outL.resize ((size_t) count);
                outR.resize ((size_t) count);
                const int used = juce::jmin (resampleL.process (ratio, inL.data(), outL.data(), count), (int) inL.size());
                resampleR.process (ratio, inR.data(), outR.data(), count);
                inL.erase (inL.begin(), inL.begin() + used);
                inR.erase (inR.begin(), inR.begin() + used);
                emit (outL.data(), outR.data(), count);
            }
        }
        else if (t - lastAudio > 0.25)
        {
            const auto frames = (size_t) juce::jlimit (0.0, streamRate * 0.25, (t - lastTick) * streamRate);
            outL.assign (frames, 0.0f);
            outR.assign (frames, 0.0f);
            emit (outL.data(), outR.data(), (int) frames);
        }
        lastTick = t;
    }

    void emit (float* l, float* r, int n)
    {
        if (owner.probeWanted.exchange (false))
        {
            probeSignal = probe::make (streamRate);
            probeAt = 0;
            owner.probeSentAt = now() - n / streamRate;
        }
        if (probeAt >= 0)
        {
            const int quiet = (int) probeSignal.size() + (int) (streamRate * 0.5);
            for (int i = 0; i < n && probeAt < quiet; ++i, ++probeAt)
                l[i] = r[i] = probeAt < (int) probeSignal.size() ? probeSignal[(size_t) probeAt] : 0.0f;
            if (probeAt >= quiet)
                probeAt = -1;
        }

        const auto target = (size_t) (juce::jlimit (0.0, 15.0, owner.hold.load()) * streamRate);
        while (delayed.size() < target)
            delayed.push_back ({ 0.0f, 0.0f });
        while (delayed.size() > target)
            delayed.pop_front();
        if (const double move = owner.jump.exchange (0.0); move > 0.0)
            skip += (int) (move * streamRate);
        else if (move < 0.0)
            for (int i = (int) (-move * streamRate); --i >= 0;)
            {
                put (0.0f);
                put (0.0f);
                ++owner.framesOut;
            }
        const float wantedLevel = owner.gain.load();
        for (int i = 0; i < n; ++i)
        {
            if (skip > 0)
            {
                --skip;
                continue;
            }
            ++owner.framesOut;
            delayed.push_back ({ l[i], r[i] });
            level += (wantedLevel - level) * 0.002f;
            put (delayed.front().first * level);
            put (delayed.front().second * level);
            delayed.pop_front();
        }
    }

    void put (float v)
    {
        const auto s = (juce::uint16) (juce::int16) juce::roundToInt (juce::jlimit (-1.0f, 1.0f, v) * 32767.0f);
        const auto high = (juce::uint8) (s >> 8), low = (juce::uint8) (s & 255);
        pending.push_back (format == Format::pcm ? high : low);
        pending.push_back (format == Format::pcm ? low : high);
    }

    void writeWavHeader()
    {
        juce::MemoryOutputStream m;
        m.write ("RIFF", 4);
        m.writeInt (-1);
        m.write ("WAVEfmt ", 8);
        m.writeInt (16);
        m.writeShort (1);
        m.writeShort (2);
        m.writeInt ((int) streamRate);
        m.writeInt ((int) streamRate * 4);
        m.writeShort (4);
        m.writeShort (16);
        m.write ("data", 4);
        m.writeInt (-1);
        const auto* d = static_cast<const juce::uint8*> (m.getData());
        pending.assign (d, d + m.getDataSize());
    }

    CastTarget& owner;
    const juce::String host, ip;
    const int port;
    const Format format;
    const juce::String route;
    juce::StreamingSocket listener;
    std::unique_ptr<juce::StreamingSocket> client;
    std::atomic<double> acceptedAt { 0.0 };
    double lostAt = 0.0, lastAudio = 0.0, lastTick = 0.0, currentRate = 0.0;
    std::vector<juce::uint8> pending;
    size_t sent = 0;
    std::vector<float> inL, inR, outL, outR, probeSignal;
    std::deque<std::pair<float, float>> delayed;
    int probeAt = -1, skip = 0;
    float level = 1.0f;
    juce::WindowedSincInterpolator resampleL, resampleR;
};

class CastTarget::Tracker final : public juce::Thread
{
public:
    explicit Tracker (CastTarget& t) : Thread ("Cast timing"), owner (t) { startThread(); }
    ~Tracker() override { stopThread (8000); }

    void run() override
    {
        while (! threadShouldExit())
        {
            if (! owner.isPulling() || owner.connection.load() != seen)
            {
                seen = owner.connection.load();
                forget();
                wait (owner.isPulling() ? 4000 : 250);
                continue;
            }
            const double found = measure();
            if (found >= 0.0 && owner.isPulling() && owner.connection.load() == seen)
                follow (found);
            wait (base < 0.0 || astray > 0 ? 1000 : 8000);
        }
    }

private:
    void forget()
    {
        recent.clear();
        base = -1.0;
        learned = 0.0;
        astray = 0;
        owner.tracking = false;
        owner.drift = 0.0;
        owner.lag = -1.0;
    }

    double measure()
    {
        upnp::Device d;
        {
            const juce::ScopedLock sl (owner.lock);
            d = owner.playing;
        }
        if (! d.canPlay())
            return -1.0;
        double best = 1.0e9;
        const double end = now() + 1.25;
        int good = 0;
        while (! threadShouldExit() && owner.isPulling() && now() < end)
        {
            const double before = sent(), started = now();
            juce::String problem;
            const auto reply = upnp::soap (d, upnp::avTransport, "GetPositionInfo", "<InstanceID>0</InstanceID>", 800, problem);
            if (now() - started > 0.25 || reply == nullptr)
            {
                wait (60);
                continue;
            }
            const auto parts = juce::StringArray::fromTokens (upnp::textOf (*reply, "RelTime"), ":", {});
            if (parts.size() != 3 || ! parts[2].containsOnly ("0123456789."))
                return -1.0;
            const double played = parts[0].getIntValue() * 3600 + parts[1].getIntValue() * 60 + parts[2].getDoubleValue();
            if (played > 0.0)
            {
                best = juce::jmin (best, (before + sent()) * 0.5 - played);
                ++good;
            }
            wait (50);
        }
        return good >= 5 && best > -5.0 && best < 20.0 ? best + 5.0 : -1.0;
    }

    double sent() const { return ((double) owner.framesOut.load()) / streamRate + owner.fifo.getNumReady() / owner.rate.load(); }

    void follow (double found)
    {
        recent.push_back (found);
        if (recent.size() > 5)
            recent.erase (recent.begin());
        auto sorted = recent;
        std::sort (sorted.begin(), sorted.end());
        const double middle = sorted[sorted.size() / 2];
        owner.lag = middle;
        if (owner.referenceChanged.exchange (false))
            base = -1.0;
        if (base < 0.0)
        {
            if (recent.size() < 4 || sorted.back() - sorted.front() > 0.2)
                return;
            const double calibrated = owner.reference.load();
            base = calibrated >= 0.0 && std::abs (middle - calibrated) < 1.0 ? calibrated : middle;
            owner.tracking = true;
        }
        astray = std::abs (found - base) > 0.25 ? astray + 1 : 0;
        if (astray >= 3)
        {
            const auto last = std::minmax_element (recent.end() - 3, recent.end());
            if (*last.second - *last.first < 0.15)
            {
                owner.trim = learned;
                owner.jump = (*last.first + *last.second) * 0.5 - base;
                recent.clear();
                astray = 0;
                wait (3000);
            }
            return;
        }
        if (astray > 0)
            return;
        const double off = middle - base;
        owner.drift = off;
        if (std::abs (off) < 0.15)
            learned = juce::jlimit (-0.002, 0.002, learned + off * 9.0 / 6000.0);
        owner.trim = juce::jlimit (-0.003, 0.003, off / 40.0 + learned);
    }

    CastTarget& owner;
    std::vector<double> recent;
    double base = -1.0, learned = 0.0;
    int seen = -1, astray = 0;
};

CastTarget::CastTarget() : fifoL ((size_t) fifoSize), fifoR ((size_t) fifoSize) {}
CastTarget::~CastTarget() = default;
void CastTarget::closeServer() { server.reset(); }

void CastTarget::prepareToQuit()
{
    quit = true;
    if (tracker != nullptr)
    {
        tracker->signalThreadShouldExit();
        tracker->notify();
    }
}

void CastTarget::shutdown()
{
    quit = true;
    tracker.reset();
    stop();
    finder.removeAllJobs (true, 8000);
    while (control.getNumJobs() > 0)
        juce::Thread::sleep (10);
    server.reset();
}

void CastTarget::capture (const float* l, const float* r, int n) noexcept
{
    if (! wanted.load (std::memory_order_relaxed))
        return;
    const auto scope = fifo.write (n);
    if (scope.blockSize1 > 0)
    {
        std::copy_n (l, scope.blockSize1, fifoL.data() + scope.startIndex1);
        std::copy_n (r, scope.blockSize1, fifoR.data() + scope.startIndex1);
    }
    if (scope.blockSize2 > 0)
    {
        std::copy_n (l + scope.blockSize1, scope.blockSize2, fifoL.data() + scope.startIndex2);
        std::copy_n (r + scope.blockSize1, scope.blockSize2, fifoR.data() + scope.startIndex2);
    }
}

bool CastTarget::isActive() const
{
    const auto s = state.load();
    return s == State::connecting || s == State::waiting || s == State::live;
}

juce::String CastTarget::getName() const
{
    const juce::ScopedLock sl (lock);
    return currentName;
}

juce::String CastTarget::getError() const
{
    const juce::ScopedLock sl (lock);
    return error;
}

void CastTarget::clearError()
{
    auto expected = State::failed;
    state.compare_exchange_strong (expected, State::idle);
}

void CastTarget::fail (const juce::String& why)
{
    {
        const juce::ScopedLock sl (lock);
        error = why;
    }
    state = State::failed;
}

void CastTarget::setPlaying (const upnp::Device& d)
{
    const juce::ScopedLock sl (lock);
    playing = d;
}

void CastTarget::setName (const juce::String& name)
{
    const juce::ScopedLock sl (lock);
    currentName = name;
}

bool CastTarget::openServer (const juce::String& onlyHost, const juce::String& localIp, int port, Format format)
{
    server = std::make_unique<Server> (*this, onlyHost, localIp, port, format);
    return server->open();
}

juce::String CastTarget::streamUrl (const juce::String& host) const { return server != nullptr ? server->url (host) : juce::String(); }

void CastTarget::accepted()
{
    auto expected = State::connecting;
    state.compare_exchange_strong (expected, State::waiting);
    if (server != nullptr)
        server->accepted();
}

void CastTarget::begin (const juce::String& name)
{
    setName (name);
    if (tracker == nullptr)
        tracker = std::make_unique<Tracker> (*this);
    const int ticket = ++tickets;
    state = State::connecting;
    control.addJob ([this, ticket] {
        const auto cancelled = [this, ticket] { return tickets.load() != ticket || quit; };
        if (cancelled())
            return;
        server.reset();
        state = State::connecting;
        connect (cancelled);
        if (state.load() == State::failed)
            server.reset();
    });
}

void CastTarget::stop()
{
    const int ticket = ++tickets;
    wanted = false;
    state = State::idle;
    control.addJob ([this, ticket] {
        disconnect();
        server.reset();
        if (tickets.load() == ticket)
            state = State::idle;
    });
}
