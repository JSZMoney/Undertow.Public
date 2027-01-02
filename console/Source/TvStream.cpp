#include "TvStream.h"

#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

namespace
{
constexpr const char* avTransport = "urn:schemas-upnp-org:service:AVTransport:1";
constexpr const char* mediaRenderer = "urn:schemas-upnp-org:device:MediaRenderer:1";
constexpr const char* streamMime = "audio/L16;rate=44100;channels=2";
constexpr const char* streamFeatures = "DLNA.ORG_PN=LPCM;DLNA.ORG_OP=00;DLNA.ORG_CI=1;"
                                       "DLNA.ORG_FLAGS=01700000000000000000000000000000";
constexpr double streamRate = 44100.0;
constexpr int bytesPerFrame = 4;
constexpr size_t maxReply = 1 << 20;

using Clock = juce::Time;
double now() { return Clock::getMillisecondCounterHiRes() * 0.001; }

struct Address
{
    juce::String host, path;
    int port = 80;
};

bool parseUrl (const juce::String& url, Address& a)
{
    if (! url.startsWithIgnoreCase ("http://"))
        return false;
    const auto rest = url.substring (7);
    const auto authority = rest.upToFirstOccurrenceOf ("/", false, false);
    a.path = rest.containsChar ('/') ? "/" + rest.fromFirstOccurrenceOf ("/", false, false) : "/";
    a.host = authority.upToFirstOccurrenceOf (":", false, false);
    a.port = authority.containsChar (':') ? authority.fromFirstOccurrenceOf (":", false, false).getIntValue() : 80;
    return a.host.isNotEmpty() && a.port > 0 && a.port < 65536
           && ! url.containsAnyOf ("\r\n ");
}

juce::String localAddressOf (const juce::StreamingSocket& s)
{
    sockaddr_in a {};
    socklen_t size = sizeof (a);
    char text[INET_ADDRSTRLEN] {};
    if (getsockname (s.getRawSocketHandle(), reinterpret_cast<sockaddr*> (&a), &size) != 0
        || inet_ntop (AF_INET, &a.sin_addr, text, sizeof (text)) == nullptr)
        return {};
    return text;
}

int sendFlags (int fd)
{
   #if JUCE_MAC
    const int one = 1;
    setsockopt (fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof (one));
    return 0;
   #else
    juce::ignoreUnused (fd);
    return MSG_NOSIGNAL;
   #endif
}

bool sendAll (const juce::StreamingSocket& s, const juce::String& text)
{
    const int fd = s.getRawSocketHandle(), flags = sendFlags (fd) | MSG_DONTWAIT;
    const auto* data = text.toRawUTF8();
    size_t left = text.getNumBytesAsUTF8();
    const double deadline = now() + 3.0;
    while (left > 0 && now() < deadline)
    {
        const auto n = send (fd, data, left, flags);
        if (n > 0)
        {
            data += n;
            left -= (size_t) n;
        }
        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            juce::Thread::sleep (5);
        else
            return false;
    }
    return left == 0;
}

juce::String unchunk (const std::string& body)
{
    std::string out;
    size_t at = 0;
    for (;;)
    {
        const auto line = body.find ("\r\n", at);
        if (line == std::string::npos)
            break;
        const auto size = std::strtoul (body.substr (at, line - at).c_str(), nullptr, 16);
        if (size == 0 || size > maxReply || line + 2 + size > body.size())
            break;
        out += body.substr (line + 2, size);
        at = line + 2 + size + 2;
    }
    return juce::String::fromUTF8 (out.data(), (int) out.size());
}

int httpRequest (const Address& a, const juce::String& method, const juce::String& headers,
                 const juce::String& body, int timeoutMs, juce::String& reply, juce::String* localIp = nullptr)
{
    juce::StreamingSocket s;
    if (! s.connect (a.host, a.port, juce::jmin (timeoutMs, 4000)))
        return 0;
    if (localIp != nullptr)
        *localIp = localAddressOf (s);

    juce::String head;
    head << method << " " << a.path << " HTTP/1.1\r\nHost: " << a.host << ":" << a.port
         << "\r\nConnection: close\r\n" << headers;
    if (method == "POST")
        head << "Content-Length: " << (int) body.getNumBytesAsUTF8() << "\r\n";
    const auto message = head + "\r\n" + body;
    if (! sendAll (s, message))
        return 0;

    juce::MemoryBlock data;
    const double deadline = now() + timeoutMs * 0.001;
    while (now() < deadline && data.getSize() < maxReply)
    {
        const int ready = s.waitUntilReady (true, 200);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        char chunk[4096];
        const int got = s.read (chunk, sizeof (chunk), false);
        if (got <= 0)
            break;
        data.append (chunk, (size_t) got);

        const auto text = data.toString();
        const auto head1 = text.upToFirstOccurrenceOf ("\r\n\r\n", true, false);
        if (const int at = head1.indexOfIgnoreCase ("\r\nContent-Length:"); at >= 0 && head1.endsWith ("\r\n\r\n"))
            if ((int) data.getSize() >= (int) head1.getNumBytesAsUTF8() + head1.substring (at + 17).trimStart().getIntValue())
                break;
    }

    const auto text = data.toString();
    const auto replyHead = text.upToFirstOccurrenceOf ("\r\n\r\n", false, false);
    reply = text.fromFirstOccurrenceOf ("\r\n\r\n", false, false);
    if (replyHead.containsIgnoreCase ("Transfer-Encoding: chunked"))
        reply = unchunk (reply.toStdString());
    return replyHead.fromFirstOccurrenceOf (" ", false, false).getIntValue();
}

const juce::XmlElement* findTag (const juce::XmlElement& e, const juce::String& tag)
{
    if (e.getTagNameWithoutNamespace() == tag)
        return &e;
    for (auto* c : e.getChildIterator())
        if (auto* found = findTag (*c, tag))
            return found;
    return nullptr;
}

juce::String textOf (const juce::XmlElement& e, const juce::String& tag)
{
    const auto* found = findTag (e, tag);
    return found != nullptr ? found->getAllSubText().trim() : juce::String();
}

const juce::XmlElement* findService (const juce::XmlElement& e)
{
    if (e.getTagNameWithoutNamespace() == "service" && textOf (e, "serviceType") == avTransport)
        return &e;
    for (auto* c : e.getChildIterator())
        if (auto* found = findService (*c))
            return found;
    return nullptr;
}

bool describe (const juce::String& location, TvStream::Device& d, juce::String* localIp = nullptr)
{
    Address a;
    juce::String reply;
    if (! parseUrl (location, a) || httpRequest (a, "GET", {}, {}, 4000, reply, localIp) != 200)
        return false;
    const auto xml = juce::parseXML (reply);
    const auto* service = xml != nullptr ? findService (*xml) : nullptr;
    if (service == nullptr)
        return false;

    auto path = textOf (*service, "controlURL");
    Address c;
    if (parseUrl (path, c))
        path = c.path;
    else if (! path.startsWithChar ('/'))
        path = a.path.upToLastOccurrenceOf ("/", true, false) + path;
    if (path.containsAnyOf ("\r\n "))
        return false;

    d.name = textOf (*xml, "friendlyName");
    if (d.name.isEmpty())
        d.name = a.host;
    d.location = location;
    d.host = a.host;
    d.port = a.port;
    d.control = path;
    return true;
}

juce::String escaped (const juce::String& s)
{
    return s.replace ("&", "&amp;").replace ("<", "&lt;").replace (">", "&gt;").replace ("\"", "&quot;");
}

bool soap (const TvStream::Device& d, const juce::String& action, const juce::String& args, int timeoutMs, juce::String& problem)
{
    juce::String body, headers, reply;
    body << "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
            "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:"
         << action << " xmlns:u=\"" << avTransport << "\"><InstanceID>0</InstanceID>" << args
         << "</u:" << action << "></s:Body></s:Envelope>";
    headers << "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPACTION: \"" << avTransport << "#" << action << "\"\r\n";

    Address a;
    a.host = d.host;
    a.port = d.port;
    a.path = d.control;
    const int status = httpRequest (a, "POST", headers, body, timeoutMs, reply);
    if (status == 200)
        return true;
    if (status == 0)
    {
        problem = d.name + " didn't answer.";
        return false;
    }
    const auto xml = juce::parseXML (reply);
    const auto code = xml != nullptr ? textOf (*xml, "errorCode") : juce::String();
    problem = d.name + " refused the stream (error " + (code.isNotEmpty() ? code : juce::String (status)) + ").";
    return false;
}
}

