#include "MainComponent.h"
#include "PluginScanner.h"
#include "StemsPanel.h"

using ui::utf8;
namespace colours = ui::colours;

namespace
{
juce::File appDataFolder()
{
    auto dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
#if JUCE_MAC
                   .getChildFile ("Application Support")
#endif
                   .getChildFile ("Undertow Rack");
    dir.createDirectory();
    return dir;
}

// A window that hosts a plug-in editor or the scanner; asks its owner to delete it.
class ToolWindow final : public juce::DocumentWindow
{
public:
    ToolWindow (const juce::String& name, juce::Component* content, bool resizable, std::function<void()> onClose)
        : DocumentWindow (name, colours::background, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
          closeHandler (std::move (onClose))
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content, true);
        setResizable (resizable, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }

    void closeButtonPressed() override
    {
        // Let the owner delete us after this call returns
        juce::MessageManager::callAsync ([handler = closeHandler] { if (handler) handler(); });
    }

private:
    std::function<void()> closeHandler;
};

// A plug-in editor with a slim bar on top: bypass, and (VST3) a size menu. The window can be
// dragged bigger/smaller when the plug-in allows it.
class PluginWindowContent final : public juce::Component, private juce::ComponentListener, private juce::Timer
{
public:
    PluginWindowContent (juce::AudioProcessorEditor* ed, PluginChain& c, int s, bool canScale)
        : editor (ed), chain (c), slot (s)
    {
        ui::setupToggle (bypass, colours::bypass);
        bypass.setButtonText ("BYPASS");
        bypass.setToggleState (chain.isBypassed (slot), juce::dontSendNotification);
        bypass.onClick = [this] { chain.setBypassed (slot, bypass.getToggleState()); };
        addAndMakeVisible (bypass);

        if (canScale)
        {
            for (int pct : { 75, 100, 125, 150, 200 })
                size.addItem (juce::String (pct) + "%", pct);
            size.setSelectedId (100, juce::dontSendNotification);
            size.onChange = [this] { editor->setScaleFactor ((float) size.getSelectedId() / 100.0f); };
            size.setTooltip ("Plug-in window size");
            addAndMakeVisible (size);
        }
        hint.setText (editor->isResizable() ? "Drag the window edge to resize"
                                            : (canScale ? "" : "Size: use the plug-in's own size control, if it has one"),
                      juce::dontSendNotification);
        hint.setColour (juce::Label::textColourId, colours::dim);
        hint.setFont (juce::Font (juce::FontOptions (11.0f)));
        addAndMakeVisible (hint);

        addAndMakeVisible (*editor);
        editor->addComponentListener (this);
        fitToEditor();
        startTimerHz (4);
    }

    ~PluginWindowContent() override
    {
        editor->removeComponentListener (this);
        editor.reset();
    }

    bool isResizable() const { return editor->isResizable(); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (colours::strip);
    }

    void resized() override
    {
        auto bar = getLocalBounds().removeFromTop (barHeight).reduced (6, 4);
        bypass.setBounds (bar.removeFromLeft (76));
        bar.removeFromLeft (8);
        if (size.isVisible())
        {
            size.setBounds (bar.removeFromLeft (84));
            bar.removeFromLeft (8);
        }
        hint.setBounds (bar);

        if (! updating && editor->isResizable())
        {
            updating = true;
            editor->setBounds (0, barHeight, getWidth(), juce::jmax (40, getHeight() - barHeight));
            updating = false;
        }
        else
        {
            editor->setTopLeftPosition (0, barHeight);
        }
    }

private:
    static constexpr int barHeight = 30;

    void fitToEditor()
    {
        updating = true;
        setSize (juce::jmax (300, editor->getWidth()), editor->getHeight() + barHeight);
        editor->setTopLeftPosition (0, barHeight);
        updating = false;
    }

    void componentMovedOrResized (juce::Component&, bool, bool wasResized) override
    {
        if (wasResized && ! updating)
            fitToEditor(); // the plug-in changed its own size
    }

