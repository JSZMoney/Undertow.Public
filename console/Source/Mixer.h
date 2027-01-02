#pragma once

#include <JuceHeader.h>
#include "LiveStems.h"
#include "PluginChain.h"
#include "SystemAudio.h"
#include "TapeDeck.h"
#include "SonosStream.h"
#include "TvStream.h"

// A Console-style mixer.
//   Channel strip: source -> preamp slot + 6 inserts -> fader/pan/mute/solo -> monitor mix,
//                  sends to 4 aux buses (each bus picks pre- or post-fader), and a pre-fader
//                  record send (REC button).
//   Aux bus:       sends -> 6 inserts -> return fader/mute -> monitor mix, and the record
//                  mix when Print FX and the bus's REC are on.
//   Monitor:       sum -> 4 inserts -> volume, mute, dim, mono -> monitor output.
//   Record bus:    every REC-enabled channel, with inserts (Print FX on) or dry (off)
//                  -> 4 inserts -> record output.
//
// Controls are atomics, safe to set from the UI at any time. Structure changes (adding or
// removing channels) happen on the message thread under a lock that render() only try-locks.
class Mixer final : public sysaudio::RenderCallback
{
public:
    static constexpr int numAux = 4;
    static constexpr int channelSlots = 7; // slot 0 = preamp, 1-6 = inserts
    static constexpr int auxSlots = 6;
    static constexpr int busSlots = 4;     // monitor and record buses
    static constexpr float minDb = -90.0f; // at or below this, a fader/send is off
    static constexpr float maxDb = 12.0f;

    struct Meter
    {
        std::atomic<float> left { 0.0f }, right { 0.0f };
        std::atomic<bool> over { false }; // reached 0 dBFS since the last takeOver()
        void push (const float* l, const float* r, int n) noexcept;
        std::pair<float, float> take() noexcept; // peak since the last take
        bool takeOver() noexcept { return over.exchange (false); }
    };

    // Stereo-linked lookahead peak limiter for the outputs: overs are turned down smoothly
    // (about 1.5 ms ahead) instead of being chopped off at 0 dBFS.
    struct Limiter
    {
        void prepare (double sampleRate);
        void process (float* l, float* r, int n) noexcept;
        float takeReductionDb() noexcept { return reductionDb.exchange (0.0f); }

        static constexpr float ceiling = 0.966f; // -0.3 dBFS
        std::atomic<float> reductionDb { 0.0f }; // most gain reduction since the last take

    private:
        int look = 64, pos = 0, minPos = 0;
        float release = 0.0f, held = 1.0f;
        double avgSum = 0.0;
        std::vector<float> delayL, delayR, minHist, avgHist;
    };

    struct Channel
    {
        Channel (juce::AudioPluginFormatManager&, int uid);

        const int uid;
        sysaudio::SourceSpec source;
        juce::String name;
        std::unique_ptr<PluginChain> chain;

        std::atomic<float> faderDb { 0.0f }, pan { 0.0f }; // pan -1 (left) .. 1 (right)
        std::atomic<float> sendDb[numAux] { { minDb }, { minDb }, { minDb }, { minDb } };
        std::atomic<bool> mute { false }, solo { false }, rec { true };
        std::atomic<bool> monitorOn { true }; // MON: straight into the monitor mix (off: only via sends / REC)
        Meter meter;

        // Live stems. A split channel owns the splitter: its audio (after its inserts and fader)
        // feeds the splitter instead of the mix. Each stem channel (source kind "stem") reads
        // stem `stemIndex` (model order: drums, bass, other, vocals) of channel `stemOf`.
        std::unique_ptr<LiveSplitter> splitter;
        int stemOf = 0, stemIndex = -1;
        Channel* parent = nullptr; // resolved from stemOf whenever the channel list changes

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
        std::atomic<bool> preFader { false }; // channels send before their fader
        std::atomic<bool> rec { true };       // return goes to the record bus (with Print FX)
        std::atomic<bool> solo { false };     // monitor-only solo
        Meter meter;

        float gain = 0.0f, gainRec = 0.0f, gainMon = 0.0f; // audio thread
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
    bool anySoloed() const; // any channel or aux return soloed (message thread)
    void clearSolos();
    Channel& getChannel (int index) { return *channels[(size_t) index]; }
    Channel* findChannel (int uid);

    // Live stems: split a channel into Vocals / Drums / Bass / Instruments channels (inserted
    // right after it), or undo that. The model file must exist (or the splitter waits for it).
    void setStems (int uid, bool on);
    bool hasStems (int uid);
    juce::File stemModelFile; // set by the app
    Aux& getAux (int index) { return *aux[(size_t) index]; }
    PluginChain& getMonitorChain() { return *monitorChain; }
    PluginChain& getRecordChain() { return *recordChain; }

    // Sources for the engine, in channel order. Call this to build every engine Config: the
    // next prepare() matches channels to sources by this list.
    std::vector<sysaudio::SourceSpec> sources();

    // Monitor and record
    std::atomic<float> monitorDb { 0.0f };
    std::atomic<bool> monitorMute { false }, dim { false }, mono { false }, printFx { true };
    Meter mainMeter, recordMeter; // pre-limiter, so they show what the limiter caught
    Limiter mainLimiter, recordLimiter;
    static constexpr float dimDb = -20.0f;

    TapeDeck tape;
    static constexpr int maxTvs = 4;
    std::array<TvStream, maxTvs> tvs;
    SonosStream sonos;
    std::atomic<bool> castMutesLocal { true };
    std::atomic<double> localDelay { 0.0 };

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
    void relinkStems(); // call with structureLock held
    void addStemChannels (int uid);

    std::vector<std::unique_ptr<Channel>> channels;
    std::array<std::unique_ptr<Aux>, numAux> aux;
    std::unique_ptr<PluginChain> monitorChain, recordChain;
    juce::SpinLock structureLock;
    std::vector<int> pendingOrder;
    int nextUid = 1;

    double sampleRate = 48000.0;
    int blockSize = 512;

    // Audio thread only
    float gainMain = 0.0f;
    std::vector<float> laterL, laterR;
    size_t laterAt = 0, laterBy = 0;
    float laterGain = 1.0f;
    void delayLocal (float* l, float* r, int n, bool casting) noexcept;
    std::vector<float> mainL, mainR, recL, recR;

    JUCE_DECLARE_NON_COPYABLE (Mixer)
};