class TvStream::Server final : public juce::Thread
{
public:
    Server (TvStream& s, const juce::String& tvHost, const juce::String& localIp)
        : Thread ("TV stream"), owner (s), host (tvHost), ip (localIp),
          route ("/" + juce::Uuid().toString() + ".pcm")
    {
    }

    ~Server() override { stopThread (4000); }

    bool open()
    {
        return ip.isNotEmpty() && listener.createListener (0, ip) && startThread (Priority::high);
    }

    juce::String url() const { return "http://" + ip + ":" + juce::String (listener.getBoundPort()) + route; }
    void tvAccepted() { acceptedAt = now(); }

    void run() override
    {
        while (! threadShouldExit())
        {
            if (listener.waitUntilReady (true, client != nullptr ? 0 : 50) == 1)
                if (std::unique_ptr<juce::StreamingSocket> c { listener.waitForNextConnection() })
                    if (c->getHostName() == host)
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
                owner.fail ("The TV took the request but never asked for the audio. Check that the Mac's firewall "
                            "allows Undertow Rack.");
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
        head << "HTTP/1.1 200 OK\r\nContent-Type: " << streamMime << "\r\nConnection: close\r\n"
             << "contentFeatures.dlna.org: " << streamFeatures << "\r\ntransferMode.dlna.org: Streaming\r\n\r\n";
        if (! sendAll (*c, head) || words[0] == "HEAD")
            return;

        const int fd = c->getRawSocketHandle(), one = 1, buffer = 65536;
        setsockopt (fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof (one));
        setsockopt (fd, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof (buffer));

        client = std::move (c);
        pending.clear();
        sent = 0;
        inL.clear();
        inR.clear();
        owner.fifo.finishedRead (owner.fifo.getNumReady());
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

            const double ratio = rate / streamRate;
            const int count = (int) (((double) inL.size() - 2.0) / ratio);
            if (count > 0)
            {
                outL.resize ((size_t) count);
                outR.resize ((size_t) count);
                int used = count;
                if (juce::approximatelyEqual (ratio, 1.0))
                {
                    std::copy_n (inL.begin(), count, outL.begin());
                    std::copy_n (inR.begin(), count, outR.begin());
                }
                else
                {
                    used = resampleL.process (ratio, inL.data(), outL.data(), count);
                    resampleR.process (ratio, inR.data(), outR.data(), count);
                }
                used = juce::jmin (used, (int) inL.size());
                inL.erase (inL.begin(), inL.begin() + used);
                inR.erase (inR.begin(), inR.begin() + used);
                for (int i = 0; i < count; ++i)
                {
                    put (outL[(size_t) i]);
                    put (outR[(size_t) i]);
                }
            }
        }
        else if (t - lastAudio > 0.25)
        {
            const auto frames = (size_t) juce::jlimit (0.0, streamRate * 0.25, (t - lastTick) * streamRate);
            pending.insert (pending.end(), frames * bytesPerFrame, 0);
        }
        lastTick = t;
    }