    void timerCallback() override
    {
        bypass.setToggleState (chain.isBypassed (slot), juce::dontSendNotification);
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor;
    PluginChain& chain;
    const int slot;
    juce::TextButton bypass;
    juce::ComboBox size;
    juce::Label hint;
    bool updating = false;
};

juce::String stateText (sysaudio::SourceState s)
{
    switch (s)
    {
        case sysaudio::SourceState::live: return "Live";
        case sysaudio::SourceState::notRunning: return "Not running (or hasn't played audio yet)";
        case sysaudio::SourceState::unavailable: return "Not available (is its device connected?)";
        case sysaudio::SourceState::off: break;
    }
    return "Power is off";
}

constexpr int addAppBase = 100, addOtherApps = 2, addInputBase = 5000;

// An input channel the add menu offers
struct InputChoice
{
    sysaudio::SourceSpec spec;
    juce::String name;
};
} // namespace

//==============================================================================
void MainComponent::Divider::paint (juce::Graphics& g)
{
    if (isMouseOverOrDragging())
    {
        g.setColour (colours::accent.withAlpha (0.8f));
        g.fillRoundedRectangle (getLocalBounds().toFloat().withSizeKeepingCentre (3.0f, (float) getHeight() - 8.0f), 1.5f);
    }
}

MainComponent::MainComponent (juce::PropertiesFile& s) : settings (s)
{
    setLookAndFeel (&look);

    commands.registerAllCommandsForTarget (this);
   #if ! JUCE_MAC
    commands.registerAllCommandsForTarget (juce::JUCEApplication::getInstance()); // Quit
   #endif
    commands.setFirstCommandTarget (this);
    setApplicationCommandManagerToWatch (&commands);

    channelWidth = juce::jlimit (112, 240, settings.getIntValue ("channelWidth", channelWidth));
    auxWidth = juce::jlimit (100, 220, settings.getIntValue ("auxWidth", auxWidth));
    monitorWidth = juce::jlimit (240, 440, settings.getIntValue ("monitorWidth", monitorWidth));

    zoomButton.setTooltip ("Zoom the whole window (Cmd + / Cmd - / Cmd 0)");
    zoomButton.onClick = [this] { showZoomMenu(); };
    addAndMakeVisible (zoomButton);

    auxDivider.setTooltip ("Drag to resize the aux returns");
    auxDivider.onStart = [this] { dragStart = auxWidth; };
    auxDivider.onDrag = [this] (int dx) {
        auxWidth = juce::jlimit (100, 220, dragStart - dx / Mixer::numAux);
        layoutWidthsChanged();
    };
    monitorDivider.setTooltip ("Drag to resize the monitor section");
    monitorDivider.onStart = [this] { dragStart = monitorWidth; };
    monitorDivider.onDrag = [this] (int dx) {
        monitorWidth = juce::jlimit (240, 440, dragStart - dx);
        layoutWidthsChanged();
    };
    addAndMakeVisible (auxDivider);
    addAndMakeVisible (monitorDivider);

    // Plug-in list, scanned out of process
    if (auto xml = settings.getXmlValue ("knownPlugins"))
        mixer.knownPlugins.recreateFromXml (*xml);
    mixer.knownPlugins.addChangeListener (this);
    mixer.knownPlugins.setCustomScanner (std::make_unique<scanner::OutOfProcessScanner>());

    engine = sysaudio::Engine::create (mixer);
    engine->onChange = [this] { refreshEngineInfo(); };

    // Top bar
    ui::setupToggle (powerButton, colours::accent);
    powerButton.setTooltip ("On: the mixer takes over the sources on its channels.\nOff: everything plays normally.");
    powerButton.onClick = [this] { setPower (powerButton.getToggleState()); };
    addAndMakeVisible (powerButton);

    titleLabel.setFont (juce::Font (juce::FontOptions (17.0f, juce::Font::bold)));
    titleLabel.setColour (juce::Label::textColourId, colours::text);
    addAndMakeVisible (titleLabel);

    statusLabel.setFont (juce::Font (juce::FontOptions (12.5f)));
    statusLabel.setColour (juce::Label::textColourId, colours::dim);
    statusLabel.setMinimumHorizontalScale (0.8f);
    addAndMakeVisible (statusLabel);

    sessionButton.onClick = [this] { showSessionMenu(); };
    addAndMakeVisible (sessionButton);
    scanButton.onClick = [this] { showScanner(); };
    scanButton.setTooltip ("Scan for AU and VST3 plug-ins");
    addAndMakeVisible (scanButton);
    stemsButton.onClick = [this] { showStems ({}); };
    stemsButton.setTooltip ("Split songs into vocals, drums, bass and instruments");
    addAndMakeVisible (stemsButton);
    tvButton.onClick = [this] { showTvMenu(); };
    tvButton.setColour (juce::TextButton::buttonOnColourId, colours::accent);
    tvButton.setColour (juce::TextButton::textColourOnId, colours::background);
    addAndMakeVisible (tvButton);
    mixer.tv.muteLocal = settings.getBoolValue ("tvMuteLocal", true);
    updateTv();

    // Channels
    channelView.setViewedComponent (&channelArea, false);
    channelView.setScrollBarsShown (false, true);
    channelView.setScrollBarThickness (10);
    addAndMakeVisible (channelView);

    addButton.setTooltip ("Add a channel: an app, all other apps, or a hardware input");
    addButton.setColour (juce::TextButton::buttonColourId, colours::strip);
    addButton.onClick = [this] { showAddMenu(); };
    channelArea.addAndMakeVisible (addButton);

    for (int k = 0; k < Mixer::numAux; ++k)
    {
        auxStrips[(size_t) k] = std::make_unique<ui::AuxStrip> (k, mixer.getAux (k), *this);
        auxStrips[(size_t) k]->onChanged = [this] { markDirty(); updateRouting(); };
        wireChain (*mixer.getAux (k).chain);
        addAndMakeVisible (*auxStrips[(size_t) k]);
    }

    wireChain (mixer.getMonitorChain());
    wireChain (mixer.getRecordChain());
    monitor.onChanged = [this] { markDirty(); updateRouting(); };
    monitor.onSolosCleared = [this] {
        for (auto& s : strips)
            s->refreshControls();
        for (auto& a : auxStrips)
            a->refreshControls();
    };
    monitor.outputBox.onChange = [this] {
        const int id = monitor.outputBox.getSelectedId();
        if (id == 1)
            mixer.outputUid.clear();
        else if (id >= 2 && id - 2 < (int) shownOutputs.size())
            mixer.outputUid = shownOutputs[(size_t) (id - 2)].uid;
        applyEngineConfig();
        markDirty();
    };
    monitor.recordBox.onChange = [this] {
        const int id = monitor.recordBox.getSelectedId();
        if (id == 1)
            mixer.recordUid.clear();
        else if (id >= 2 && id - 2 < (int) shownOutputs.size())
            mixer.recordUid = shownOutputs[(size_t) (id - 2)].uid;
        applyEngineConfig();
        markDirty();
    };
    addAndMakeVisible (monitor);

    showTape = settings.getBoolValue ("showTape", true);
    tapePanel.isEngineRunning = [this] { return engine != nullptr && engine->isRunning(); };
    tapePanel.onChanged = [this] { markDirty(); };
    tapePanel.onTapeChanged = [this] {
        settings.setValue ("tapeFile", mixer.tape.getFile().getFullPathName());
        markDirty();
    };
    addChildComponent (tapePanel);
    tapePanel.setVisible (showTape);
    if (const auto last = settings.getValue ("tapeFile"); juce::File::isAbsolutePath (last) && juce::File (last).existsAsFile())
    {
        juce::String ignored;
        mixer.tape.load (juce::File (last), ignored);
    }

    // Restore the last session (or carry over the old single-rack settings)
    mixer.onStructureChanged = [this] {
        rebuildStrips();
        applyEngineConfig();
        markDirty();
    };

    mixer.stemModelFile = StemsPanel::modelFile();
    sessionName = settings.getValue ("session");
    if (auto xml = settings.getXmlValue ("mixer"))
        mixer.restoreState (*xml);
    else if (settings.containsKey ("rack"))
        migrateOldSettings();
    else
        createDefaultSession();

    monitor.refreshControls();
    tapePanel.refreshControls();
    for (auto& a : auxStrips)
        a->refreshControls();
    updateSessionButton();
    zoomChanged();

    power = settings.getBoolValue ("power", false);
    powerButton.setToggleState (power, juce::dontSendNotification);
    rebuildStrips();
    applyEngineConfig();
    dirty = false;

    setSize (preferredWidth(), 840);
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
    if (mixer.tape.isRecording())
        tapePanel.toggleRecord();
    saveSettings();

    engine.reset(); // stops the taps: normal audio comes back
    mixer.onStructureChanged = nullptr;
    mixer.knownPlugins.removeChangeListener (this);
    closeAllEditors();
    scannerWindow.reset();
    stemsWindow.reset();
    textDialog.reset();
    strips.clear();
    setLookAndFeel (nullptr);
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    g.setColour (colours::strip);
    g.fillRect (getLocalBounds().removeFromTop (topBarHeight));
    g.setColour (colours::stripEdge);
    g.drawHorizontalLine (topBarHeight - 1, 0.0f, (float) getWidth());
}

int MainComponent::preferredWidth() const
{
    const int channelsWidth = juce::jmax (2, (int) strips.size()) * channelWidth + addColumnWidth;
    const int want = 16 + channelsWidth + 10 + Mixer::numAux * auxWidth + 6 + monitorWidth;
    const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const float zoom = getZoom ? getZoom() : 1.0f;
    const int maxW = display != nullptr ? (int) ((float) (display->userArea.getWidth() - 40) / zoom) : 1600;
    return juce::jlimit (700, juce::jmax (700, maxW), want);
}

void MainComponent::layoutWidthsChanged()
{
    settings.setValue ("channelWidth", channelWidth);
    settings.setValue ("auxWidth", auxWidth);
    settings.setValue ("monitorWidth", monitorWidth);
    resized();
}

void MainComponent::zoomChanged()
{
    zoomButton.setButtonText (juce::String (juce::roundToInt ((getZoom ? getZoom() : 1.0f) * 100.0f)) + "%");
}

void MainComponent::showZoomMenu()
{
    const float current = getZoom ? getZoom() : 1.0f;
    juce::PopupMenu menu;
    menu.addSectionHeader ("Zoom (Cmd + / Cmd - / Cmd 0)");
    for (int pct : { 75, 85, 100, 115, 125, 135, 150 })
        menu.addItem (pct, juce::String (pct) + "%", true, juce::roundToInt (current * 100.0f) == pct);
    menu.addSeparator();
    menu.addItem (1, "Reset panel sizes");
    juce::Component::SafePointer<MainComponent> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (zoomButton), [safe] (int r) {
        if (safe == nullptr || r == 0)
            return;
        if (r == 1)
            safe->resetPanelSizes();
        else if (safe->onZoom)
        {
            safe->onZoom ((float) r / 100.0f);
        }
    });
}

void MainComponent::resetPanelSizes()
{
    channelWidth = 132;
    auxWidth = 120;
    monitorWidth = 270;
    layoutWidthsChanged();
}

//==============================================================================
// Menu bar
namespace cmd
{
enum : juce::CommandID
{
    about = 0x2001, plugins,
    newSession, saveSession, saveSessionAs, splitFiles,
    power, addChannel, monitorMute, monitorDim, monitorMono, printFx, closePluginWindows,
    zoomIn, zoomOut, zoomReset, resetPanels, stemsWindow,
    minimise,
    help, copyUpdateCommand, showSessions, showStems, clearSolos,
    tapeRecord, tapePlay, tapeShow, showRecordings, tvStream
};
}

static const char* installCommand = "curl -fsSL https://raw.githubusercontent.com/JSZMoney/Undertow.Public/main/install-rack-mac.sh | bash";

juce::StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Mixer", "View", "Window", "Help" };
}

juce::PopupMenu MainComponent::appleMenuExtras()
{
    juce::PopupMenu m;
    m.addCommandItem (&commands, cmd::about);
    m.addSeparator();
    m.addCommandItem (&commands, cmd::plugins);
    return m;
}

