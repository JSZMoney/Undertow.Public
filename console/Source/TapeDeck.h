#pragma once

#include <JuceHeader.h>

class TapeDeck final
{
public:
    static constexpr float minDb = -60.0f;
    static constexpr float maxDb = 12.0f;

    TapeDeck();
    ~TapeDeck();

    static juce::File outputRoot();

    void prepare (double sampleRate, int maxBlockSize);

    bool startRecording (juce::String& error);
    void stopRecording();
    bool checkDiskSpace();
    bool isRecording() const { return recording.load(); }

    bool load (const juce::File&, juce::String& error);
    void eject();
    void play();
    void pause() { playing = false; }
    void stop();
    void seek (double seconds);
    bool isPlaying() const { return playing.load(); }
    bool hasTape() const { return player != nullptr; }

    juce::File getFile() const { return file; }
    double getPosition() const;
    double getLength() const;
    double getSilentTime() const { return isRecording() ? (double) (recorded.load() - lastSound.load()) / recordRate : 0.0; }
    bool lostAudio() const { return overruns.load() > 0; }
    juce::String wildcard() const { return formats.getWildcardForAllFormats(); }

    std::atomic<float> levelDb { 0.0f };
    std::atomic<bool> toMonitor { true }, toRecord { false };

    void playInto (float* mainL, float* mainR, float* recL, float* recR, int n) noexcept;
    void capture (const float* l, const float* r, int n) noexcept;

private:
    struct Player
    {
        double fileRate = 0.0;
        juce::int64 length = 0;
        std::unique_ptr<juce::AudioFormatReaderSource> reader;
        std::unique_ptr<juce::BufferingAudioSource> buffer;
        std::unique_ptr<juce::ResamplingAudioSource> resampler;
    };

    void preparePlayer (Player&);
    void finishFile();

    juce::AudioFormatManager formats;
    juce::TimeSliceThread disk { "Cassette disk" };
    juce::SpinLock lock;

    std::unique_ptr<Player> player;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    juce::File file;
    double sampleRate = 48000.0, recordRate = 48000.0;
    int blockSize = 512;

    std::atomic<bool> recording { false }, playing { false };
    std::atomic<juce::int64> recorded { 0 }, lastSound { 0 };
    std::atomic<int> overruns { 0 };

    float gainMon = 0.0f, gainRec = 0.0f;
    juce::AudioBuffer<float> scratch;

    JUCE_DECLARE_NON_COPYABLE (TapeDeck)
};
