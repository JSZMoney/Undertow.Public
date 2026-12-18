// Non-Mac stand-in so the rest of the app builds and can be tested elsewhere.
// With Power on it runs the mixer from a thread, feeding each channel a test tone
// (app channels) or quiet noise (inputs), so meters and processing can be checked.
#include "SystemAudio.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>

namespace sysaudio
{
namespace
{
class StubEngine final : public Engine
{
public:
    explicit StubEngine (RenderCallback& cb) : callback (cb) {}
    ~StubEngine() override { stop(); }

    void setConfig (const Config& c) override
    {
        stop();
        config = c;
        if (config.power)
            start();
        if (onChange)
            onChange();
    }

    Config getConfig() const override { return config; }

    std::vector<Device> outputDevices() override
    {
        return { { "stub.out", "Test speakers", 0, 2, false }, { "stub.loop", "Test loopback 16ch", 16, 16, true } };
    }
    std::vector<Device> inputDevices() override
    {
        return { { "stub.in", "Test microphone", 1, 0, false }, { "stub.loop", "Test loopback 16ch", 16, 16, true } };
    }
    std::string defaultOutputName() override { return "Test speakers"; }
    Device defaultInput() override { return { "stub.in", "Test microphone", 1, 0, false }; }
    Device currentInput() override
    {
        for (auto& d : inputDevices())
            if (d.uid == config.inputUid)
                return d;
        return defaultInput();
    }
    Device deviceInfo (const std::string& uid) override
    {
        if (uid.empty())
            return currentInput();
        for (auto& d : inputDevices())
            if (d.uid == uid)
                return d;
        return {};
    }

    std::vector<AudioApp> audioApps() override
    {
        return { { "com.example.player", "Example Player", true }, { "com.example.browser", "Example Browser", false } };
    }
    std::string appName (const std::string& id) override
    {
        for (auto& a : audioApps())
            if (a.id == id)
                return a.name;
        return id;
    }

    std::string status() const override
    {
        return config.power ? "Test tones (system audio capture needs macOS 14.2+)" : "Off";
    }
    bool isRunning() const override { return thread.joinable(); }
    bool isRecording() const override { return thread.joinable() && ! config.recordUid.empty(); }
    float takeDspLoad() override { return load.exchange (0.0f); }
    int dropouts() const override { return 0; }

    SourceState sourceState (int i) const override
    {
        if (! config.power)
            return SourceState::off;
        if (i < 0 || i >= (int) config.sources.size())
            return SourceState::unavailable;
        auto& s = config.sources[(size_t) i];
        if (s.kind == SourceKind::app && s.appId != "com.example.player")
            return SourceState::notRunning;
        if (s.kind == SourceKind::input)
        {
            const int channels = const_cast<StubEngine*> (this)->deviceInfo (s.deviceUid).inputChannels;
            return s.inputChannel + (s.stereo ? 1 : 0) < channels ? SourceState::live : SourceState::unavailable;
        }
        return SourceState::live;
    }

private:
    void start()
    {
        callback.prepare (rate, block);
        prepared = true;
        quit = false;
        thread = std::thread ([this] { run(); });
    }

    void stop()
    {
        if (thread.joinable())
        {
            quit = true;
            thread.join();
        }
        if (prepared)
            callback.released();
        prepared = false;
    }

    void run()
    {
        const int n = (int) config.sources.size();
        std::vector<std::vector<float>> l ((size_t) n, std::vector<float> ((size_t) block)),
                                        r ((size_t) n, std::vector<float> ((size_t) block));
        std::vector<const float*> lp ((size_t) n), rp ((size_t) n);
        std::vector<float> ml ((size_t) block), mr ((size_t) block), rl ((size_t) block), rr ((size_t) block);
        std::vector<double> phase ((size_t) n, 0.0);
        std::vector<SourceState> states;
        for (int i = 0; i < n; ++i)
            states.push_back (sourceState (i));
        std::minstd_rand rng (1);
        std::uniform_real_distribution<float> noise (-0.05f, 0.05f);

        auto next = std::chrono::steady_clock::now();
        while (! quit)
        {
            for (int i = 0; i < n; ++i)
            {
                const double freq = 110.0 * (1 + i);
                const bool input = config.sources[(size_t) i].kind == SourceKind::input;
                for (int k = 0; k < block; ++k)
                {
                    float v = 0.0f;
                    if (states[(size_t) i] == SourceState::live)
                        v = input ? noise (rng) : 0.25f * (float) std::sin (phase[(size_t) i]);
                    phase[(size_t) i] += 2.0 * 3.141592653589793 * freq / rate;
                    l[(size_t) i][(size_t) k] = v;
                    r[(size_t) i][(size_t) k] = v;
                }
                lp[(size_t) i] = l[(size_t) i].data();
                rp[(size_t) i] = r[(size_t) i].data();
            }

            std::fill (ml.begin(), ml.end(), 0.0f);
            std::fill (mr.begin(), mr.end(), 0.0f);
            std::fill (rl.begin(), rl.end(), 0.0f);
            std::fill (rr.begin(), rr.end(), 0.0f);

            Block b;
            b.numFrames = block;
            b.numSources = n;
            b.sourceL = lp.data();
            b.sourceR = rp.data();
            b.mainL = ml.data();
            b.mainR = mr.data();
            if (! config.recordUid.empty())
            {
                b.recordL = rl.data();
                b.recordR = rr.data();
            }
            const auto t0 = std::chrono::steady_clock::now();
            callback.render (b);
            const double used = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
            const float l = (float) (used / (block / rate));
            if (l > load.load())
                load.store (l);

            next += std::chrono::microseconds ((long long) (1.0e6 * block / rate));
            std::this_thread::sleep_until (next);
        }
    }

    RenderCallback& callback;
    Config config;
    bool prepared = false;
    std::atomic<bool> quit { false };
    std::atomic<float> load { 0.0f };
    std::thread thread;
    static constexpr double rate = 48000.0;
    static constexpr int block = 512;
};
} // namespace

std::unique_ptr<Engine> Engine::create (RenderCallback& cb)
{
    return std::make_unique<StubEngine> (cb);
}

} // namespace sysaudio