juce::PopupMenu MainComponent::getMenuForIndex (int index, const juce::String&)
{
    juce::PopupMenu m;
    juce::Component::SafePointer<MainComponent> safe (this);

    if (index == 0) // File
    {
        auto files = sessionsFolder().findChildFiles (juce::File::findFiles, false, "*.rack");
        std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) {
            return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension()) < 0;
        });
        juce::PopupMenu open, del;
        for (auto& f : files)
        {
            const auto name = f.getFileNameWithoutExtension();
            open.addItem (name, true, name == sessionName, [safe, f] { if (safe != nullptr) safe->loadSession (f); });
            del.addItem (name, [f] { f.deleteFile(); });
        }

        m.addCommandItem (&commands, cmd::newSession);
        m.addSubMenu ("Open Session", open, ! files.isEmpty());
        m.addSeparator();
        m.addCommandItem (&commands, cmd::saveSession);
        m.addCommandItem (&commands, cmd::saveSessionAs);
        m.addSubMenu ("Delete Session", del, ! files.isEmpty());
        m.addSeparator();
        m.addCommandItem (&commands, cmd::splitFiles);
       #if ! JUCE_MAC
        m.addSeparator();
        m.addCommandItem (&commands, juce::StandardApplicationCommandIDs::quit);
       #endif
    }
    else if (index == 1) // Mixer
    {
        m.addCommandItem (&commands, cmd::power);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::addChannel);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::monitorMute);
        m.addCommandItem (&commands, cmd::monitorDim);
        m.addCommandItem (&commands, cmd::monitorMono);
        m.addCommandItem (&commands, cmd::printFx);
        m.addCommandItem (&commands, cmd::clearSolos);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::tapeRecord);
        m.addCommandItem (&commands, cmd::tapePlay);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::tvStream);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::closePluginWindows);
       #if ! JUCE_MAC
        m.addCommandItem (&commands, cmd::plugins);
       #endif
    }
    else if (index == 2) // View
    {
        m.addCommandItem (&commands, cmd::zoomIn);
        m.addCommandItem (&commands, cmd::zoomOut);
        m.addCommandItem (&commands, cmd::zoomReset);
        juce::PopupMenu sizes;
        const int current = juce::roundToInt ((getZoom ? getZoom() : 1.0f) * 100.0f);
        for (int pct : { 75, 85, 100, 115, 125, 135, 150 })
            sizes.addItem (juce::String (pct) + "%", true, pct == current,
                           [safe, pct] { if (safe != nullptr && safe->onZoom) safe->onZoom ((float) pct / 100.0f); });
        m.addSubMenu ("Zoom", sizes);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::tapeShow);
        m.addCommandItem (&commands, cmd::resetPanels);
    }
    else if (index == 3) // Window
    {
        m.addCommandItem (&commands, cmd::minimise);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::stemsWindow);
        m.addCommandItem (&commands, cmd::closePluginWindows);
        if (! editorWindows.empty())
        {
            m.addSeparator();
            for (auto& [key, w] : editorWindows)
            {
                juce::Component::SafePointer<juce::DocumentWindow> win (w.get());
                m.addItem (w->getName(), [win] { if (win != nullptr) win->toFront (true); });
            }
        }
    }
    else if (index == 4) // Help
    {
        m.addCommandItem (&commands, cmd::help);
        m.addCommandItem (&commands, cmd::copyUpdateCommand);
        m.addSeparator();
        m.addCommandItem (&commands, cmd::showSessions);
        m.addCommandItem (&commands, cmd::showStems);
        m.addCommandItem (&commands, cmd::showRecordings);
       #if ! JUCE_MAC
        m.addSeparator();
        m.addCommandItem (&commands, cmd::about);
       #endif
    }
    return m;
}

void MainComponent::getAllCommands (juce::Array<juce::CommandID>& c)
{
    c.addArray ({ cmd::about, cmd::plugins, cmd::newSession, cmd::saveSession, cmd::saveSessionAs, cmd::splitFiles,
                  cmd::power, cmd::addChannel, cmd::monitorMute, cmd::monitorDim, cmd::monitorMono, cmd::printFx,
                  cmd::closePluginWindows, cmd::zoomIn, cmd::zoomOut, cmd::zoomReset, cmd::resetPanels,
                  cmd::stemsWindow, cmd::minimise, cmd::help, cmd::copyUpdateCommand, cmd::showSessions,
                  cmd::showStems, cmd::clearSolos, cmd::tapeRecord, cmd::tapePlay,
                  cmd::tapeShow, cmd::showRecordings, cmd::tvStream });
}

void MainComponent::getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    using KP = juce::KeyPress;
    const auto cmdKey = juce::ModifierKeys::commandModifier;
    const auto shiftCmd = juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier;
    const auto altCmd = juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier;
    const float zoom = getZoom ? getZoom() : 1.0f;

    switch (id)
    {
        case cmd::about: info.setInfo ("About Undertow Rack", {}, "App", 0); break;
        case cmd::plugins:
            info.setInfo ("Plug-ins...", "Find and manage AU/VST3 plug-ins", "App", 0);
            info.addDefaultKeypress (',', cmdKey);
            break;
        case cmd::newSession:
            info.setInfo ("New Session", {}, "File", 0);
            info.addDefaultKeypress ('n', cmdKey);
            break;
        case cmd::saveSession:
            info.setInfo (sessionName.isEmpty() ? juce::String ("Save Session") : "Save Session \"" + sessionName + "\"", {}, "File", 0);
            info.addDefaultKeypress ('s', cmdKey);
            break;
        case cmd::saveSessionAs:
            info.setInfo ("Save Session As...", {}, "File", 0);
            info.addDefaultKeypress ('s', shiftCmd);
            break;
        case cmd::splitFiles:
            info.setInfo ("Split Songs into Stems...", "Choose audio files to split", "File", 0);
            info.addDefaultKeypress ('o', cmdKey);
            break;
        case cmd::power:
            info.setInfo ("Power", "Turn processing on or off", "Mixer", 0);
            info.setTicked (power);
            info.addDefaultKeypress ('p', shiftCmd);
            break;
        case cmd::addChannel:
            info.setInfo ("Add Channel...", {}, "Mixer", 0);
            info.addDefaultKeypress ('t', cmdKey);
            break;
        case cmd::monitorMute:
            info.setInfo ("Mute Monitor", {}, "Mixer", 0);
            info.setTicked (mixer.monitorMute.load());
            info.addDefaultKeypress ('m', shiftCmd);
            break;
        case cmd::monitorDim:
            info.setInfo ("Dim Monitor (-20 dB)", {}, "Mixer", 0);
            info.setTicked (mixer.dim.load());
            info.addDefaultKeypress ('d', shiftCmd);
            break;
        case cmd::monitorMono:
            info.setInfo ("Mono Monitor", {}, "Mixer", 0);
            info.setTicked (mixer.mono.load());
            break;
        case cmd::printFx:
            info.setInfo ("Print FX to Record Bus", {}, "Mixer", 0);
            info.setTicked (mixer.printFx.load());
            break;
        case cmd::closePluginWindows:
            info.setInfo ("Close All Plug-in Windows", {}, "Window", 0);
            info.setActive (! editorWindows.empty());
            info.addDefaultKeypress ('w', altCmd);
            break;
        case cmd::zoomIn:
            info.setInfo ("Zoom In", {}, "View", 0);
            info.setActive (zoom < 1.5f - 0.001f);
            info.addDefaultKeypress ('=', cmdKey);
            info.addDefaultKeypress ('+', cmdKey);
            break;
        case cmd::zoomOut:
            info.setInfo ("Zoom Out", {}, "View", 0);
            info.setActive (zoom > 0.75f + 0.001f);
            info.addDefaultKeypress ('-', cmdKey);
            break;
        case cmd::zoomReset:
            info.setInfo ("Actual Size", {}, "View", 0);
            info.addDefaultKeypress ('0', cmdKey);
            break;
        case cmd::resetPanels: info.setInfo ("Reset Panel Sizes", {}, "View", 0); break;
        case cmd::stemsWindow:
            info.setInfo ("Stems", {}, "Window", 0);
            info.setTicked (stemsWindow != nullptr);
            break;
        case cmd::minimise:
            info.setInfo ("Minimize", {}, "Window", 0);
            info.addDefaultKeypress ('m', cmdKey);
            break;
        case cmd::help: info.setInfo ("Undertow Rack Help", "Opens the guide on GitHub", "Help", 0); break;
        case cmd::copyUpdateCommand:
            info.setInfo ("Copy Update Command", "Copies the Terminal command that installs the latest version", "Help", 0);
            break;
        case cmd::showSessions: info.setInfo ("Show Sessions Folder", {}, "Help", 0); break;
        case cmd::clearSolos:
            info.setInfo ("Clear All Solos", {}, "Mixer", 0);
            info.setActive (mixer.anySoloed());
            info.addDefaultKeypress ('k', altCmd);
            break;
        case cmd::showStems: info.setInfo ("Show Stems Folder", {}, "Help", 0); break;
        case cmd::showRecordings: info.setInfo ("Show Recordings Folder", {}, "Help", 0); break;
        case cmd::tapeRecord:
            info.setInfo (mixer.tape.isRecording() ? "Stop Cassette Recording" : "Record to Cassette", {}, "Mixer", 0);
            info.addDefaultKeypress ('r', cmdKey);
            break;
        case cmd::tapePlay:
            info.setInfo (mixer.tape.isPlaying() ? "Pause Cassette" : "Play Cassette", {}, "Mixer", 0);
            info.setActive (mixer.tape.hasTape());
            info.addDefaultKeypress ('p', altCmd);
            break;
        case cmd::tvStream:
            info.setInfo (mixer.tv.isActive() ? "Stop Streaming to TV" : "Stream to TV...", {}, "Mixer", 0);
            break;
        case cmd::tapeShow:
            info.setInfo ("Cassette Deck", "Show or hide the cassette deck", "View", 0);
            info.setTicked (showTape);
            break;
        default: break;
    }
}

