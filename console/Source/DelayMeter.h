#pragma once

#include <future>
#include "CastTarget.h"

class DelayMeter final : private juce::AudioIODeviceCallback
{
public:
    enum class State { idle, listening, working, done, failed };

    DelayMeter() = default;
    ~DelayMeter() override { cancel(); }

    bool start (CastTarget&);
    void cancel();
    void tick();

    State getState() const { return state; }
    double getDelay() const { return delay; }
    juce::String getError() const { return error; }
    void clear() { if (state == State::done || state == State::failed) state = State::idle; }

    static constexpr double listenTime = 13.0;

private:
    void audioDeviceIOCallbackWithContext (const float* const* input, int numInputs, float* const* output, int numOutputs,
                                           int numSamples, const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
    void audioDeviceStopped() override {}
    void fail (const juce::String&);

    std::unique_ptr<juce::AudioDeviceManager> devices;
    CastTarget* target = nullptr;
    std::vector<float> recording;
    std::atomic<int> recorded { 0 };
    std::atomic<double> startedAt { 0.0 };
    double sampleRate = 48000.0, openedAt = 0.0, delay = 0.0, held = 0.0;
    State state = State::idle;
    juce::String error;

    struct Result { double at = 0.0, confidence = 0.0; };
    std::future<Result> result;
};
