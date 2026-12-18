#include "StemsPanel.h"
#include "Strips.h"

namespace colours = ui::colours;

namespace
{
const char* modelUrl = "https://github.com/JSZMoney/Undertow.Public/releases/download/rack-models/htdemucs.onnx";
const char* modelHashUrl = "https://github.com/JSZMoney/Undertow.Public/releases/download/rack-models/htdemucs.onnx.sha256";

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

// Resample a whole channel with JUCE's windowed-sinc interpolator, compensating its latency.
std::vector<float> resample (const float* in, int64_t n, double fromRate, double toRate)
{
    if (fromRate == toRate || n == 0)
        return std::vector<float> (in, in + n);

    const double ratio = fromRate / toRate; // input samples per output sample
    const auto latencyIn = (double) juce::WindowedSincInterpolator::getBaseLatency();
    const int64_t outLength = (int64_t) std::llround ((double) n / ratio);
    const int64_t skip = (int64_t) std::llround (latencyIn / ratio);
    const int64_t pad = (int64_t) std::ceil (latencyIn) + 512;

    std::vector<float> padded ((size_t) (n + pad), 0.0f);
    std::copy (in, in + n, padded.begin());
    std::vector<float> out ((size_t) (outLength + skip), 0.0f);

    juce::WindowedSincInterpolator interp;
    interp.process (ratio, padded.data(), out.data(), (int) out.size());
    out.erase (out.begin(), out.begin() + skip);
    out.resize ((size_t) outLength);
    return out;
}
} // namespace

juce::File StemsPanel::modelFile() { return appDataFolder().getChildFile ("Models").getChildFile ("htdemucs.onnx"); }

juce::File StemsPanel::outputRoot()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Undertow Rack Stems");
}

//==============================================================================
// Downloads the model (~170 MB) and checks it against the published SHA-256.
class StemsPanel::DownloadJob final : public juce::Thread
{
public:
    DownloadJob() : Thread ("Stem model download") { startThread(); }
    ~DownloadJob() override { stopThread (10000); }

    std::atomic<double> progress { 0.0 };
    std::atomic<bool> finished { false }, ok { false };
    juce::String error; // read after finished

    void run() override
    {
        auto target = modelFile();
        target.getParentDirectory().createDirectory();
        auto part = target.withFileExtension (".part");
        part.deleteFile();

        const auto expected = juce::URL (modelHashUrl)
                                  .readEntireTextStream()
                                  .upToFirstOccurrenceOf (" ", false, false)
                                  .trim()
                                  .toLowerCase();

        {
            auto in = juce::URL (modelUrl).createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                                  .withConnectionTimeoutMs (20000)
                                                                  .withNumRedirectsToFollow (8));
            juce::FileOutputStream out (part);
            if (in == nullptr || ! out.openedOk())
                return fail ("Couldn't download the model. Check your internet connection and try again.");

            const auto total = in->getTotalLength();
            juce::HeapBlock<char> buffer (1 << 20);
            int64_t got = 0;
            while (! threadShouldExit())
            {
                const int n = in->read (buffer, 1 << 20);
                if (n <= 0)
                    break;
                if (! out.write (buffer, (size_t) n))
                    return fail ("Couldn't save the model (is the disk full?).");
                got += n;
                if (total > 0)
                    progress = (double) got / (double) total;
            }
            if (threadShouldExit())
            {
                part.deleteFile();
                return fail ("Download cancelled.");
            }
            if (total > 0 && got != total)
                return fail ("The download was cut short. Try again.");
        }

        if (expected.length() == 64 && juce::SHA256 (part).toHexString().toLowerCase() != expected)
        {
            part.deleteFile();
            return fail ("The downloaded model didn't check out (corrupted?). Try again.");
        }

        target.deleteFile();
        if (! part.moveFileTo (target))
            return fail ("Couldn't save the model.");

        ok = true;
        finished = true;
    }

private:
    void fail (const juce::String& message)
    {
        error = message;
        finished = true;
    }
};

