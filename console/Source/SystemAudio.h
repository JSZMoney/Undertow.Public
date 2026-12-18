#pragma once

// The Mac side of Undertow Rack: taps app audio and reads hardware inputs, hands every
// source to the mixer as its own stereo channel, and plays the mixer's outputs (the monitor
// mix and an optional record mix) on real devices.
//
// Nothing is installed: taps and the private aggregate device that joins everything only
// exist while this process is running and Power is on.
//
// No JUCE in here, so the Mac implementation can be plain Objective-C++.

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sysaudio
{

inline constexpr int maxSources = 32;
inline constexpr int maxBlock = 4096;

struct Device
{
    std::string uid, name;
    int inputChannels = 0, outputChannels = 0;
    bool isVirtual = false; // a software device (loopback such as BlackHole or Serato Virtual Audio)
};

struct AudioApp
{
    std::string id;       // main bundle ID (helper processes are grouped under it)
    std::string name;     // display name
    bool playing = false; // producing audio right now
};

// One mixer channel's source.
enum class SourceKind
{
    app,       // one app (with its helper processes)
    otherApps, // everything that isn't an app channel (and isn't this app)
    input,     // a hardware input: one channel, or a stereo pair
    stem       // a live stem of another mixer channel (not an engine source; the mixer feeds it)
};

struct SourceSpec
{
    SourceKind kind = SourceKind::otherApps;
    std::string appId;    // app
    std::string deviceUid; // input: the device; empty = the system default input
    int inputChannel = 0;  // input: 0-based channel on that device
    bool stereo = false;   // input: use inputChannel and inputChannel + 1

    bool operator== (const SourceSpec& o) const
    {
        return kind == o.kind && appId == o.appId && deviceUid == o.deviceUid
            && inputChannel == o.inputChannel && stereo == o.stereo;
    }
    bool operator!= (const SourceSpec& o) const { return ! (*this == o); }
};

enum class SourceState
{
    off,         // Power is off
    live,        // audio is flowing
    notRunning,  // app channel whose app isn't running (or hasn't used audio yet)
    unavailable  // e.g. input channel the input device doesn't have
};

struct Config
{
    bool power = false;
    std::vector<SourceSpec> sources; // in mixer channel order
    std::string outputUid;           // monitor output; empty = system default output
    std::string recordUid;           // record output (e.g. Serato Virtual Audio); empty = none
    std::string inputUid;            // input channels without a device of their own; empty = system default
};

// What render() gets. Every source pointer is valid (silence when the source isn't live).
struct Block
{
    int numFrames = 0;
    int numSources = 0;
    const float* const* sourceL = nullptr;
    const float* const* sourceR = nullptr;
    float* mainL = nullptr; // monitor output, zeroed
    float* mainR = nullptr;
    float* recordL = nullptr; // record output, zeroed; null when there's no record device
    float* recordR = nullptr;
};

// The mixer. prepare/released run on the message thread with audio stopped; render runs on
// the real-time audio thread and must not allocate or block.
class RenderCallback
{
public:
    virtual ~RenderCallback() = default;
    virtual void prepare (double sampleRate, int maxBlockSize) = 0;
    virtual void render (const Block&) noexcept = 0;
    virtual void released() = 0;
};

class Engine
{
public:
    // Message thread only (all methods).
    static std::unique_ptr<Engine> create (RenderCallback&);
    virtual ~Engine() = default;

    virtual void setConfig (const Config&) = 0; // rebuilds the route if needed
    virtual Config getConfig() const = 0;

    virtual std::vector<Device> outputDevices() = 0;
    virtual std::vector<Device> inputDevices() = 0;
    virtual std::string defaultOutputName() = 0;
    virtual Device defaultInput() = 0;
    virtual Device currentInput() = 0;              // the default for input channels without a device
    virtual Device deviceInfo (const std::string& uid) = 0; // empty uid = currentInput()
    virtual std::vector<AudioApp> audioApps() = 0;  // apps that are using audio
    virtual std::string appName (const std::string& appId) = 0;

    virtual std::string status() const = 0;         // one line for the UI
    virtual bool isRunning() const = 0;             // audio is flowing
    virtual SourceState sourceState (int index) const = 0;
    virtual bool isRecording() const = 0;           // the record device is in the route

    // Diagnostics for crackles: the share of each buffer's time spent processing (peak since
    // the last call; 1.0 = no time to spare), and how many times macOS reported the audio
    // callback running late (each one is an audible dropout) since Power was turned on.
    virtual float takeDspLoad() = 0;
    virtual int dropouts() const = 0;

    // Called (message thread) when devices, apps or status change.
    std::function<void()> onChange;
};

} // namespace sysaudio