bool MainComponent::perform (const InvocationInfo& info)
{
    juce::Component::SafePointer<MainComponent> safe (this);
    const float zoom = getZoom ? getZoom() : 1.0f;
    auto refreshMonitor = [this] { monitor.refreshControls(); markDirty(); commands.commandStatusChanged(); };

    switch (info.commandID)
    {
        case cmd::about: showAbout(); break;
        case cmd::plugins: showScanner(); break;
        case cmd::newSession: newSession(); break;
        case cmd::saveSession:
            if (sessionName.isEmpty())
                return perform (InvocationInfo (cmd::saveSessionAs));
            saveSessionAs (sessionName);
            break;
        case cmd::saveSessionAs:
            askForText ("Save session", "Session name:", sessionName,
                        [safe] (const juce::String& name) { if (safe != nullptr) safe->saveSessionAs (name); });
            break;
        case cmd::splitFiles:
            showStems();
            if (auto* panel = dynamic_cast<StemsPanel*> (stemsWindow->getContentComponent()))
                panel->chooseFiles();
            break;
        case cmd::power: setPower (! power); break;
        case cmd::addChannel: showAddMenu(); break;
        case cmd::monitorMute: mixer.monitorMute = ! mixer.monitorMute.load(); refreshMonitor(); break;
        case cmd::monitorDim: mixer.dim = ! mixer.dim.load(); refreshMonitor(); break;
        case cmd::monitorMono: mixer.mono = ! mixer.mono.load(); refreshMonitor(); break;
        case cmd::printFx: mixer.printFx = ! mixer.printFx.load(); refreshMonitor(); updateRouting(); break;
        case cmd::closePluginWindows: closeAllEditors(); break;
        case cmd::zoomIn: if (onZoom) onZoom (zoom + 0.1f); break;
        case cmd::zoomOut: if (onZoom) onZoom (zoom - 0.1f); break;
        case cmd::zoomReset: if (onZoom) onZoom (1.0f); break;
        case cmd::resetPanels: resetPanelSizes(); break;
        case cmd::stemsWindow: showStems(); break;
        case cmd::minimise:
            if (auto* peer = getPeer())
                peer->setMinimised (true);
            break;
        case cmd::help: juce::URL ("https://github.com/JSZMoney/Undertow.Public/blob/main/console/README.md").launchInDefaultBrowser(); break;
        case cmd::copyUpdateCommand:
            juce::SystemClipboard::copyTextToClipboard (installCommand);
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Update command copied",
                "Paste it into Terminal and press Return to install the latest Undertow Rack. "
                "Quit Rack first; your sessions and settings are kept.\n\n" + juce::String (installCommand), "OK", this);
            break;
        case cmd::showSessions: sessionsFolder().revealToUser(); break;
        case cmd::showRecordings:
            TapeDeck::outputRoot().createDirectory();
            TapeDeck::outputRoot().revealToUser();
            break;
        case cmd::tapeRecord:
            setTapeVisible (true);
            tapePanel.toggleRecord();
            break;
        case cmd::tapePlay: tapePanel.togglePlay(); break;
        case cmd::tapeShow: setTapeVisible (! showTape); break;
        case cmd::tvStream:
            if (mixer.tv.isActive())
                mixer.tv.stop();
            else
                showTvMenu();
            break;
        case cmd::clearSolos:
            mixer.clearSolos();
            if (monitor.onSolosCleared)
                monitor.onSolosCleared();
            markDirty();
            break;
        case cmd::showStems:
        {
            auto dir = StemsPanel::outputRoot();
            dir.createDirectory();
            dir.revealToUser();
            break;
        }
        default: return false;
    }
    return true;
}

void MainComponent::setTapeVisible (bool on)
{
    showTape = on;
    settings.setValue ("showTape", on);
    tapePanel.setVisible (on);
    resized();
}

void MainComponent::showTvMenu()
{
    if (mixer.tv.isActive() || settings.getValue ("tvLocation").isNotEmpty() || ! mixer.tv.getDevices().empty())
    {
        openTvMenu();
        return;
    }
    tvMenuWaiting = true;
    mixer.tv.search();
}

void MainComponent::openTvMenu()
{
    juce::Component::SafePointer<MainComponent> safe (this);
    juce::PopupMenu menu;
    auto& tv = mixer.tv;

    if (tv.isActive())
    {
        menu.addItem ("Stop streaming to " + tv.getName(), [safe] { if (safe != nullptr) safe->mixer.tv.stop(); });
    }
    else
    {
        auto devices = tv.getDevices();
        const auto lastLocation = settings.getValue ("tvLocation"), lastName = settings.getValue ("tvName");
        if (lastLocation.isNotEmpty()
            && std::none_of (devices.begin(), devices.end(),
                             [&] (auto& d) { return d.location == lastLocation || d.name == lastName; }))
            devices.insert (devices.begin(), { lastName, lastLocation, {}, {}, 0 });

        if (! power && ! devices.empty())
            menu.addSectionHeader ("Turn POWER on to stream");
        for (auto& d : devices)
            menu.addItem ("Stream to " + d.name, power, false, [safe, d] {
                if (safe == nullptr)
                    return;
                safe->settings.setValue ("tvLocation", d.location);
                safe->settings.setValue ("tvName", d.name);
                safe->mixer.tv.start (d.location, d.name);
            });
        if (devices.empty())
            menu.addItem ("No TVs found. Check that Renderer is on and it's on this network", false, false, nullptr);
        menu.addItem (devices.empty() ? "Look again" : "Look for TVs", ! tv.isSearching(), false, [safe] {
            if (safe == nullptr)
                return;
            safe->tvMenuWaiting = true;
            safe->mixer.tv.search();
        });
    }
    menu.addSeparator();
    menu.addItem ("Mute this Mac while streaming", true, tv.muteLocal.load(), [safe] {
        if (safe == nullptr)
            return;
        const bool on = ! safe->mixer.tv.muteLocal.load();
        safe->mixer.tv.muteLocal = on;
        safe->settings.setValue ("tvMuteLocal", on);
    });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (tvButton));
}

void MainComponent::updateTv()
{
    auto& tv = mixer.tv;
    if (tvMenuWaiting && ! tv.isSearching())
    {
        tvMenuWaiting = false;
        openTvMenu();
    }

    const auto state = tv.getState();
    const bool live = state == TvStream::State::live;
    tvButton.setToggleState (live, juce::dontSendNotification);
    tvButton.setButtonText (live ? "TV LIVE" : (tv.isActive() || tvMenuWaiting ? "TV ..." : "TV"));
    tvButton.setTooltip (live ? "Streaming the monitor mix to " + tv.getName() + ". The TV plays it a couple of seconds late."
                              : (tv.isActive() ? "Connecting to " + tv.getName()
                                               : (tvMenuWaiting ? juce::String ("Looking for TVs")
                                                                : juce::String ("Stream the monitor mix to a TV on your network"))));

    if (state != shownTvState)
    {
        shownTvState = state;
        if (state == TvStream::State::failed)
        {
            const auto why = tv.getError();
            tv.clearError();
            shownTvState = TvStream::State::idle;
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't stream to the TV", why, "OK", this);
        }
    }
}

void MainComponent::showAbout()
{
    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon,
        "Undertow Rack " + juce::JUCEApplication::getInstance()->getApplicationVersion(),
        "A Console-style mixer for your Mac's audio: every app on its own channel strip, with AU/VST3 "
        "inserts, sends, a record bus, and stem splitting.\n\n"
        "Stem separation: HTDemucs v4 by Meta (MIT licence), run with ONNX Runtime (MIT) and pocketfft (BSD).\n"
        "Built with JUCE.",
        "OK", this);
}

juce::String MainComponent::menuStateKey() const
{
    juce::String k;
    k << (int) power << (int) mixer.monitorMute.load() << (int) mixer.dim.load() << (int) mixer.mono.load()
      << (int) mixer.printFx.load() << (int) mixer.anySoloed() << (int) editorWindows.size() << (int) (stemsWindow != nullptr)
      << (int) mixer.tape.isRecording() << (int) mixer.tape.isPlaying() << (int) mixer.tape.hasTape() << (int) showTape << (int) mixer.tv.isActive() << sessionName
      << "|" << (getZoom ? getZoom() : 1.0f);
    return k;
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    auto bar = r.removeFromTop (topBarHeight).reduced (10, 8);
    powerButton.setBounds (bar.removeFromLeft (84));
    bar.removeFromLeft (12);
    titleLabel.setBounds (bar.removeFromLeft (150));
    scanButton.setBounds (bar.removeFromRight (96));
    bar.removeFromRight (8);
    stemsButton.setBounds (bar.removeFromRight (80));
    bar.removeFromRight (8);
    tvButton.setBounds (bar.removeFromRight (62));
    bar.removeFromRight (8);
    zoomButton.setBounds (bar.removeFromRight (62));
    bar.removeFromRight (8);
    sessionButton.setBounds (bar.removeFromRight (200));
    bar.removeFromRight (12);
    statusLabel.setBounds (bar);

    r = r.reduced (8, 8);
    // Keep at least ~one channel visible: shrink the right-hand sections if the window is narrow
    const int rightWanted = monitorWidth + 8 + Mixer::numAux * auxWidth + 10;
    const int squeeze = juce::jmax (0, rightWanted - (r.getWidth() - channelWidth - addColumnWidth));
    const int monW = juce::jmax (200, monitorWidth - squeeze);
    monitor.setBounds (r.removeFromRight (monW));
    monitorDivider.setBounds (r.removeFromRight (8));
    auto auxArea = r.removeFromRight (Mixer::numAux * auxWidth).withTrimmedBottom (10);
    if (showTape)
    {
        tapePanel.setBounds (auxArea.removeFromBottom (ui::TapePanel::height));
        auxArea.removeFromBottom (8);
    }
    for (int k = Mixer::numAux - 1; k >= 0; --k)
        auxStrips[(size_t) k]->setBounds (auxArea.removeFromRight (auxWidth));
    auxDivider.setBounds (r.removeFromRight (10));
    channelView.setBounds (r);

    const int h = r.getHeight() - 10;
    int x = 0;
    for (size_t i = 0; i < strips.size(); ++i)
    {
        strips[i]->setBounds (x, 0, channelWidth, h);
        x += channelWidth;
        if (i < stripDividers.size())
        {
            stripDividers[i]->setBounds (x - 4, 0, 8, h);
            stripDividers[i]->toFront (false);
        }
    }
    addButton.setBounds (x + 4, 0, addColumnWidth - 8, h);
    channelArea.setSize (x + addColumnWidth, h);
}