//==============================================================================
// Splits one file on a background thread.
class StemsPanel::SplitJob final : public juce::Thread
{
public:
    SplitJob (juce::File in, std::shared_ptr<stems::Model>& sharedModel)
        : Thread ("Stem split"), input (std::move (in)), modelRef (sharedModel)
    {
        startThread();
    }
    ~SplitJob() override { stopThread (60000); }

    const juce::File input;
    std::atomic<double> progress { 0.0 };
    std::atomic<bool> finished { false }, ok { false };
    juce::String error; // read after finished
    juce::File outputFolder;

    juce::String stage() const
    {
        const juce::ScopedLock sl (lock);
        return stageText;
    }

    void run() override
    {
        try
        {
            setStage ("Reading " + input.getFileName() + "...");
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (input));
            if (reader == nullptr)
                return fail ("Can't read " + input.getFileName() + " (unsupported format?).");

            const double rate = reader->sampleRate;
            const auto length = reader->lengthInSamples;
            if (length <= 0 || rate <= 0)
                return fail (input.getFileName() + " is empty.");
            if ((double) length / rate > 20.0 * 60.0)
                return fail (input.getFileName() + " is longer than 20 minutes.");

            juce::AudioBuffer<float> audio (2, (int) length);
            reader->read (&audio, 0, (int) length, 0, true, true);
            if (reader->numChannels == 1)
                audio.copyFrom (1, 0, audio, 0, 0, (int) length);
            reader.reset();

            // To 44.1 kHz for the model
            auto left = resample (audio.getReadPointer (0), length, rate, stems::sampleRate);
            auto right = resample (audio.getReadPointer (1), length, rate, stems::sampleRate);
            audio.setSize (1, 1);
            if (threadShouldExit())
                return fail ("Cancelled.");

            if (modelRef == nullptr)
            {
                setStage ("Loading the model...");
                modelRef = std::make_shared<stems::Model> (modelFile().getFullPathName().toStdString(),
                                                           juce::jmax (1, juce::SystemStats::getNumPhysicalCpus()));
            }

            setStage ("Separating " + input.getFileNameWithoutExtension() + "...");
            std::vector<std::vector<float>> out;
            const bool completed = stems::separate (*modelRef, left.data(), right.data(), (int64_t) left.size(), out,
                                                    [this] (float p) {
                                                        progress = 0.05 + 0.9 * p;
                                                        return ! threadShouldExit();
                                                    });
            if (! completed)
                return fail ("Cancelled.");

            setStage ("Saving...");
            const auto base = input.getFileNameWithoutExtension();
            outputFolder = outputRoot().getChildFile (juce::File::createLegalFileName (base));
            outputFolder.createDirectory();

            // Model order: drums, bass, other, vocals
            struct Stem { const char* name; std::vector<int> sources; };
            const Stem stemFiles[] { { "Vocals", { 3 } }, { "Drums", { 0 } }, { "Bass", { 1 } },
                                     { "Instruments", { 2 } }, { "Instrumental (no vocals)", { 0, 1, 2 } } };

            for (auto& stem : stemFiles)
            {
                std::vector<float> ch[2];
                for (int c = 0; c < 2; ++c)
                {
                    std::vector<float> sum (out[0].size(), 0.0f);
                    for (int s : stem.sources)
                        for (size_t i = 0; i < sum.size(); ++i)
                            sum[i] += out[(size_t) (s * 2 + c)][i];
                    ch[c] = resample (sum.data(), (int64_t) sum.size(), stems::sampleRate, rate);
                }

                auto file = outputFolder.getChildFile (base + " - " + stem.name + ".wav");
                file.deleteFile();
                juce::WavAudioFormat wav;
                auto* stream = new juce::FileOutputStream (file);
                std::unique_ptr<juce::AudioFormatWriter> writer (stream->openedOk()
                    ? wav.createWriterFor (stream, rate, 2, 24, {}, 0) : nullptr);
                if (writer == nullptr)
                {
                    delete stream;
                    return fail ("Couldn't write " + file.getFullPathName());
                }
                const float* chans[] { ch[0].data(), ch[1].data() };
                writer->writeFromFloatArrays (chans, 2, (int) ch[0].size());
            }

            progress = 1.0;
            ok = true;
            finished = true;
        }
        catch (const std::exception& e)
        {
            fail (juce::String ("Stem separation failed: ") + e.what());
        }
    }

