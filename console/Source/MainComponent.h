#pragma once

#include <JuceHeader.h>
#include "Mixer.h"
#include "Strips.h"
#include "SystemAudio.h"
#include "TapePanel.h"

class MainComponent final : public juce::Component,
                            public ui::SlotHost,
                            public juce::ApplicationCommandTarget,
                            public juce::MenuBarModel,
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

    // Zoom, provided by the window's ZoomWrapper
    std::function<float()> getZoom;
    std::function<void (float)> onZoom;
    void zoomChanged();

    // Menu bar (macOS: the system menu bar; elsewhere: a bar in the window)
    juce::ApplicationCommandManager commands;
    juce::PopupMenu appleMenuExtras();
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int index, const juce::String& name) override;
    void menuItemSelected (int, int) override {}
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands (juce::Array<juce::CommandID>&) override;
    void getCommandInfo (juce::CommandID, juce::ApplicationCommandInfo&) override;
    bool perform (const InvocationInfo&) override;

    // A thin draggable bar between panels (strips, aux section, monitor section)
    class Divider final : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        Divider() { setMouseCursor (juce::MouseCursor::LeftRightResizeCursor); setRepaintsOnMouseActivity (true); }
        std::function<void()> onStart;
        std::function<void (int dx)> onDrag;
        std::function<void()> onEnd;
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override { if (onStart) onStart(); }
        void mouseDrag (const juce::MouseEvent& e) override { if (onDrag) onDrag (e.getDistanceFromDragStartX()); }
        void mouseUp (const juce::MouseEvent&) override { if (onEnd) onEnd(); }
    };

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
    void askToSplit (int uid);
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
    juce::TextButton powerButton { "POWER" }, sessionButton, scanButton { "Plug-ins..." }, stemsButton { "STEMS" }, tvButton { "TV" }, zoomButton;
    void showTvMenu();
    void openTvMenu();
    void updateTv();
    TvStream::State shownTvState = TvStream::State::idle;
    bool tvMenuWaiting = false;
    void showZoomMenu();
    void resetPanelSizes();
    void showAbout();
    juce::String menuStateKey() const; // changes whenever a ticked/enabled menu item would
    juce::String lastMenuState;

    // Panel widths (dragged with the dividers, saved in the settings)
    int channelWidth = 132, auxWidth = 120, monitorWidth = 270, dragStart = 0;
    std::vector<std::unique_ptr<Divider>> stripDividers;
    Divider auxDivider, monitorDivider;
    void layoutWidthsChanged();
    juce::Label titleLabel { {}, "UNDERTOW RACK" }, statusLabel;

    // Strips
    juce::Viewport channelView;
    juce::Component channelArea;
    std::vector<std::unique_ptr<ui::ChannelStrip>> strips;
    juce::TextButton addButton { "+" };
    std::array<std::unique_ptr<ui::AuxStrip>, Mixer::numAux> auxStrips;
    ui::MonitorPanel monitor { mixer, *this };
    ui::TapePanel tapePanel { mixer.tape };
    bool showTape = true;
    void setTapeVisible (bool);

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
