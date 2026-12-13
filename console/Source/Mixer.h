#pragma once

#include <JuceHeader.h>
#include "PluginChain.h"
#include "SystemAudio.h"

// A Console-style mixer.
//   Channel strip: source -> preamp slot + 4 inserts -> fader/pan/mute/solo -> monitor mix,
//                  post-fader sends to 2 aux buses, and a pre-fader record send (Rec button).
//   Aux bus:       sends -> 4 inserts -> return fader/mute -> monitor mix (and record mix
//                  when Print FX is on).
//   Monitor:       volume, mute, dim, mono -> monitor output.
//   Record bus:    every Rec-enabled channel, with inserts (Print FX on) or dry (off).
//
// Controls are atomics, safe to set from the UI at any time. Structure changes (adding or
// removing channels) happen on the message thread under a lock that render() only try-locks.
class Mixer final : public sysaudio::RenderCallback
{
public:
    static constexpr int numAux = 2;
    static constexpr int channelSlots = 5; // slot 0 = preamp, 1-4 = inserts
    static constexpr int auxSlots = 4;
    static constexpr float minDb = -90.0f; // at or below this, a fader/send is off
    static constexpr float maxDb = 12.0f;

    struct Meter
    {
        std::atomic<float> left { 0.0f }, right { 0.0f };
        void push (const float* l, const float* r, int n) noexcept;
        std::pair<float, float> take() noexcept; // peak since the last take
    };

    struct Channel
    {
        Channel (juce::AudioPluginFormatManager&, int uid);

        const int uid;
        sysaudio::SourceSpec source;
        juce::String name;
        std::unique_ptr<PluginChain> chain;

        std::atomic<float> faderDb { 0.0f }, pan { 0.0f }; // pan -1 (left) .. 1 (right)
        std::atomic<float> sendDb[numAux] { { minDb }, { minDb } };
        std::atomic<bool> mute { false }, solo { false }, rec { true };
        Meter meter;

        // Audio thread only
        std::atomic<int> sourceIndex { -1 };
        float gainL = 0.0f, gainR = 0.0f, gainRec = 0.0f, gainSend[numAux] {};
        std::vector<float> l, r, dryL, dryR;
    };

    struct Aux
    {
        explicit Aux (juce::AudioPluginFormatManager&);

        juce::String name;
        std::unique_ptr<PluginChain> chain;
        std::atomic<float> faderDb { 0.0f };
        std::atomic<bool> mute { false };
        Meter meter;

        float gain = 0.0f; // audio thread
        std::vector<float> l, r;
    };

    Mixer();
    ~Mixer() override;

    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;

    // Channels (message thread)
    Channel& addChannel (const sysaudio::SourceSpec&, const juce::String& name);
    void removeChannel (int uid);
    void moveChannel (int uid, int delta);
    void clearChannels();
    int getNumChannels() const { return (int) channels.size(); }
    Channel& getChannel (int index) { return *channels[(size_t) index]; }
    Channel* findChannel (int uid);
    Aux& getAux (int index) { return *aux[(size_t) index]; }

    // Sources for the engine, in channel order. Call this to build every engine Config: the
    // next prepare() matches channels to sources by this list.
    std::vector<sysaudio::SourceSpec> sources();

    // Monitor and record
    std::atomic<float> monitorDb { 0.0f };
    std::atomic<bool> monitorMute { false }, dim { false }, mono { false }, printFx { true };
    Meter mainMeter, recordMeter;
    static constexpr float dimDb = -20.0f;

    // Devices, saved with sessions (the engine Config is built from these)
    std::string outputUid, recordUid, inputUid;

    std::function<void()> onStructureChanged;

    // Sessions
    std::unique_ptr<juce::XmlElement> saveState() const;
    void restoreState (const juce::XmlElement&);

    // RenderCallback
    void prepare (double sampleRate, int maxBlockSize) override;
    void render (const sysaudio::Block&) noexcept override;
    void released() override {}

private:
    void structureChanged();

    std::vector<std::unique_ptr<Channel>> channels;
    std::array<std::unique_ptr<Aux>, numAux> aux;
    juce::SpinLock structureLock;
    std::vector<int> pendingOrder;
    int nextUid = 1;

    double sampleRate = 48000.0;
    int blockSize = 512;

    // Audio thread only
    float gainMain = 0.0f;
    std::vector<float> mainL, mainR, recL, recR;

    JUCE_DECLARE_NON_COPYABLE (Mixer)
};
