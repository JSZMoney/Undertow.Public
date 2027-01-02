#include "DelayMeter.h"

bool DelayMeter::start (CastTarget& t)
{
    cancel();
    devices = std::make_unique<juce::AudioDeviceManager>();
    auto problem = devices->initialise (1, 0, nullptr, true);
    if (auto* type = devices->getCurrentDeviceTypeObject())
        for (auto& name : type->getDeviceNames (true))
            if (name.containsIgnoreCase ("MacBook") || name.containsIgnoreCase ("Built-in"))
            {
                auto setup = devices->getAudioDeviceSetup();
                setup.inputDeviceName = name;
                setup.outputDeviceName = {};
                setup.useDefaultInputChannels = true;
                problem = devices->setAudioDeviceSetup (setup, true);
                break;
            }
    auto* device = devices->getCurrentAudioDevice();
    if (device == nullptr || problem.isNotEmpty())
    {
        fail ("Couldn't open the microphone. " + problem);
        return false;
    }
    sampleRate = device->getCurrentSampleRate();
    recording.assign ((size_t) (sampleRate * listenTime), 0.0f);
    recorded = 0;
    startedAt = 0.0;
    target = &t;
    held = t.hold.load();
    openedAt = upnp::now();
    state = State::listening;
    devices->addAudioCallback (this);
    t.requestProbe();
    return true;
}

void DelayMeter::cancel()
{
    if (devices != nullptr)
    {
        devices->removeAudioCallback (this);
        devices.reset();
    }
    if (result.valid())
        result.wait();
    result = {};
    target = nullptr;
    state = State::idle;
}

void DelayMeter::fail (const juce::String& why)
{
    cancel();
    error = why;
    state = State::failed;
}

void DelayMeter::audioDeviceIOCallbackWithContext (const float* const* input, int numInputs, float* const* output, int numOutputs,
                                                   int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    for (int c = 0; c < numOutputs; ++c)
        if (output[c] != nullptr)
            juce::FloatVectorOperations::clear (output[c], numSamples);
    if (numInputs < 1 || input[0] == nullptr)
        return;
    const int at = recorded.load();
    if (at == 0)
        startedAt = upnp::now() - numSamples / sampleRate;
    const int n = juce::jmin (numSamples, (int) recording.size() - at);
    if (n > 0)
    {
        std::copy_n (input[0], n, recording.begin() + at);
        recorded = at + n;
    }
}

void DelayMeter::tick()
{
    if (state == State::listening)
    {
        if (! target->isPulling())
            return fail ("The stream stopped while measuring.");
        if (recorded.load() >= (int) recording.size())
        {
            devices->removeAudioCallback (this);
            devices.reset();
            state = State::working;
            result = std::async (std::launch::async, [this] {
                Result r;
                r.at = probe::find (recording, sampleRate, r.confidence);
                return r;
            });
        }
        else if (upnp::now() - openedAt > listenTime + 4.0)
            fail ("The microphone isn't sending any sound. Check System Settings > Privacy & Security > Microphone.");
    }
    else if (state == State::working && result.wait_for (std::chrono::seconds (0)) == std::future_status::ready)
    {
        const auto r = result.get();
        const double sent = target->getProbeTime(), found = startedAt.load() + r.at - sent - held;
        if (sent <= 0.0 || r.confidence < 12.0 || found < 0.0)
            return fail ("Couldn't hear the chirps clearly. Move the Mac closer to the speaker, turn it up a bit, and try again.");
        delay = found;
        state = State::done;
    }
}