//==============================================================================
void MainComponent::setPower (bool on)
{
    power = on;
    if (! on && mixer.tape.isRecording())
        tapePanel.toggleRecord();
    if (! on)
    {
        mixer.tape.pause();
        if (mixer.tv.isActive())
            mixer.tv.stop();
    }
    powerButton.setToggleState (on, juce::dontSendNotification);
    applyEngineConfig();
    markDirty();
}

void MainComponent::applyEngineConfig()
{
    if (engine == nullptr)
        return;
    sysaudio::Config c;
    c.power = power;
    c.sources = mixer.sources();
    c.outputUid = mixer.outputUid;
    c.recordUid = mixer.recordUid;
    c.inputUid = mixer.inputUid;
    engine->setConfig (c);
    refreshEngineInfo();
}

void MainComponent::refreshEngineInfo()
{
    if (engine == nullptr)
        return;

    juce::String status = utf8 (engine->status());
    if (engine->isRunning())
    {
        const float load = engine->takeDspLoad();
        const int drops = engine->dropouts();
        status << juce::String::fromUTF8 ("  \xc2\xb7  DSP ") << juce::roundToInt (load * 100.0f) << "%";
        if (drops > 0)
            status << juce::String::fromUTF8 ("  \xc2\xb7  ") << drops << (drops == 1 ? " dropout" : " dropouts");
        statusLabel.setTooltip ("DSP: how much of each audio buffer's time the mixer and plug-ins use (peak over the last second). "
                                "Near or over 100% means crackles.\nDropouts: times macOS reported the audio arriving late "
                                "since Power was turned on.");
        statusLabel.setColour (juce::Label::textColourId, drops > 0 || load > 0.8f ? colours::solo : colours::accent);
    }
    else
    {
        statusLabel.setColour (juce::Label::textColourId, colours::dim);
    }
    statusLabel.setText (status, juce::dontSendNotification);

    // Engine sources skip stem channels, so count only the others
    int engineIndex = 0;
    for (int i = 0; i < (int) strips.size(); ++i)
    {
        auto& strip = *strips[(size_t) i];
        auto& ch = strip.channel;
        if (ch.source.kind == sysaudio::SourceKind::stem)
        {
            const auto* sp = ch.parent != nullptr ? ch.parent->splitter.get() : nullptr;
            const bool live = power && sp != nullptr && sp->getState() == LiveSplitter::State::live;
            const auto st = ! power ? sysaudio::SourceState::off
                                    : (live ? sysaudio::SourceState::live : sysaudio::SourceState::notRunning);
            strip.setState (st, ch.name + ": " + (live ? juce::String ("live stem") : juce::String ("waiting for the stem split"))
                                    + "\nClick for channel options");
            continue;
        }

        const auto st = engine->sourceState (engineIndex++);
        strip.setState (st, ch.name + ": " + stateText (st) + "\nClick for channel options");

        if (ch.splitter != nullptr)
        {
            strip.setSubtitle (subtitleFor (ch));
            strip.setSplit (true);
        }
    }

    juce::String rec;
    if (mixer.recordUid.empty())
        rec = "Record it on the cassette deck, or choose a loopback device (e.g. Serato Virtual Audio) to send it to Audition, OBS...";
    else if (engine->isRecording())
        rec = "Live: pick this device as the input in your recording app.";
    else
        rec = power ? "Not sending: see the status line at the top." : "Turn Power on to send the record bus.";
    monitor.recordStatus.setText (rec, juce::dontSendNotification);

    refreshDevices();
}

void MainComponent::refreshDevices()
{
    auto outs = engine->outputDevices();
    auto ins = engine->inputDevices();
    auto defOut = engine->defaultOutputName();
    auto defIn = engine->defaultInput().name;

    auto same = [] (const std::vector<sysaudio::Device>& a, const std::vector<sysaudio::Device>& b) {
        return a.size() == b.size() && std::equal (a.begin(), a.end(), b.begin(), [] (auto& x, auto& y) {
                   return x.uid == y.uid && x.name == y.name;
               });
    };

    const bool unchanged = same (outs, shownOutputs) && same (ins, shownInputs) && defOut == shownDefaultOut
                        && defIn == shownDefaultIn && monitor.outputBox.getNumItems() > 0;

    auto select = [] (juce::ComboBox& box, const std::vector<sysaudio::Device>& list, const std::string& uid) {
        int id = 1;
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].uid == uid)
                id = (int) i + 2;
        if (! uid.empty() && id == 1)
        {
            if (box.indexOfItemId (1000) < 0)
                box.addItem ("(not connected)", 1000);
            box.setItemEnabled (1000, false);
            id = 1000;
        }
        box.setSelectedId (id, juce::dontSendNotification);
    };

    if (! unchanged)
    {
        shownOutputs = std::move (outs);
        shownInputs = std::move (ins);
        shownDefaultOut = defOut;
        shownDefaultIn = defIn;

        auto fill = [] (juce::ComboBox& box, const juce::String& first, const std::vector<sysaudio::Device>& list) {
            box.clear (juce::dontSendNotification);
            box.addItem (first, 1);
            box.addSeparator();
            for (size_t i = 0; i < list.size(); ++i)
                box.addItem (utf8 (list[i].name), (int) i + 2);
        };
        fill (monitor.outputBox, "System default (" + utf8 (defOut) + ")", shownOutputs);
        fill (monitor.recordBox, "None", shownOutputs);
    }

    select (monitor.outputBox, shownOutputs, mixer.outputUid);
    select (monitor.recordBox, shownOutputs, mixer.recordUid);
}

//==============================================================================
void MainComponent::wireChain (PluginChain& chain)
{
    auto* c = &chain;
    chain.onSlotAboutToChange = [this, c] (int slot) { closeEditor (c, slot); };
    chain.onSlotChanged = [this] (int) {
        refreshAllSlots();
        markDirty();
    };
}

void MainComponent::rebuildStrips()
{
    // Close editors of channels that are gone
    std::set<PluginChain*> live;
    for (int i = 0; i < mixer.getNumChannels(); ++i)
        live.insert (mixer.getChannel (i).chain.get());
    for (int k = 0; k < Mixer::numAux; ++k)
        live.insert (mixer.getAux (k).chain.get());
    live.insert (&mixer.getMonitorChain());
    live.insert (&mixer.getRecordChain());
    for (auto it = editorWindows.begin(); it != editorWindows.end();)
        it = live.count (it->first.first) == 0 ? editorWindows.erase (it) : std::next (it);

    strips.clear();
    for (int i = 0; i < mixer.getNumChannels(); ++i)
    {
        auto& ch = mixer.getChannel (i);
        auto strip = std::make_unique<ui::ChannelStrip> (ch, *this);
        const int uid = ch.uid;
        strip->onNameClicked = [this, uid] { showChannelMenu (uid); };
        strip->onChanged = [this] { markDirty(); updateRouting(); };
        strip->setSubtitle (subtitleFor (ch));
        wireChain (*ch.chain);
        channelArea.addAndMakeVisible (*strip);
        strips.push_back (std::move (strip));
    }

    // A divider at each strip's right edge: drag to make all channel strips wider/narrower
    stripDividers.clear();
    for (size_t i = 0; i < strips.size(); ++i)
    {
        auto d = std::make_unique<Divider>();
        d->setTooltip ("Drag to resize the channel strips");
        d->onStart = [this] { dragStart = channelWidth; };
        d->onDrag = [this, i] (int dx) {
            channelWidth = juce::jlimit (112, 240, dragStart + dx / (int) (i + 1));
            layoutWidthsChanged();
        };
        channelArea.addAndMakeVisible (*d);
        stripDividers.push_back (std::move (d));
    }

    if (getWidth() > 0 && getWidth() < preferredWidth())
        setSize (preferredWidth(), getHeight());
    resized();
    refreshEngineInfo();
    updateRouting();
}

