#pragma once

// "Split a file into stems": pick or drop audio files; each one is separated into
// Vocals / Drums / Bass / Instruments (+ an Instrumental mix without vocals) as WAV files in
// ~/Music/Undertow Rack Stems/<song>/. The model (~170 MB) is downloaded the first time.

#include <JuceHeader.h>
#include "stems/StemSeparator.h"

class StemsPanel final : public juce::Component,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer
{
public:
    StemsPanel();
    ~StemsPanel() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray&, int, int) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }

    void addFiles (const juce::Array<juce::File>&);
    void downloadModel() { if (! modelFile().existsAsFile()) startDownload(); }
    static juce::File modelFile();
    static juce::File outputRoot();

private:
    class DownloadJob;
    class SplitJob;

    void timerCallback() override;
    void chooseFiles();
    void startNext();
    void startDownload();
    void updateUi();

    juce::Label title { {}, "STEMS" }, hint, status, modelStatus;
    juce::TextButton chooseButton { "Choose audio files..." }, cancelButton { "Cancel" },
        showButton { "Show stems in Finder" }, downloadButton { "Download model" };
    double progress = 0.0;
    juce::ProgressBar progressBar { progress };
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Array<juce::File> queue;
    juce::File lastOutput;
    std::unique_ptr<DownloadJob> download;
    std::unique_ptr<SplitJob> job;
    std::shared_ptr<stems::Model> model; // kept loaded between files
    bool dragOver = false;
    juce::String lastMessage;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StemsPanel)
};
