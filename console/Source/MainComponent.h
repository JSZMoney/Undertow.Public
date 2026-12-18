#pragma once

#include <JuceHeader.h>
#include "Mixer.h"
#include "Strips.h"
#include "SystemAudio.h"

class MainComponent final : public juce::Component,
                            public ui::SlotHost,
                            private juce::Timer,
                            private juce::ChangeListener
{
public:
    explicit MainComponent (juce::PropertiesFile& settings);
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void saveSettings();
    void showStems (const juce::Array<juce::File>& filesToSplit = {});

private:
    // Engine
    void applyEngineConfig();
    void refreshEngineInfo();
    void refreshDevices();
    void setPower (bool);

    // Channels
    void rebuildStrips();
    void wireChain (PluginChain&);
    void showAddMenu();
    void showChannelMenu (int uid);
    juce::String defaultInputName (int channel, bool stereo) const;
    int preferredWidth() const;

    // Plug-ins
    void slotClicked (PluginChain&, int slot, juce::Component& target, const juce::String& owner, bool menu) override;
    void openEditor (PluginChain&, int slot, const juce::String& owner);
    void closeEditor (PluginChain*, int slot);
    void closeEditorsFor (PluginChain*);
    void closeAllEditors();
    void showScanner();
    void refreshAllSlots();
    bool chainExists (PluginChain*);

    // Routing summaries (who feeds each aux and the record bus) and strip subtitles
    void updateRouting();
    juce::String subtitleFor (const Mixer::Channel&);

    // Sessions
    juce::File sessionsFolder() const;
    void showSessionMenu();
    void loadSession (const juce::File&);
    void saveSessionAs (const juce::String& name);
    void newSession();
    void createDefaultSession();
    void migrateOldSettings();
    void askForText (const juce::String& title, const juce::String& message, const juce::String& initial,
                     std::function<void (const juce::String&)> onOk);
    void updateSessionButton();

    void markDirty() { dirty = true; }
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;

    juce::PropertiesFile& settings;
    ui::ConsoleLook look;
    Mixer mixer;
    std::unique_ptr<sysaudio::Engine> engine; // after mixer: destroyed first
    bool power = false;
    bool dirty = false;
    int ticks = 0, ticksSinceSave = 0;
    juce::String sessionName;

    // Top bar
    juce::TextButton powerButton { "POWER" }, sessionButton, scanButton { "Plug-ins..." }, stemsButton { "STEMS" };
    juce::Label titleLabel { {}, "UNDERTOW RACK" }, statusLabel;

    // Strips
    juce::Viewport channelView;
    juce::Component channelArea;
    std::vector<std::unique_ptr<ui::ChannelStrip>> strips;
    juce::TextButton addButton { "+" };
    std::array<std::unique_ptr<ui::AuxStrip>, Mixer::numAux> auxStrips;
    ui::MonitorPanel monitor { mixer, *this };

    // Device lists shown in the monitor panel's menus
    std::vector<sysaudio::Device> shownOutputs, shownInputs;
    std::string shownDefaultOut, shownDefaultIn;

    std::map<std::pair<PluginChain*, int>, std::unique_ptr<juce::DocumentWindow>> editorWindows;
    std::unique_ptr<juce::DocumentWindow> scannerWindow, stemsWindow;
    std::unique_ptr<juce::AlertWindow> textDialog;
    juce::TooltipWindow tooltips { this, 600 };

    static constexpr int topBarHeight = 46, addColumnWidth = 44;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};