juce::String MainComponent::defaultInputName (int channel, bool stereo) const
{
    return stereo ? "In " + juce::String (channel + 1) + "-" + juce::String (channel + 2)
                  : "In " + juce::String (channel + 1);
}

void MainComponent::showAddMenu()
{
    std::set<std::string> taken;
    std::vector<sysaudio::SourceSpec> existingInputs;
    bool hasOther = false;
    for (int i = 0; i < mixer.getNumChannels(); ++i)
    {
        const auto& s = mixer.getChannel (i).source;
        if (s.kind == sysaudio::SourceKind::app)
            taken.insert (s.appId);
        if (s.kind == sysaudio::SourceKind::input)
            existingInputs.push_back (s);
        hasOther = hasOther || s.kind == sysaudio::SourceKind::otherApps;
    }

    const auto apps = engine->audioApps();
    const auto devices = engine->inputDevices();

    juce::PopupMenu menu;
    menu.addSectionHeader ("Apps");
    for (size_t i = 0; i < apps.size(); ++i)
        menu.addItem (addAppBase + (int) i, utf8 (apps[i].name) + (apps[i].playing ? juce::String::fromUTF8 ("  \xe2\x96\xb6") : ""),
                      taken.count (apps[i].id) == 0);
    if (apps.empty())
        menu.addItem (-1, "No apps are using audio yet", false);
    menu.addItem (addOtherApps, "Other apps (everything not on its own channel)", ! hasOther);

    // Inputs: virtual (loopback) devices first, as V1, V2... stereo pairs, then hardware
    std::vector<InputChoice> choices;
    auto addChoice = [&] (juce::PopupMenu& m, const sysaudio::Device& d, int channel, bool stereo,
                          const juce::String& name, const juce::String& label) {
        sysaudio::SourceSpec spec;
        spec.kind = sysaudio::SourceKind::input;
        spec.deviceUid = d.uid;
        spec.inputChannel = channel;
        spec.stereo = stereo;
        const bool exists = std::find (existingInputs.begin(), existingInputs.end(), spec) != existingInputs.end();
        m.addItem (addInputBase + (int) choices.size(), label, ! exists);
        choices.push_back ({ spec, name });
    };

    bool anyVirtual = false;
    for (auto& d : devices)
    {
        if (! d.isVirtual || d.inputChannels < 2)
            continue;
        anyVirtual = true;
        menu.addSectionHeader ("Virtual: " + utf8 (d.name));
        juce::PopupMenu sub;
        const int pairs = d.inputChannels / 2;
        for (int p = 0; p < pairs; ++p)
        {
            const auto v = "V" + juce::String (p + 1);
            addChoice (p < 4 ? menu : sub, d, 2 * p, true, v,
                       v + "   (" + juce::String (2 * p + 1) + "-" + juce::String (2 * p + 2) + ")");
        }
        if (pairs > 4)
            menu.addSubMenu ("V5 - V" + juce::String (pairs), sub);
    }
    if (! anyVirtual)
    {
        menu.addSectionHeader ("Virtual");
        menu.addItem (-1, "No loopback device found (e.g. BlackHole 16ch)", false);
    }

    for (auto& d : devices)
    {
        if (d.isVirtual)
            continue;
        menu.addSectionHeader ("Inputs: " + utf8 (d.name));
        const bool mic = d.inputChannels == 1;
        for (int c = 0; c < d.inputChannels; ++c)
            addChoice (menu, d, c, false, mic ? juce::String ("Mic") : defaultInputName (c, false), defaultInputName (c, false));
        for (int c = 0; c + 1 < d.inputChannels; c += 2)
            addChoice (menu, d, c, true, defaultInputName (c, true), defaultInputName (c, true) + " (stereo)");
    }

    juce::Component::SafePointer<MainComponent> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (addButton),
        [safe, apps, choices] (int result) {
            if (safe == nullptr || result <= 0)
                return;
            sysaudio::SourceSpec s;
            juce::String name;
            if (result == addOtherApps)
            {
                s.kind = sysaudio::SourceKind::otherApps;
                name = "Other apps";
            }
            else if (result >= addInputBase && result - addInputBase < (int) choices.size())
            {
                s = choices[(size_t) (result - addInputBase)].spec;
                name = choices[(size_t) (result - addInputBase)].name;
            }
            else if (result >= addAppBase && result - addAppBase < (int) apps.size())
            {
                s.kind = sysaudio::SourceKind::app;
                s.appId = apps[(size_t) (result - addAppBase)].id;
                name = utf8 (apps[(size_t) (result - addAppBase)].name);
            }
            else
            {
                return;
            }
            safe->mixer.addChannel (s, name);
            safe->channelView.setViewPosition (safe->channelArea.getWidth(), 0);
        });
}

void MainComponent::showChannelMenu (int uid)
{
    auto* ch = mixer.findChannel (uid);
    if (ch == nullptr)
        return;

    int index = 0;
    for (int i = 0; i < mixer.getNumChannels(); ++i)
        if (mixer.getChannel (i).uid == uid)
            index = i;

    juce::String source;
    switch (ch->source.kind)
    {
        case sysaudio::SourceKind::app: source = "App: " + utf8 (engine->appName (ch->source.appId)); break;
        case sysaudio::SourceKind::otherApps: source = "Every app without its own channel"; break;
        case sysaudio::SourceKind::input:
        {
            const auto d = engine->deviceInfo (ch->source.deviceUid);
            const auto chans = ch->source.stereo ? juce::String (ch->source.inputChannel + 1) + "-" + juce::String (ch->source.inputChannel + 2)
                                                 : juce::String (ch->source.inputChannel + 1);
            source = (d.name.empty() ? juce::String ("Input device (not connected)") : utf8 (d.name)) + ", channel" + (ch->source.stereo ? "s " : " ") + chans;
            break;
        }
        case sysaudio::SourceKind::stem:
            source = "Live stem of " + (ch->parent != nullptr ? ch->parent->name : juce::String ("(missing channel)"));
            break;
    }

    const bool isStem = ch->source.kind == sysaudio::SourceKind::stem;
    const bool split = ch->splitter != nullptr;

    juce::PopupMenu menu;
    menu.addSectionHeader (source);
    menu.addItem (1, "Rename...");
    menu.addItem (2, "Move left", index > 0 && ! isStem && ! split);
    menu.addItem (3, "Move right", index < mixer.getNumChannels() - 1 && ! isStem && ! split);
    menu.addSeparator();
    if (! isStem)
        menu.addItem (5, split ? "Stop splitting into stems" : "Split into stems (live)...");
    menu.addItem (4, split ? "Remove channel (and its stems)" : "Remove channel");

    juce::Component::SafePointer<MainComponent> safe (this);
    juce::Component* target = index < (int) strips.size() ? (juce::Component*) strips[(size_t) index].get() : this;
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target), [safe, uid] (int result) {
        if (safe == nullptr)
            return;
        auto* c = safe->mixer.findChannel (uid);
        if (c == nullptr)
            return;
        if (result == 1)
        {
            safe->askForText ("Rename channel", "Channel name:", c->name, [safe, uid] (const juce::String& text) {
                if (safe == nullptr)
                    return;
                if (auto* cc = safe->mixer.findChannel (uid); cc != nullptr && text.trim().isNotEmpty())
                {
                    cc->name = text.trim();
                    for (auto& s : safe->strips)
                        s->refreshControls();
                    safe->markDirty();
                }
            });
        }
        else if (result == 2 || result == 3)
        {
            safe->mixer.moveChannel (uid, result == 2 ? -1 : 1);
        }
        else if (result == 4)
        {
            for (int i = 0; i < safe->mixer.getNumChannels(); ++i)
                if (auto& x = safe->mixer.getChannel (i); x.uid == uid || x.stemOf == uid)
                    safe->closeEditorsFor (x.chain.get());
            safe->mixer.removeChannel (uid);
        }
        else if (result == 5)
        {
            if (c->splitter != nullptr)
            {
                for (int i = 0; i < safe->mixer.getNumChannels(); ++i)
                    if (auto& x = safe->mixer.getChannel (i); x.stemOf == uid)
                        safe->closeEditorsFor (x.chain.get());
                safe->mixer.setStems (uid, false);
            }
            else
            {
                safe->askToSplit (uid);
            }
        }
    });
}