private:
    void setStage (const juce::String& s)
    {
        const juce::ScopedLock sl (lock);
        stageText = s;
    }

    void fail (const juce::String& message)
    {
        error = message;
        finished = true;
    }

    std::shared_ptr<stems::Model>& modelRef;
    juce::CriticalSection lock;
    juce::String stageText;
};

//==============================================================================
StemsPanel::StemsPanel()
{
    title.setFont (juce::Font (juce::FontOptions (15.0f, juce::Font::bold)));
    title.setJustificationType (juce::Justification::centred);
    title.setColour (juce::Label::backgroundColourId, colours::accent.withAlpha (0.25f));
    addAndMakeVisible (title);

    hint.setText ("Drop songs here (or choose them) to split each one into Vocals, Drums, Bass and Instruments, "
                  "plus an Instrumental without vocals. The stems are saved as WAV files in "
                  "Music > Undertow Rack Stems.",
                  juce::dontSendNotification);
    hint.setJustificationType (juce::Justification::centred);
    hint.setColour (juce::Label::textColourId, colours::dim);
    hint.setFont (juce::Font (juce::FontOptions (13.0f)));
    addAndMakeVisible (hint);

    for (auto* l : { &status, &modelStatus })
    {
        l->setJustificationType (juce::Justification::centred);
        l->setFont (juce::Font (juce::FontOptions (12.5f)));
        addAndMakeVisible (*l);
    }

    chooseButton.onClick = [this] { chooseFiles(); };
    cancelButton.onClick = [this] {
        queue.clear();
        if (job != nullptr)
            job->signalThreadShouldExit();
        if (download != nullptr)
            download->signalThreadShouldExit();
    };
    showButton.onClick = [this] {
        auto f = lastOutput.exists() ? lastOutput : outputRoot();
        f.createDirectory();
        f.revealToUser();
    };
    downloadButton.onClick = [this] { startDownload(); };
    for (auto* b : { &chooseButton, &cancelButton, &showButton, &downloadButton })
        addAndMakeVisible (*b);

    progressBar.setColour (juce::ProgressBar::foregroundColourId, colours::accent);
    progressBar.setColour (juce::ProgressBar::backgroundColourId, colours::slot);
    addAndMakeVisible (progressBar);

    setSize (560, 360);
    updateUi();
    startTimerHz (10);
}

StemsPanel::~StemsPanel()
{
    stopTimer();
    queue.clear();
    if (job != nullptr)
        job->signalThreadShouldExit();
    if (download != nullptr)
        download->signalThreadShouldExit();
    job.reset();
    download.reset();
}

void StemsPanel::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    auto drop = hint.getBounds().expanded (10, 8).toFloat();
    g.setColour (dragOver ? colours::accent.withAlpha (0.25f) : colours::strip);
    g.fillRoundedRectangle (drop, 8.0f);
    g.setColour (dragOver ? colours::accent : colours::stripEdge);
    const float dashes[] { 6.0f, 4.0f };
    juce::Path p;
    p.addRoundedRectangle (drop, 8.0f);
    juce::PathStrokeType (1.5f).createDashedStroke (p, p, dashes, 2);
    g.fillPath (p);
}

