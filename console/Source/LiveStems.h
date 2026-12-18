#pragma once

// Live stem separation for one mixer channel.
//
// The audio thread pushes the channel's audio in and pulls four stems out (vocals, drums,
// bass, other) a few seconds later. A worker thread runs HTDemucs on a sliding 7.8 s window
// that moves every `hop`: each run keeps the part of the window that ends `lookahead` before
// its end (so the model has heard a bit of what comes next), cross-faded with the previous
// run. The stems come out delayed by about hop + lookahead + fade + compute time + margin.
// The hop adapts to the machine: a test run after loading the model measures how long one
// window takes, and the hop is set comfortably above that (2 s on a fast Mac, up to 6 s).
//
// Audio thread: process() only copies through lock-free FIFOs.
// Everything else runs on the message thread or the worker.

#include <JuceHeader.h>
#include "stems/StemSeparator.h"

class LiveSplitter final : private juce::Thread
{
public:
    enum class State { noModel, loading, buffering, live, tooSlow, error };

    explicit LiveSplitter (juce::File modelFile);
    ~LiveSplitter() override;

    // Message thread, audio stopped (or not yet running this splitter)
    void prepare (double deviceRate);

    // Audio thread: feed n samples, then read the stems for the same n samples.
    void process (const float* left, const float* right, int n) noexcept;
    const float* stem (int source, int channel) const noexcept { return block[(size_t) (source * 2 + channel)].data(); }

    // UI
    State getState() const noexcept { return state.load(); }
    float getDelaySeconds() const noexcept { return delaySeconds.load(); }
    float getComputeSeconds() const noexcept { return computeSeconds.load(); }
    float getHopSeconds() const noexcept { return hopNow.load(); }
    int getUnderruns() const noexcept { return underruns.load(); } // times the stems ran dry
    juce::String getError() const;

    static constexpr double minHopSeconds = 2.0, lookaheadSeconds = 1.5, fadeSeconds = 0.25, marginSeconds = 1.0;
    static double maxHopSeconds() { return (double) stems::segmentSamples / stems::sampleRate - lookaheadSeconds - fadeSeconds - 0.25; }

private:
    void run() override;
    void stopWorker();

    struct StreamResampler
    {
        void reset (double inRate, double outRate);
        void push (const float* data, int n);
        void pull (std::vector<float>& out); // appends what it can produce
        double ratio = 1.0;
        juce::WindowedSincInterpolator interp;
        std::vector<float> pending;
    };

    const juce::File modelFile;
    std::unique_ptr<stems::Model> model;
    double rate = 48000.0;

    // Input: 2 channels at the device rate. Output: 8 channels (4 stems x stereo).
    static constexpr int inCapacity = 1 << 20, outCapacity = 1 << 21;
    juce::AbstractFifo inFifo { inCapacity }, outFifo { outCapacity };
    std::vector<float> inData[2], outData[8];

    // Audio thread state
    std::vector<float> block[8];
    bool playing = false;
    int64_t waited = 0;

    std::atomic<State> state { State::noModel };
    std::atomic<float> delaySeconds { 0.0f }, computeSeconds { 0.0f }, hopNow { 0.0f };
    std::atomic<int> underruns { 0 };
    juce::CriticalSection errorLock;
    juce::String error;

    JUCE_DECLARE_NON_COPYABLE (LiveSplitter)
};
