#pragma once

#include <JuceHeader.h>
#include "Strips.h"
#include "TapeDeck.h"

namespace ui
{
class TransportButton final : public juce::Button
{
public:
    enum class Icon { toStart, rewind, forward, play, stop, record, eject };

    TransportButton (Icon, const juce::String& name, const juce::String& tip);
    void paintButton (juce::Graphics&, bool over, bool down) override;
    void setIcon (Icon);
    void setLit (bool);

    bool pauseShown = false;

private:
    Icon icon;
    bool lit = false;
};

class TapePanel final : public juce::Component,
                        public juce::FileDragAndDropTarget
{
public:
    explicit TapePanel (TapeDeck&);

    std::function<bool()> isEngineRunning;
    std::function<void()> onChanged;
    std::function<void()> onTapeChanged;

    void toggleRecord();
    void togglePlay();
    void chooseFile();
    void refreshControls();
    void tick();

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray&) override { return true; }
    void filesDropped (const juce::StringArray&, int, int) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }

    static constexpr int height = 132;

private:
    void loadFile (const juce::File&);
    void showTapeMenu();
    void say (const juce::String&);
    void updateButtons();
    void paintCassette (juce::Graphics&, juce::Rectangle<float>);

    TapeDeck& deck;
    juce::Rectangle<int> cassette;
    TransportButton toStart, rewind, playButton, forward, stopButton, recordButton, ejectButton;
    juce::Label title, time;
    juce::Slider position, level;
    juce::TextButton toMonitor { "MON" }, toRecord { "REC" };
    juce::Label playsTo { {}, "PLAYS TO" };
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String message;
    int messageTicks = 0, ticks = 0;
    float reelAngle = 0.0f;
    bool dragOver = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TapePanel)
};
}
