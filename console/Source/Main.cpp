#include <JuceHeader.h>
#include "MainComponent.h"
#include "PluginScanner.h"

// Holds the main mixer and zooms it (75-150%) with a transform, so the whole UI scales.
// The window follows: zoomed size = mixer size x zoom.
class ZoomWrapper final : public juce::Component, private juce::ComponentListener
{
    juce::PropertiesFile& settings; // before main, which uses it

public:
    explicit ZoomWrapper (juce::PropertiesFile& s) : settings (s), main (s)
    {
        zoom = clampZoom ((float) settings.getDoubleValue ("zoom", 1.0));
        main.getZoom = [this] { return zoom; };
        main.onZoom = [this] (float z) { setZoom (z); };
        addAndMakeVisible (main);
        main.addComponentListener (this);
        main.setTransform (juce::AffineTransform::scale (zoom));
        setSize (juce::roundToInt ((float) main.getWidth() * zoom), juce::roundToInt ((float) main.getHeight() * zoom));
        setWantsKeyboardFocus (true);
    }

    ~ZoomWrapper() override { main.removeComponentListener (this); }

    MainComponent main;

    void setZoom (float z)
    {
        z = clampZoom (z);
        if (z == zoom)
            return;
        zoom = z;
        settings.setValue ("zoom", (double) zoom);
        main.setTransform (juce::AffineTransform::scale (zoom));
        updating = true;
        setSize (juce::roundToInt ((float) main.getWidth() * zoom), juce::roundToInt ((float) main.getHeight() * zoom));
        updating = false;
        main.zoomChanged();
    }

    void resized() override
    {
        if (updating)
            return;
        updating = true;
        main.setBounds (0, 0, juce::roundToInt ((float) getWidth() / zoom), juce::roundToInt ((float) getHeight() / zoom));
        updating = false;
    }

private:
    static float clampZoom (float z) { return juce::jlimit (0.75f, 1.5f, std::round (z * 20.0f) / 20.0f); }

    void componentMovedOrResized (juce::Component&, bool, bool wasResized) override
    {
        if (! wasResized || updating)
            return;
        updating = true;
        setSize (juce::roundToInt ((float) main.getWidth() * zoom), juce::roundToInt ((float) main.getHeight() * zoom));
        updating = false;
    }

    float zoom = 1.0f;
    bool updating = false;
};

class UndertowRackApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return ProjectInfo::projectName; }
    const juce::String getApplicationVersion() override { return ProjectInfo::versionString; }
    // true so the hidden scan worker (a second copy of this app) can start.
    // Opening the app again from Finder still just brings the open one forward.
    bool moreThanOneInstanceAllowed() override { return true; }

    void initialise (const juce::String& commandLine) override
    {
        // Launched as the plug-in scan worker? Then no window, no Dock icon.
        auto worker = std::make_unique<scanner::Worker>();
        if (worker->initialiseFromCommandLine (commandLine, scanner::workerProcessUID))
        {
           #if JUCE_MAC
            juce::Process::setDockIconVisible (false);
           #endif
            scanWorker = std::move (worker);
            return;
        }
        worker.reset();

        // ~/Library/Application Support/Undertow Rack/Undertow Rack.settings
        juce::PropertiesFile::Options options;
        options.applicationName = "Undertow Rack";
        options.folderName = "Undertow Rack";
        options.filenameSuffix = ".settings";
        options.osxLibrarySubFolder = "Application Support";
        settings = std::make_unique<juce::PropertiesFile> (options);

        mainWindow = std::make_unique<MainWindow> (getApplicationName(), *settings);

        // "Undertow Rack --split song1.mp3 song2.wav": open the Stems window with those files
        const auto args = juce::StringArray::fromTokens (commandLine, true);
        if (const int i = args.indexOf ("--split"); i >= 0)
        {
            juce::Array<juce::File> files;
            for (int k = i + 1; k < args.size(); ++k)
                files.add (juce::File (args[k].unquoted()));
            if (auto* zw = dynamic_cast<ZoomWrapper*> (mainWindow->getContentComponent()))
                zw->main.showStems (files);
        }
    }

    void shutdown() override
    {
        mainWindow.reset(); // stops processing, saves settings
        settings.reset();
        scanWorker.reset();
    }

    void systemRequestedQuit() override { quit(); }
    void anotherInstanceStarted (const juce::String&) override
    {
        if (mainWindow != nullptr)
            mainWindow->toFront (true);
    }

private:
    class MainWindow final : public juce::DocumentWindow
    {
    public:
        MainWindow (const juce::String& name, juce::PropertiesFile& settings)
            : DocumentWindow (name, juce::Colour (0xff121518),
                              DocumentWindow::closeButton | DocumentWindow::minimiseButton)
        {
            setUsingNativeTitleBar (true);
            auto* zw = new ZoomWrapper (settings);
            setContentOwned (zw, true);

            // Menu bar and its keyboard shortcuts
            auto& main = zw->main;
           #if JUCE_MAC
            const auto extras = main.appleMenuExtras();
            juce::MenuBarModel::setMacMainMenu (&main, &extras);
           #else
            setMenuBar (&main);
           #endif
            addKeyListener (main.commands.getKeyMappings());
            setResizable (true, false);
            setResizeLimits (640, 480, 8000, 3000);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }

        ~MainWindow() override
        {
           #if JUCE_MAC
            juce::MenuBarModel::setMacMainMenu (nullptr);
           #else
            setMenuBar (nullptr);
           #endif
        }

        // Closing the window quits, which turns processing off and restores normal audio.
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
    };

    std::unique_ptr<scanner::Worker> scanWorker;
    std::unique_ptr<juce::PropertiesFile> settings;
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (UndertowRackApplication)
