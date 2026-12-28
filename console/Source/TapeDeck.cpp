#include "TapeDeck.h"
#include "SystemAudio.h"

namespace
{
constexpr juce::int64 minFreeBytes = 200 * 1024 * 1024;

bool diskNearlyFull (const juce::File& folder)
{
    const auto free = folder.getBytesFreeOnVolume();
    return free > 0 && free < minFreeBytes;
}
}

TapeDeck::TapeDeck()
{
    formats.registerBasicFormats();
    scratch.setSize (2, sysaudio::maxBlock);
    disk.startThread();
}

TapeDeck::~TapeDeck()
{
    finishFile();
    player.reset();
    disk.stopThread (4000);
}

juce::File TapeDeck::outputRoot()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Undertow Rack Recordings");
}

void TapeDeck::prepare (double newRate, int newBlock)
{
    const bool rateChanged = newRate != sampleRate;
    const bool resume = rateChanged && isRecording();
    if (resume)
        finishFile();

    sampleRate = newRate;
    blockSize = newBlock;
    gainMon = gainRec = 0.0f;
    if (player != nullptr)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        preparePlayer (*player);
    }

    if (resume)
    {
        juce::String ignored;
        startRecording (ignored);
    }
}

void TapeDeck::preparePlayer (Player& p)
{
    p.resampler->setResamplingRatio (p.fileRate / sampleRate);
    p.resampler->prepareToPlay (blockSize, sampleRate);
}

bool TapeDeck::startRecording (juce::String& error)
{
    if (isRecording())
        return true;

    const auto folder = outputRoot();
    if (const auto made = folder.createDirectory(); made.failed())
    {
        error = made.getErrorMessage();
        return false;
    }
    if (diskNearlyFull (folder))
    {
        error = "The disk is almost full.";
        return false;
    }

    const auto name = "Rack " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S");
    const auto target = folder.getNonexistentChildFile (name, ".wav", false);
    auto stream = target.createOutputStream();
    if (stream == nullptr)
    {
        error = "Couldn't write to " + folder.getFullPathName();
        return false;
    }

    juce::WavAudioFormat wav;
    auto* raw = wav.createWriterFor (stream.get(), sampleRate, 2, 24, {}, 0);
    if (raw == nullptr)
    {
        stream.reset();
        target.deleteFile();
        error = "Couldn't create a WAV file at " + juce::String (sampleRate) + " Hz.";
        return false;
    }
    stream.release();

    eject();
    auto fresh = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (raw, disk, juce::roundToInt (sampleRate * 6.0));
    fresh->setFlushInterval (juce::roundToInt (sampleRate * 2.0));
    recorded = 0;
    lastSound = 0;
    overruns = 0;
    recordRate = sampleRate;
    file = target;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        writer = std::move (fresh);
        recording = true;
    }
    return true;
}

void TapeDeck::finishFile()
{
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        recording = false;
        old = std::move (writer);
    }
    old.reset();
}

void TapeDeck::stopRecording()
{
    if (! isRecording())
        return;
    finishFile();
    const auto done = file;
    if (recorded.load() == 0)
    {
        done.deleteFile();
        file = juce::File();
        return;
    }
    juce::String ignored;
    load (done, ignored);
}

bool TapeDeck::checkDiskSpace()
{
    if (! isRecording() || ! diskNearlyFull (outputRoot()))
        return true;
    stopRecording();
    return false;
}