void StemsPanel::resized()
{
    auto r = getLocalBounds().reduced (16);
    title.setBounds (r.removeFromTop (28));
    r.removeFromTop (18);
    hint.setBounds (r.removeFromTop (110).reduced (12, 6));
    r.removeFromTop (18);
    modelStatus.setBounds (r.removeFromTop (20));
    r.removeFromTop (6);
    status.setBounds (r.removeFromTop (20));
    r.removeFromTop (6);
    progressBar.setBounds (r.removeFromTop (20));
    r.removeFromTop (14);
    auto row = r.removeFromTop (30);
    const int w = (row.getWidth() - 16) / 3;
    chooseButton.setBounds (row.removeFromLeft (w));
    row.removeFromLeft (8);
    cancelButton.setBounds (row.removeFromLeft (w));
    row.removeFromLeft (8);
    showButton.setBounds (row);
    downloadButton.setBounds (chooseButton.getBounds());
}

bool StemsPanel::isInterestedInFileDrag (const juce::StringArray&) { return true; }

void StemsPanel::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    juce::Array<juce::File> list;
    for (auto& f : files)
        list.add (juce::File (f));
    addFiles (list);
    repaint();
}

void StemsPanel::chooseFiles()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose songs to split",
                                                   juce::File::getSpecialLocation (juce::File::userMusicDirectory),
                                                   "*.wav;*.aif;*.aiff;*.mp3;*.m4a;*.aac;*.flac;*.ogg;*.caf");
    juce::Component::SafePointer<StemsPanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [safe] (const juce::FileChooser& fc) {
                              if (safe != nullptr)
                                  safe->addFiles (fc.getResults());
                          });
}

void StemsPanel::addFiles (const juce::Array<juce::File>& files)
{
    for (auto& f : files)
        if (f.existsAsFile())
            queue.add (f);
    startNext();
    updateUi();
}

void StemsPanel::startDownload()
{
    if (download == nullptr)
        download = std::make_unique<DownloadJob>();
    updateUi();
}

void StemsPanel::startNext()
{
    if (job != nullptr || queue.isEmpty())
        return;
    if (! modelFile().existsAsFile())
    {
        startDownload(); // the queue continues when it's done
        return;
    }
    progress = 0.0;
    job = std::make_unique<SplitJob> (queue.removeAndReturn (0), model);
}

void StemsPanel::timerCallback()
{
    if (download != nullptr && download->finished)
    {
        const bool ok = download->ok;
        lastMessage = ok ? juce::String() : download->error;
        download.reset();
        if (ok)
            startNext();
        else
            queue.clear();
    }

    if (job != nullptr && job->finished)
    {
        if (job->ok)
        {
            lastOutput = job->outputFolder;
            lastMessage = "Done: " + job->input.getFileNameWithoutExtension();
        }
        else
        {
            lastMessage = job->error;
        }
        job.reset();
        startNext();
    }

    updateUi();
}

void StemsPanel::updateUi()
{
    const bool haveModel = modelFile().existsAsFile();
    const bool downloading = download != nullptr;
    const bool busy = job != nullptr || downloading;

    if (downloading)
    {
        progress = download->progress;
        modelStatus.setText ("Downloading the separation model (one time, ~170 MB)... "
                                 + juce::String (juce::roundToInt (progress * 100.0)) + "%",
                             juce::dontSendNotification);
    }
    else
    {
        modelStatus.setText (haveModel ? "Separation model ready (HTDemucs v4, runs on this Mac)"
                                       : "The separation model (~170 MB) downloads the first time you split a song.",
                             juce::dontSendNotification);
    }
    modelStatus.setColour (juce::Label::textColourId, haveModel ? colours::dim : colours::solo);

    if (job != nullptr)
    {
        progress = job->progress;
        status.setText (job->stage() + (queue.isEmpty() ? juce::String() : "  (" + juce::String (queue.size()) + " more queued)"),
                        juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, colours::text);
    }
    else
    {
        status.setText (lastMessage, juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, lastMessage.startsWith ("Done") ? colours::accent : colours::mute);
        if (! downloading)
            progress = lastMessage.startsWith ("Done") ? 1.0 : 0.0;
    }

    cancelButton.setEnabled (busy);
    chooseButton.setVisible (true);
    downloadButton.setVisible (false);
    showButton.setEnabled (true);
}
