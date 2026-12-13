#pragma once

// Console-style widgets: look and feel, meters, insert slots, channel/aux strips, monitor panel.

#include <JuceHeader.h>
#include "Mixer.h"

namespace ui
{
namespace colours
{
const juce::Colour background { 0xff121518 };
const juce::Colour strip { 0xff1c2125 };
const juce::Colour stripEdge { 0xff2a3137 };
const juce::Colour slot { 0xff262d33 };
const juce::Colour accent { 0xff3fb8af };
const juce::Colour text { 0xffe4e9ec };
const juce::Colour dim { 0xff8d979f };
const juce::Colour solo { 0xffe2c044 };
const juce::Colour mute { 0xffd9534f };
const juce::Colour rec { 0xffe0663d };
const juce::Colour bypass { 0xffc9853a };
} // namespace colours

juce::String utf8 (const std::string&);
juce::String dbText (double db, bool showPlus = true);

class ConsoleLook final : public juce::LookAndFeel_V4
{
public:
    ConsoleLook();
    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end,
                           juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    juce::Font getTextButtonFont (juce::TextButton&, int height) override;
    juce::Font getLabelFont (juce::Label&) override;
};

//==============================================================================
class LevelMeter final : public juce::Component
{
public:
    void setPeaks (float left, float right); // linear, called ~30 times a second
    void paint (juce::Graphics&) override;

private:
    float shown[2] {}, hold[2] {};
    int holdTicks[2] {};
};

//==============================================================================
// Receives slot clicks (implemented by MainComponent).
struct SlotHost
{
    virtual ~SlotHost() = default;
    virtual void slotClicked (PluginChain&, int slot, juce::Component& target, const juce::String& owner, bool menu) = 0;
};

class InsertSlot final : public juce::Component, public juce::SettableTooltipClient
{
public:
    InsertSlot (SlotHost&, PluginChain&, int slot, bool preamp, juce::String owner);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void refresh() { repaint(); }

private:
    SlotHost& host;
    PluginChain& chain;
    const int slot;
    const bool preamp;
    const juce::String owner;
};

// A small knob with a caption under it and a value popup.
class Knob final : public juce::Component
{
public:
    Knob (const juce::String& caption);
    juce::Slider slider;
    void resized() override;

private:
    juce::Label label;
};

void setupFader (juce::Slider&);
void setupToggle (juce::TextButton&, juce::Colour onColour);

//==============================================================================
class ChannelStrip final : public juce::Component
{
public:
    ChannelStrip (Mixer::Channel&, SlotHost&);
    void paint (juce::Graphics&) override;
    void resized() override;

    void refreshSlots();
    void refreshControls();               // from the model (after a session load etc.)
    void setState (sysaudio::SourceState, const juce::String& detail);
    void tickMeters();

    Mixer::Channel& channel;
    std::function<void()> onNameClicked;
    std::function<void()> onChanged; // any control moved (to mark the session dirty)

    static constexpr int width = 98;

private:
    juce::TextButton nameButton;
    std::vector<std::unique_ptr<InsertSlot>> slots;
    Knob send1 { "AUX 1" }, send2 { "AUX 2" }, pan { "PAN" };
    juce::TextButton solo { "S" }, mute { "M" }, rec { "REC" };
    juce::Slider fader;
    LevelMeter meter;
    juce::Label faderValue;
    sysaudio::SourceState state = sysaudio::SourceState::off;
};

class AuxStrip final : public juce::Component
{
public:
    AuxStrip (Mixer::Aux&, SlotHost&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshSlots();
    void refreshControls();
    void tickMeters();

    Mixer::Aux& aux;
    std::function<void()> onChanged;

private:
    juce::Label nameLabel;
    std::vector<std::unique_ptr<InsertSlot>> slots;
    juce::TextButton mute { "M" };
    juce::Slider fader;
    LevelMeter meter;
    juce::Label faderValue;
};

//==============================================================================
class MonitorPanel final : public juce::Component
{
public:
    explicit MonitorPanel (Mixer&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshControls();
    void tickMeters();

    juce::ComboBox outputBox, recordBox, inputBox;
    juce::Label recordStatus;
    std::function<void()> onChanged;

    static constexpr int width = 250;

private:
    Mixer& mixer;
    juce::Label title { {}, "MONITOR" };
    juce::Slider volume;
    juce::Label volumeValue;
    juce::TextButton muteButton { "MUTE" }, dimButton { "DIM" }, monoButton { "MONO" };
    LevelMeter mainMeter, recordMeter;
    juce::Label outputLabel { {}, "Monitor out" }, recordLabel { {}, "Record bus out" }, inputLabel { {}, "Hardware inputs" };
    juce::TextButton printFx { "PRINT FX" };
};

} // namespace ui
