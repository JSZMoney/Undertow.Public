#pragma once

// Console-style widgets: look and feel, meters, insert slots, send rows, channel/aux strips,
// monitor panel.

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
juce::Colour aux (int index); // each aux bus has its own colour, used wherever it's referenced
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
    void setPeaks (float left, float right, bool over = false); // linear, ~30 times a second
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { clipTicks = 0; repaint(); }

private:
    float shown[2] {}, hold[2] {};
    int holdTicks[2] {};
    int clipTicks = 0; // red light on top while > 0 (set when the signal reached 0 dBFS)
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
    InsertSlot (SlotHost&, PluginChain&, int slot, juce::String tag, bool preamp, juce::String owner);
    void paint (juce::Graphics&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void refresh() { repaint(); }

private:
    SlotHost& host;
    PluginChain& chain;
    const int slot;
    const juce::String tag;
    const bool preamp;
    const juce::String owner;
};

// A column of insert slots: "PRE", "1", "2"...
class SlotList final : public juce::Component
{
public:
    SlotList (SlotHost&, PluginChain&, bool firstIsPreamp, const juce::String& owner);
    void resized() override;
    void refresh();
    int preferredHeight() const;

private:
    std::vector<std::unique_ptr<InsertSlot>> slots;
    bool hasPreamp;
};

// One send: a coloured tag and a level bar.
class SendRow final : public juce::Component
{
public:
    explicit SendRow (int auxIndex);
    juce::Slider slider;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    const int auxIndex;
};

// A small knob with a caption under it.
class Knob final : public juce::Component
{
public:
    explicit Knob (const juce::String& caption);
    juce::Slider slider;
    void resized() override;

private:
    juce::Label label;
};

void setupFader (juce::Slider&);
void setupToggle (juce::TextButton&, juce::Colour onColour);

// Layout shared by channel and aux strips, so their sections and faders line up.
namespace layout
{
constexpr int headerHeight = 50;  // name + subtitle
constexpr int faderTop = 458;     // where the fader starts (from the strip's top)
} // namespace layout

//==============================================================================
class ChannelStrip final : public juce::Component
{
public:
    ChannelStrip (Mixer::Channel&, SlotHost&);
    void paint (juce::Graphics&) override;
    void resized() override;

    void refreshSlots();
    void refreshControls(); // from the model (after a session load etc.)
    void setState (sysaudio::SourceState, const juce::String& detail);
    void setSubtitle (const juce::String&);
    void setSplit (bool); // split into live stems: only the fader (level into the split) applies
    void tickMeters();

    Mixer::Channel& channel;
    std::function<void()> onNameClicked;
    std::function<void()> onChanged; // any control moved (to mark the session dirty)

    static constexpr int width = 132;

private:
    juce::TextButton nameButton;
    juce::Label subtitle;
    SlotList slots;
    std::array<std::unique_ptr<SendRow>, Mixer::numAux> sends;
    Knob pan { "PAN" };
    juce::TextButton solo { "S" }, mute { "M" }, mon { "MON" }, rec { "REC" };
    juce::Slider fader;
    LevelMeter meter;
    juce::Label faderValue;
    sysaudio::SourceState state = sysaudio::SourceState::off;
    juce::Rectangle<int> insertsLabel, sendsLabel, outputLabel;
};

class AuxStrip final : public juce::Component
{
public:
    AuxStrip (int index, Mixer::Aux&, SlotHost&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshSlots();
    void refreshControls();
    void setFedBy (const juce::String&);
    void tickMeters();

    Mixer::Aux& aux;
    std::function<void()> onChanged;

    static constexpr int width = 120;

private:
    const int index;
    juce::Label nameLabel, subtitle, fedBy;
    SlotList slots;
    juce::TextButton prePost, rec { "REC" }, mute { "M" }, solo { "S" };
    juce::Slider fader;
    LevelMeter meter;
    juce::Label faderValue;
    juce::Rectangle<int> insertsLabel, fedLabel, outputLabel;
};

//==============================================================================
class MonitorPanel final : public juce::Component
{
public:
    MonitorPanel (Mixer&, SlotHost&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshControls();
    void refreshSlots();
    void setRecordFedBy (const juce::String&);
    void tickMeters();

    juce::ComboBox outputBox, recordBox;
    juce::Label recordStatus;
    std::function<void()> onChanged;
    std::function<void()> onSolosCleared;

    static constexpr int width = 270;

private:
    Mixer& mixer;
    juce::Label title { {}, "MONITOR  (what you hear)" }, recordTitle { {}, "RECORD BUS  (what apps record)" };
    juce::Slider volume;
    juce::Label volumeValue;
    juce::TextButton muteButton { "MUTE" }, dimButton { "DIM" }, monoButton { "MONO" }, soloLamp { "SOLO" };
    LevelMeter mainMeter, recordMeter;
    SlotList monitorSlots, recordSlots;
    juce::Label outputLabel { {}, "Plays on" }, recordLabel { {}, "Sends to" };
    juce::TextButton printFx { "PRINT FX" };
    juce::Label recordFedBy, limitLamp, recordLimitLamp;
    int limitHold = 0, recordLimitHold = 0;
    juce::Rectangle<int> monitorInsertsLabel, recordInsertsLabel;
};

} // namespace ui