void MainComponent::askToSplit (int uid)
{
    auto* c = mixer.findChannel (uid);
    if (c == nullptr)
        return;
    juce::Component::SafePointer<MainComponent> safe (this);
    const auto message = juce::String ("Split \"") + c->name + "\" into Vocals, Drums, Bass and Instruments channels, live?\n\n"
        "The stems play about 5-7 seconds behind the source (the model needs to hear a few seconds of music), "
        "and it uses a fair share of the CPU. This channel's fader then sets the level going into the split."
        + (StemsPanel::modelFile().existsAsFile() ? juce::String()
                                                    : juce::String ("\n\nThe separation model (~170 MB) downloads first."));
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                      .withTitle ("Live stems")
                                      .withMessage (message)
                                      .withButton ("Split")
                                      .withButton ("Cancel")
                                      .withAssociatedComponent (this),
                                  [safe, uid] (int result) {
                                      if (safe == nullptr || result != 1)
                                          return;
                                      if (! StemsPanel::modelFile().existsAsFile())
                                      {
                                          safe->showStems ({});
                                          if (auto* panel = dynamic_cast<StemsPanel*> (safe->stemsWindow->getContentComponent()))
                                              panel->downloadModel();
                                      }
                                      safe->mixer.setStems (uid, true);
                                  });
}

//==============================================================================
void MainComponent::slotClicked (PluginChain& chain, int slot, juce::Component& target, const juce::String& owner, bool asMenu)
{
    auto* plugin = chain.getPlugin (slot);
    if (! asMenu && plugin != nullptr)
    {
        openEditor (chain, slot, owner);
        return;
    }

    const auto types = mixer.knownPlugins.getTypes();
    juce::PopupMenu menu;

    if (plugin != nullptr)
    {
        menu.addSectionHeader (plugin->getName());
        menu.addItem (1, "Open editor");
        menu.addItem (2, "Bypass", true, chain.isBypassed (slot));
        menu.addItem (3, "Remove");
        menu.addSeparator();
    }

    juce::PopupMenu plugins;
    if (types.isEmpty())
        plugins.addItem (-1, "No plug-ins found yet. Scan first.", false);
    else
        juce::KnownPluginList::addToMenu (plugins, types, juce::KnownPluginList::sortByManufacturer,
                                          plugin != nullptr ? plugin->getPluginDescription().createIdentifierString()
                                                            : juce::String());

    if (plugin != nullptr)
        menu.addSubMenu ("Replace with", plugins);
    else
        menu = plugins;

    menu.addSeparator();
    if (plugin == nullptr && chain.isLoading (slot))
        menu.addItem (3, "Cancel loading");
    menu.addItem (4, "Scan for plug-ins...");

    juce::Component::SafePointer<MainComponent> safe (this);
    auto* chainPtr = &chain;
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target),
        [safe, chainPtr, slot, types, owner] (int result) {
            if (safe == nullptr || result == 0)
                return;
            // The chain may have gone with its channel while the menu was open
            if (! safe->chainExists (chainPtr))
                return;

            if (result == 1)
                safe->openEditor (*chainPtr, slot, owner);
            else if (result == 2)
                chainPtr->setBypassed (slot, ! chainPtr->isBypassed (slot));
            else if (result == 3)
                chainPtr->removePlugin (slot);
            else if (result == 4)
                safe->showScanner();
            else if (auto index = juce::KnownPluginList::getIndexChosenByMenu (types, result); index >= 0)
            {
                const auto name = types.getReference (index).name;
                chainPtr->loadPlugin (slot, types.getReference (index), [safe, name] (const juce::String& error) {
                    if (error.isNotEmpty() && safe != nullptr)
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                                "Couldn't load " + name, error);
                });
            }
        });
}

void MainComponent::openEditor (PluginChain& chain, int slot, const juce::String& owner)
{
    auto* plugin = chain.getPlugin (slot);
    if (plugin == nullptr)
        return;

    const auto key = std::make_pair (&chain, slot);
    if (auto it = editorWindows.find (key); it != editorWindows.end())
    {
        it->second->toFront (true);
        return;
    }

    juce::AudioProcessorEditor* editor = plugin->hasEditor() ? plugin->createEditorIfNeeded() : nullptr;
    if (editor == nullptr)
        editor = new juce::GenericAudioProcessorEditor (*plugin);
    const bool canScale = plugin->getPluginDescription().pluginFormatName == "VST3";
    auto* content = new PluginWindowContent (editor, chain, slot, canScale);

    const bool hasPreamp = chain.getNumSlots() == Mixer::channelSlots;
    const juce::String where = hasPreamp && slot == 0 ? juce::String ("Preamp")
                                                      : "Insert " + juce::String (hasPreamp ? slot : slot + 1);
    juce::Component::SafePointer<MainComponent> safe (this);
    auto* chainPtr = &chain;
    editorWindows[key] = std::make_unique<ToolWindow> (owner + juce::String::fromUTF8 (" \xc2\xb7 ") + where + ": " + plugin->getName(), content,
                                                       content->isResizable(),
                                                       [safe, chainPtr, slot] { if (safe != nullptr) safe->closeEditor (chainPtr, slot); });
}

void MainComponent::closeEditor (PluginChain* chain, int slot)
{
    editorWindows.erase (std::make_pair (chain, slot));
}

void MainComponent::closeEditorsFor (PluginChain* chain)
{
    for (auto it = editorWindows.begin(); it != editorWindows.end();)
        it = it->first.first == chain ? editorWindows.erase (it) : std::next (it);
}

void MainComponent::closeAllEditors()
{
    editorWindows.clear();
}

void MainComponent::refreshAllSlots()
{
    for (auto& s : strips)
        s->refreshSlots();
    for (auto& a : auxStrips)
        a->refreshSlots();
    monitor.refreshSlots();
}

bool MainComponent::chainExists (PluginChain* chain)
{
    for (int i = 0; i < mixer.getNumChannels(); ++i)
        if (mixer.getChannel (i).chain.get() == chain)
            return true;
    for (int k = 0; k < Mixer::numAux; ++k)
        if (mixer.getAux (k).chain.get() == chain)
            return true;
    return chain == &mixer.getMonitorChain() || chain == &mixer.getRecordChain();
}

juce::String MainComponent::subtitleFor (const Mixer::Channel& ch)
{
    if (ch.splitter != nullptr)
    {
        if (! power)
            return "Split into stems (off)";
        switch (ch.splitter->getState())
        {
            case LiveSplitter::State::noModel: return "Stems: waiting for the model";
            case LiveSplitter::State::loading: return "Stems: loading the model...";
            case LiveSplitter::State::buffering: return "Stems: listening...";
            case LiveSplitter::State::live:
                return "Stems: live, " + juce::String (ch.splitter->getDelaySeconds(), 1) + " s behind";
            case LiveSplitter::State::tooSlow: return "Stems: this Mac is too slow for live stems";
            case LiveSplitter::State::error: return "Stems: " + ch.splitter->getError();
        }
    }

    switch (ch.source.kind)
    {
        case sysaudio::SourceKind::app: return "App";
        case sysaudio::SourceKind::otherApps:
            if (ch.splitter == nullptr)
                return "Everything else";
            break;
        case sysaudio::SourceKind::stem:
            return "Stem of " + (ch.parent != nullptr ? ch.parent->name : juce::String ("?"));
        case sysaudio::SourceKind::input:
        {
            const auto d = engine->deviceInfo (ch.source.deviceUid);
            if (d.name.empty())
                return "Input (not connected)";
            return (d.isVirtual ? juce::String::fromUTF8 ("Virtual \xc2\xb7 ") : juce::String()) + utf8 (d.name);
        }
    }
    return {};
}

void MainComponent::updateRouting()
{
    auto list = [] (const juce::StringArray& names, const juce::String& none) {
        if (names.isEmpty())
            return none;
        return names.joinIntoString (", ");
    };

    for (int k = 0; k < Mixer::numAux; ++k)
    {
        juce::StringArray names;
        for (int i = 0; i < mixer.getNumChannels(); ++i)
        {
            const auto& ch = mixer.getChannel (i);
            if (ch.sendDb[k].load() > Mixer::minDb && ! ch.mute.load() && ch.splitter == nullptr)
                names.add (ch.name);
        }
        auxStrips[(size_t) k]->setFedBy (list (names, "Nothing yet. Turn up A" + juce::String (k + 1) + " on a channel to send it here."));
    }

    juce::StringArray recNames;
    for (int i = 0; i < mixer.getNumChannels(); ++i)
        if (mixer.getChannel (i).rec.load() && mixer.getChannel (i).splitter == nullptr)
            recNames.add (mixer.getChannel (i).name);
    if (mixer.printFx.load())
        for (int k = 0; k < Mixer::numAux; ++k)
            if (mixer.getAux (k).rec.load() && mixer.getAux (k).faderDb.load() > Mixer::minDb)
                recNames.add (mixer.getAux (k).name);
    monitor.setRecordFedBy ("On it: " + list (recNames, "nothing (turn on REC on a channel)")
                            + (mixer.printFx.load() ? " (with effects)" : " (dry)"));
}