bool TapeDeck::load (const juce::File& f, juce::String& error)
{
    if (isRecording())
    {
        error = "Stop recording first.";
        return false;
    }
    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (f));
    if (reader == nullptr || reader->sampleRate <= 0.0 || reader->lengthInSamples <= 0)
    {
        error = "\"" + f.getFileName() + "\" isn't an audio file Rack can play.";
        return false;
    }

    auto fresh = std::make_unique<Player>();
    fresh->fileRate = reader->sampleRate;
    fresh->length = reader->lengthInSamples;
    fresh->reader = std::make_unique<juce::AudioFormatReaderSource> (reader.release(), true);
    fresh->buffer = std::make_unique<juce::BufferingAudioSource> (fresh->reader.get(), disk, false,
                                                                  juce::roundToInt (fresh->fileRate * 2.0), 2);
    fresh->resampler = std::make_unique<juce::ResamplingAudioSource> (fresh->buffer.get(), false, 2);
    preparePlayer (*fresh);

    {
        const juce::SpinLock::ScopedLockType sl (lock);
        playing = false;
        std::swap (player, fresh);
        gainMon = gainRec = 0.0f;
    }
    file = f;
    return true;
}

void TapeDeck::eject()
{
    if (isRecording())
        return;
    std::unique_ptr<Player> old;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        playing = false;
        std::swap (player, old);
    }
    file = juce::File();
}

void TapeDeck::play()
{
    if (player == nullptr || isRecording())
        return;
    if (player->buffer->getNextReadPosition() >= player->length)
        seek (0.0);
    playing = true;
}

void TapeDeck::stop()
{
    playing = false;
    seek (0.0);
}

void TapeDeck::seek (double seconds)
{
    if (player != nullptr)
        player->buffer->setNextReadPosition (juce::jlimit ((juce::int64) 0, player->length,
                                                           (juce::int64) (seconds * player->fileRate)));
}

double TapeDeck::getPosition() const
{
    if (isRecording())
        return (double) recorded.load() / recordRate;
    if (player == nullptr)
        return 0.0;
    return (double) juce::jmin (player->length, player->buffer->getNextReadPosition()) / player->fileRate;
}

double TapeDeck::getLength() const
{
    if (isRecording())
        return getPosition();
    return player != nullptr ? (double) player->length / player->fileRate : 0.0;
}

void TapeDeck::playInto (float* mainL, float* mainR, float* recL, float* recR, int n) noexcept
{
    const juce::SpinLock::ScopedTryLockType tl (lock);
    if (! tl.isLocked() || player == nullptr)
        return;

    const bool run = playing.load (std::memory_order_relaxed);
    if (! run && gainMon == 0.0f && gainRec == 0.0f)
        return;

    const float db = levelDb.load (std::memory_order_relaxed);
    const float level = run && db > minDb ? std::pow (10.0f, db * 0.05f) : 0.0f;
    const float monTarget = toMonitor.load (std::memory_order_relaxed) ? level : 0.0f;
    const float recTarget = toRecord.load (std::memory_order_relaxed) ? level : 0.0f;

    player->resampler->getNextAudioBlock ({ &scratch, 0, n });
    const float* l = scratch.getReadPointer (0);
    const float* r = scratch.getReadPointer (1);
    const float monStep = (monTarget - gainMon) / (float) n;
    const float recStep = (recTarget - gainRec) / (float) n;
    for (int i = 0; i < n; ++i)
    {
        const float m = gainMon + monStep * (float) i;
        const float c = gainRec + recStep * (float) i;
        mainL[i] += l[i] * m;
        mainR[i] += r[i] * m;
        recL[i] += l[i] * c;
        recR[i] += r[i] * c;
    }
    gainMon = monTarget;
    gainRec = recTarget;

    if (run && player->buffer->getNextReadPosition() >= player->length)
        playing = false;
}

void TapeDeck::capture (const float* l, const float* r, int n) noexcept
{
    const juce::SpinLock::ScopedTryLockType tl (lock);
    if (! tl.isLocked() || writer == nullptr)
        return;
    const float* data[] { l, r };
    if (writer->write (data, n))
    {
        recorded.fetch_add (n, std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
            if (std::abs (l[i]) > 1.0e-4f || std::abs (r[i]) > 1.0e-4f)
            {
                lastSound.store (recorded.load (std::memory_order_relaxed), std::memory_order_relaxed);
                break;
            }
    }
    else
        overruns.fetch_add (1, std::memory_order_relaxed);
}