    void put (float v)
    {
        const auto s = (juce::uint16) (juce::int16) juce::roundToInt (juce::jlimit (-1.0f, 1.0f, v) * 32767.0f);
        pending.push_back ((juce::uint8) (s >> 8));
        pending.push_back ((juce::uint8) (s & 255));
    }

    TvStream& owner;
    const juce::String host, ip, route;
    juce::StreamingSocket listener;
    std::unique_ptr<juce::StreamingSocket> client;
    std::atomic<double> acceptedAt { 0.0 };
    double lostAt = 0.0, lastAudio = 0.0, lastTick = 0.0, currentRate = 0.0;
    std::vector<juce::uint8> pending;
    size_t sent = 0;
    std::vector<float> inL, inR, outL, outR;
    juce::WindowedSincInterpolator resampleL, resampleR;
};

TvStream::TvStream() : fifoL ((size_t) fifoSize), fifoR ((size_t) fifoSize) {}

TvStream::~TvStream()
{
    quitting = true;
    stop();
    finder.removeAllJobs (true, 6000);
    while (control.getNumJobs() > 0)
        juce::Thread::sleep (10);
    server.reset();
}

void TvStream::capture (const float* l, const float* r, int n) noexcept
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

bool TvStream::isActive() const
{
    const auto s = state.load();
    return s == State::connecting || s == State::waiting || s == State::live;
}

std::vector<TvStream::Device> TvStream::getDevices() const
{
    const juce::ScopedLock sl (lock);
    return devices;
}

juce::String TvStream::getName() const
{
    const juce::ScopedLock sl (lock);
    return currentName;
}

juce::String TvStream::getError() const
{
    const juce::ScopedLock sl (lock);
    return error;
}

void TvStream::clearError()
{
    auto expected = State::failed;
    state.compare_exchange_strong (expected, State::idle);
}

void TvStream::fail (const juce::String& why)
{
    {
        const juce::ScopedLock sl (lock);
        error = why;
    }
    state = State::failed;
}

void TvStream::search()
{
    if (! searching.exchange (true))
        finder.addJob ([this] { runSearch(); });
}

