#pragma once

#include <JuceHeader.h>
#include "Upnp.h"

namespace probe
{
constexpr double length = 2.0;
std::vector<float> make (double sampleRate);
double find (const std::vector<float>& recording, double sampleRate, double& confidence);
}

class CastTarget
{
public:
    enum class State { idle, connecting, waiting, live, failed };
    enum class Format { pcm, wav };

    CastTarget();
    virtual ~CastTarget();

    State getState() const { return state.load(); }
    bool isActive() const;
    juce::String getName() const;
    juce::String getError() const;
    void clearError();
    void stop();
    void prepareToQuit();

    bool isPulling() const noexcept { return wanted.load (std::memory_order_relaxed); }
    void prepare (double newRate) { rate = newRate; }
    void capture (const float* l, const float* r, int n) noexcept;

    std::atomic<double> hold { 0.0 };
    std::atomic<float> gain { 1.0f };
    double getLag() const { return lag.load(); }
    double getDrift() const { return drift.load(); }
    bool isTracking() const { return tracking.load(); }
    void clearReference() { reference = -1.0; referenceChanged = true; }
    void setReference (double lagAtCalibration) { reference = lagAtCalibration; referenceChanged = true; }

    void requestProbe() { probeSentAt = 0.0; probeWanted = true; }
    double getProbeTime() const { return probeSentAt.load(); }

protected:
    class Server;
    class Tracker;

    void setPlaying (const upnp::Device&);
    void begin (const juce::String& name);
    void shutdown();
    void fail (const juce::String&);
    void setName (const juce::String&);
    bool openServer (const juce::String& onlyHost, const juce::String& localIp, int port, Format);
    void closeServer();
    juce::String streamUrl (const juce::String& host) const;
    void accepted();
    bool quitting() const { return quit.load(); }

    virtual void connect (const std::function<bool()>& cancelled) = 0;
    virtual void disconnect() = 0;

    juce::ThreadPool control { 1 }, finder { 1 };
    mutable juce::CriticalSection lock;
    std::atomic<bool> quit { false };

private:
    static constexpr int fifoSize = 1 << 17;
    juce::AbstractFifo fifo { fifoSize };
    std::vector<float> fifoL, fifoR;
    std::atomic<double> rate { 48000.0 }, probeSentAt { 0.0 };
    std::atomic<bool> wanted { false }, probeWanted { false };
    std::atomic<State> state { State::idle };
    std::atomic<int> tickets { 0 };
    juce::String currentName, error;
    std::unique_ptr<Server> server;

    upnp::Device playing;
    std::atomic<double> lag { -1.0 }, drift { 0.0 }, reference { -1.0 }, trim { 0.0 }, jump { 0.0 };
    std::atomic<bool> tracking { false }, referenceChanged { false };
    std::atomic<juce::int64> framesOut { 0 };
    std::atomic<int> connection { 0 };
    std::unique_ptr<Tracker> tracker;

    JUCE_DECLARE_NON_COPYABLE (CastTarget)
};
