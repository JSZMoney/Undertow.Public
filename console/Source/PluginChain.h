#pragma once

#include <JuceHeader.h>

// A row of plug-in slots run in series on a stereo signal (a channel strip's preamp slot and
// inserts, or an aux bus's inserts).
// Everything except process() runs on the message thread. process() runs on the audio thread:
// it only try-locks, so if a slot is being swapped it lets that block pass through.
class PluginChain
{
public:
    PluginChain (juce::AudioPluginFormatManager&, int numSlots);
    ~PluginChain();

    int getNumSlots() const { return (int) slots.size(); }

    void prepare (double sampleRate, int maxBlockSize);   // audio stopped, or chain not in use
    void process (float* left, float* right, int numFrames) noexcept;

    using LoadCallback = std::function<void (const juce::String& error)>;
    void loadPlugin (int slot, const juce::PluginDescription&, LoadCallback onDone = {},
                     const juce::MemoryBlock* state = nullptr);
    void removePlugin (int slot);
    juce::AudioPluginInstance* getPlugin (int slot) const;
    bool isLoading (int slot) const;
    juce::String getSlotName (int slot) const; // plug-in name, also while loading
    void setBypassed (int slot, bool);
    bool isBypassed (int slot) const;

    // Called just before a slot's plug-in is replaced or removed (close its window here),
    // and after any change.
    std::function<void (int slot)> onSlotAboutToChange, onSlotChanged;

    std::unique_ptr<juce::XmlElement> saveState (const juce::String& tag) const;
    void restoreState (const juce::XmlElement&);

private:
    struct Slot
    {
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::AudioBuffer<float> scratch;
        int ins = 0, outs = 0;
        std::atomic<bool> bypassed { false };
        int loadToken = 0;
        bool loading = false;
        juce::PluginDescription pendingDesc; // while loading
        juce::MemoryBlock pendingState;
    };

    void configure (juce::AudioPluginInstance&, juce::AudioBuffer<float>& scratch, int& ins, int& outs) const;
    void changed (int slot);

    juce::AudioPluginFormatManager& formatManager;
    std::vector<std::unique_ptr<Slot>> slots;
    juce::SpinLock lock;
    juce::MidiBuffer midi;
    double sampleRate = 48000.0;
    int blockSize = 512;

    JUCE_DECLARE_WEAK_REFERENCEABLE (PluginChain)
    JUCE_DECLARE_NON_COPYABLE (PluginChain)
};