void TvStream::runSearch()
{
    std::vector<std::unique_ptr<juce::DatagramSocket>> sockets;
    for (const auto& address : juce::IPAddress::getAllAddresses (false))
    {
        const auto ip = address.toString();
        if (ip.startsWith ("127.") || ip.startsWith ("169.254.") || address.isNull())
            continue;
        auto s = std::make_unique<juce::DatagramSocket>();
        if (! s->bindToPort (0, ip))
            continue;
        in_addr from {};
        inet_pton (AF_INET, ip.toRawUTF8(), &from);
        setsockopt (s->getRawSocketHandle(), IPPROTO_IP, IP_MULTICAST_IF, &from, sizeof (from));
        sockets.push_back (std::move (s));
    }

    juce::String message;
    message << "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: "
            << mediaRenderer << "\r\n\r\n";

    juce::StringArray locations;
    const double end = now() + 4.0;
    double resend = 0.0;
    while (! quitting && now() < end)
    {
        if (now() >= resend)
        {
            for (auto& s : sockets)
                s->write ("239.255.255.250", 1900, message.toRawUTF8(), (int) message.getNumBytesAsUTF8());
            resend = now() + 1.5;
        }
        for (auto& s : sockets)
            while (s->waitUntilReady (true, 20) == 1)
            {
                char data[4096];
                const int got = s->read (data, sizeof (data), false);
                if (got <= 0)
                    break;
                for (const auto& line : juce::StringArray::fromLines (juce::String::fromUTF8 (data, got)))
                    if (line.startsWithIgnoreCase ("location:"))
                        locations.addIfNotAlreadyThere (line.fromFirstOccurrenceOf (":", false, false).trim());
            }
        juce::Thread::sleep (20);
    }

    std::vector<Device> found;
    for (const auto& location : locations)
    {
        Device d;
        if (! quitting && found.size() < 16 && describe (location, d))
            found.push_back (d);
    }
    {
        const juce::ScopedLock sl (lock);
        devices = std::move (found);
    }
    searching = false;
}

void TvStream::start (const juce::String& location, const juce::String& name)
{
    {
        const juce::ScopedLock sl (lock);
        currentName = name;
    }
    const int ticket = ++tickets;
    state = State::connecting;
    control.addJob ([this, location, ticket] { runStart (location, ticket); });
}

void TvStream::stop()
{
    const int ticket = ++tickets;
    wanted = false;
    state = State::idle;
    control.addJob ([this, ticket] { runStop (ticket); });
}

void TvStream::runStop (int ticket)
{
    const bool running = server != nullptr;
    server.reset();
    if (tickets.load() == ticket)
        state = State::idle;
    Device d;
    {
        const juce::ScopedLock sl (lock);
        d = current;
        current = {};
    }
    juce::String ignored;
    if (running && d.host.isNotEmpty())
        soap (d, "Stop", {}, 2000, ignored);
}

void TvStream::runStart (const juce::String& location, int ticket)
{
    server.reset();
    auto cancelled = [this, ticket] { return tickets.load() != ticket || quitting; };
    auto failed = [&] (const juce::String& why) {
        server.reset();
        if (! cancelled())
            fail (why);
    };
    if (cancelled())
        return;
    state = State::connecting;

    Device d;
    juce::String localIp, problem;
    if (! describe (location, d, &localIp))
        return failed ("Couldn't reach " + getName() + ". Check that it's on and on the same network as this Mac, "
                       "then look for TVs again.");

    server = std::make_unique<Server> (*this, d.host, localIp);
    if (! server->open())
        return failed ("Couldn't open a port for the stream.");
    {
        const juce::ScopedLock sl (lock);
        current = d;
        currentName = d.name;
    }

    juce::String meta, args;
    const auto url = server->url();
    meta << "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
            "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">"
            "<item id=\"0\" parentID=\"-1\" restricted=\"1\"><dc:title>Undertow Rack</dc:title>"
            "<upnp:class>object.item.audioItem.musicTrack</upnp:class><res protocolInfo=\"http-get:*:"
         << streamMime << ":" << streamFeatures << "\">" << escaped (url) << "</res></item></DIDL-Lite>";
    args << "<CurrentURI>" << escaped (url) << "</CurrentURI><CurrentURIMetaData>" << escaped (meta) << "</CurrentURIMetaData>";

    soap (d, "Stop", {}, 3000, problem);
    if (cancelled())
        return;
    if (! soap (d, "SetAVTransportURI", args, 30000, problem))
        return failed (problem);
    if (cancelled())
        return;
    auto expected = State::connecting;
    state.compare_exchange_strong (expected, State::waiting);
    if (! soap (d, "Play", "<Speed>1</Speed>", 30000, problem))
        return failed (problem);
    server->tvAccepted();
}