void MainComponent::showScanner()
{
    if (scannerWindow != nullptr)
    {
        scannerWindow->toFront (true);
        return;
    }

    auto* list = new juce::PluginListComponent (mixer.formatManager, mixer.knownPlugins,
                                                appDataFolder().getChildFile ("scan-crash-marker"),
                                                &settings, true);
    list->setSize (640, 480);

    juce::Component::SafePointer<MainComponent> safe (this);
    scannerWindow = std::make_unique<ToolWindow> ("Plug-ins", list, true,
        [safe] { if (safe != nullptr) safe->scannerWindow.reset(); });
}

void MainComponent::showStems (const juce::Array<juce::File>& filesToSplit)
{
    if (stemsWindow == nullptr)
    {
        juce::Component::SafePointer<MainComponent> safe (this);
        stemsWindow = std::make_unique<ToolWindow> ("Stems", new StemsPanel(), true,
            [safe] { if (safe != nullptr) safe->stemsWindow.reset(); });
        stemsWindow->setResizeLimits (460, 330, 1600, 1200);
    }
    stemsWindow->toFront (true);
    if (auto* panel = dynamic_cast<StemsPanel*> (stemsWindow->getContentComponent()); panel != nullptr && ! filesToSplit.isEmpty())
        panel->addFiles (filesToSplit);
}

//==============================================================================
juce::File MainComponent::sessionsFolder() const
{
    auto dir = appDataFolder().getChildFile ("Sessions");
    dir.createDirectory();
    return dir;
}

void MainComponent::updateSessionButton()
{
    sessionButton.setButtonText ("Session: " + (sessionName.isEmpty() ? juce::String ("Untitled") : sessionName)
                                 + juce::String::fromUTF8 ("  \xe2\x96\xbe"));
}

void MainComponent::showSessionMenu()
{
    auto files = sessionsFolder().findChildFiles (juce::File::findFiles, false, "*.rack");
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) {
        return a.getFileNameWithoutExtension().compareNatural (b.getFileNameWithoutExtension()) < 0;
    });

    juce::PopupMenu menu;
    menu.addItem (1, "Save" + (sessionName.isEmpty() ? juce::String() : " \"" + sessionName + "\""), sessionName.isNotEmpty());
    menu.addItem (2, "Save as...");
    menu.addItem (3, "New session");

    menu.addSectionHeader ("Load");
    for (int i = 0; i < files.size(); ++i)
        menu.addItem (100 + i, files[i].getFileNameWithoutExtension(), true,
                      files[i].getFileNameWithoutExtension() == sessionName);
    if (files.isEmpty())
        menu.addItem (-1, "No saved sessions yet", false);

    if (! files.isEmpty())
    {
        juce::PopupMenu del;
        for (int i = 0; i < files.size(); ++i)
            del.addItem (500 + i, files[i].getFileNameWithoutExtension());
        menu.addSeparator();
        menu.addSubMenu ("Delete", del);
    }

    juce::Component::SafePointer<MainComponent> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (sessionButton), [safe, files] (int result) {
        if (safe == nullptr || result <= 0)
            return;
        if (result == 1)
            safe->saveSessionAs (safe->sessionName);
        else if (result == 2)
            safe->askForText ("Save session", "Session name:", safe->sessionName,
                              [safe] (const juce::String& name) { if (safe != nullptr) safe->saveSessionAs (name); });
        else if (result == 3)
            safe->newSession();
        else if (result >= 500 && result - 500 < files.size())
            files[result - 500].deleteFile();
        else if (result >= 100 && result - 100 < files.size())
            safe->loadSession (files[result - 100]);
    });
}

void MainComponent::saveSessionAs (const juce::String& rawName)
{
    const auto name = juce::File::createLegalFileName (rawName.trim());
    if (name.isEmpty())
        return;
    if (auto xml = mixer.saveState())
        xml->writeTo (sessionsFolder().getChildFile (name + ".rack"));
    sessionName = name;
    updateSessionButton();
    markDirty();
}

void MainComponent::loadSession (const juce::File& file)
{
    auto xml = juce::parseXML (file);
    if (xml == nullptr || ! xml->hasTagName ("MIXER"))
    {
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't open session",
                                                file.getFileName() + " isn't a session file.");
        return;
    }
    closeAllEditors();
    mixer.restoreState (*xml);
    sessionName = file.getFileNameWithoutExtension();
    updateSessionButton();
    monitor.refreshControls();
    tapePanel.refreshControls();
    for (auto& a : auxStrips)
        a->refreshControls();
    markDirty();
}

void MainComponent::newSession()
{
    closeAllEditors();
    juce::XmlElement empty ("MIXER");
    empty.setAttribute ("output", juce::String (mixer.outputUid));
    empty.setAttribute ("record", juce::String (mixer.recordUid));
    empty.setAttribute ("input", juce::String (mixer.inputUid));
    mixer.restoreState (empty);
    createDefaultSession();
    sessionName.clear();
    updateSessionButton();
    monitor.refreshControls();
    tapePanel.refreshControls();
    for (auto& a : auxStrips)
        a->refreshControls();
}

void MainComponent::createDefaultSession()
{
    sysaudio::SourceSpec s;
    s.kind = sysaudio::SourceKind::otherApps;
    mixer.addChannel (s, "Other apps");
}

// Version 1 had one rack of 3 slots on either the whole system or selected apps.
void MainComponent::migrateOldSettings()
{
    const bool selected = settings.getIntValue ("source", 0) == 1;
    std::vector<std::string> apps;
    for (auto& id : juce::StringArray::fromLines (settings.getValue ("apps")))
        if (id.isNotEmpty())
            apps.push_back (id.toStdString());

    if (selected && ! apps.empty())
    {
        for (auto& id : apps)
        {
            sysaudio::SourceSpec s;
            s.kind = sysaudio::SourceKind::app;
            s.appId = id;
            mixer.addChannel (s, utf8 (engine->appName (id)));
        }
    }
    else
    {
        createDefaultSession();
    }

    mixer.outputUid = settings.getValue ("output").toStdString();

    if (auto old = settings.getXmlValue ("rack"); old != nullptr && mixer.getNumChannels() > 0)
    {
        mixer.monitorDb = (float) juce::jmax ((double) Mixer::minDb, old->getDoubleAttribute ("gainDb", 0.0));

        // Old slots 0-2 become inserts 1-3 on the first channel
        juce::XmlElement chain ("CHAIN");
        for (auto* e : old->getChildWithTagNameIterator ("SLOT"))
        {
            auto* copy = new juce::XmlElement (*e);
            copy->setAttribute ("index", e->getIntAttribute ("index", 0) + 1);
            chain.addChildElement (copy);
        }
        mixer.getChannel (0).chain->restoreState (chain);
    }
}

void MainComponent::askForText (const juce::String& title, const juce::String& message, const juce::String& initial,
                                std::function<void (const juce::String&)> onOk)
{
    textDialog = std::make_unique<juce::AlertWindow> (title, message, juce::MessageBoxIconType::NoIcon, this);
    textDialog->addTextEditor ("text", initial);
    textDialog->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    textDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<MainComponent> safe (this);
    textDialog->enterModalState (true, juce::ModalCallbackFunction::create ([safe, onOk] (int result) {
        if (safe == nullptr || safe->textDialog == nullptr)
            return;
        const auto text = safe->textDialog->getTextEditorContents ("text");
        juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->textDialog.reset(); });
        if (result == 1 && onOk)
            onOk (text);
    }), false);
}

//==============================================================================
void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    markDirty(); // plug-in list changed
}

void MainComponent::timerCallback()
{
    // Keep menu ticks and labels current (power, monitor switches, open windows, session name)
    if (ticks % 8 == 0)
        if (auto key = menuStateKey(); key != lastMenuState)
        {
            lastMenuState = key;
            commands.commandStatusChanged();
        }
    for (auto& s : strips)
        s->tickMeters();
    for (auto& a : auxStrips)
        a->tickMeters();
    monitor.tickMeters();
    tapePanel.tick();
    updateTv();

    // Apps start and stop all the time; keep states and device lists fresh.
    if (++ticks % 30 == 0)
        refreshEngineInfo();

    // Plug-in knob changes don't notify us, so also save every 15 s.
    if (++ticksSinceSave >= 30 * 15 || (dirty && ticksSinceSave >= 30))
        saveSettings();
}

void MainComponent::saveSettings()
{
    dirty = false;
    ticksSinceSave = 0;
    settings.setValue ("power", power);
    settings.setValue ("session", sessionName);
    if (auto xml = mixer.saveState())
        settings.setValue ("mixer", xml.get());
    if (auto xml = mixer.knownPlugins.createXml())
        settings.setValue ("knownPlugins", xml.get());
    settings.saveIfNeeded();
}
