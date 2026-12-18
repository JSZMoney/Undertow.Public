#include "LiveStems.h"
#include "SystemAudio.h"

#include <chrono>
#include <cmath>
#include <cstring>

namespace
{
constexpr int modelRate = stems::sampleRate;
} // namespace

//==============================================================================
void LiveSplitter::StreamResampler::reset (double inRate, double outRate)
{
    ratio = inRate / outRate;
    interp.reset();
    pending.clear();
}

void LiveSplitter::StreamResampler::push (const float* data, int n)
{
    pending.insert (pending.end(), data, data + n);
}

void LiveSplitter::StreamResampler::pull (std::vector<float>& out)
{
    if (ratio == 1.0)
    {
        out.insert (out.end(), pending.begin(), pending.end());
        pending.clear();
        return;
    }
    // Produce only as many samples as the pending input surely covers
    const int canMake = (int) std::floor (((double) pending.size() - 2.0) / ratio);
    if (canMake <= 0)
        return;
    const size_t start = out.size();
    out.resize (start + (size_t) canMake);
    const int used = interp.process (ratio, pending.data(), out.data() + start, canMake);
    pending.erase (pending.begin(), pending.begin() + juce::jlimit (0, (int) pending.size(), used));
}

//==============================================================================
LiveSplitter::LiveSplitter (juce::File file) : Thread ("Live stems"), modelFile (std::move (file))
{
    for (auto& b : block)
        b.assign ((size_t) sysaudio::maxBlock, 0.0f);
}

LiveSplitter::~LiveSplitter()
{
    stopWorker();
}

juce::String LiveSplitter::getError() const
{
    const juce::ScopedLock sl (errorLock);
    return error;
}

void LiveSplitter::stopWorker()
{
    signalThreadShouldExit();
    stopThread (15000); // a model run can't be interrupted; it takes at most a few seconds
}

void LiveSplitter::prepare (double deviceRate)
{
    stopWorker();
    rate = deviceRate > 0.0 ? deviceRate : 48000.0;

    inFifo.reset();
    outFifo.reset();
    for (auto& d : inData)
        d.assign ((size_t) inCapacity, 0.0f);
    for (auto& d : outData)
        d.assign ((size_t) outCapacity, 0.0f);
    for (auto& b : block)
        std::fill (b.begin(), b.end(), 0.0f);

    playing = false;
    waited = 0;
    delaySeconds = 0.0f;
    underruns = 0;
    state = modelFile.existsAsFile() ? State::loading : State::noModel;
    startThread();
}

//==============================================================================
void LiveSplitter::process (const float* left, const float* right, int n) noexcept
{
    // In
    {
        int s1, z1, s2, z2;
        inFifo.prepareToWrite (n, s1, z1, s2, z2);
        const float* src[] { left, right };
        for (int c = 0; c < 2; ++c)
        {
            std::copy (src[c], src[c] + z1, inData[c].data() + s1);
            std::copy (src[c] + z1, src[c] + z1 + z2, inData[c].data() + s2);
        }
        inFifo.finishedWrite (z1 + z2);
    }

    // Out: once the first stems arrive, wait a margin before playing, so later runs have slack
    if (! playing && outFifo.getNumReady() > 0)
    {
        waited += n;
        if (waited >= (int64_t) (marginSeconds * rate))
            playing = true;
    }

    int got = 0;
    if (playing)
    {
        int s1, z1, s2, z2;
        outFifo.prepareToRead (n, s1, z1, s2, z2);
        for (int k = 0; k < 8; ++k)
        {
            std::copy (outData[k].data() + s1, outData[k].data() + s1 + z1, block[(size_t) k].data());
            std::copy (outData[k].data() + s2, outData[k].data() + s2 + z2, block[(size_t) k].data() + z1);
        }
        got = z1 + z2;
        outFifo.finishedRead (got);
        if (got < n) // the worker fell behind: rebuffer
        {
            playing = false;
            waited = 0;
            underruns.fetch_add (1, std::memory_order_relaxed);
        }
    }
    for (auto& b : block)
        std::fill (b.begin() + got, b.begin() + n, 0.0f);
}

//==============================================================================
void LiveSplitter::run()
{
    auto setError = [this] (const juce::String& e) {
        const juce::ScopedLock sl (errorLock);
        error = e;
        state = State::error;
    };

    // Wait for the model (it may still be downloading)
    while (! modelFile.existsAsFile())
    {
        state = State::noModel;
        if (threadShouldExit())
            return;
        wait (500);
    }

    if (model == nullptr)
    {
        state = State::loading;
        try
        {
            model = std::make_unique<stems::Model> (modelFile.getFullPathName().toStdString(),
                                                    juce::jmax (1, juce::SystemStats::getNumPhysicalCpus() - 1));
        }
        catch (const std::exception& e)
        {
            return setError (juce::String ("Couldn't load the stem model: ") + e.what());
        }
    }

    const int S = stems::segmentSamples;
    const int R = (int) std::lround (lookaheadSeconds * modelRate);
    const int X = (int) std::lround (fadeSeconds * modelRate);

    std::vector<std::vector<float>> seg (8, std::vector<float> ((size_t) S));
    std::vector<float*> segPtrs;
    for (auto& v : seg)
        segPtrs.push_back (v.data());

    // Pick the hop: a window has to be separated faster than the hop, with room to spare.
    // The first run is slower (warm-up), so time a second one.
    auto chooseHop = [] (double compute) {
        return juce::jlimit (minHopSeconds, maxHopSeconds(), std::ceil (compute * 1.35 * 4.0) / 4.0);
    };
    double hop = minHopSeconds;
    {
        std::vector<float> quiet ((size_t) S, 0.0f);
        for (int i = 0; i < S; ++i)
            quiet[(size_t) i] = 1.0e-3f * std::sin ((float) i * 0.05f);
        double best = 1.0e9;
        for (int run = 0; run < 2 && ! threadShouldExit(); ++run)
        {
            const auto t0 = std::chrono::steady_clock::now();
            try
            {
                model->runSegment (quiet.data(), quiet.data(), segPtrs.data());
            }
            catch (const std::exception& e)
            {
                return setError (juce::String ("Stem separation failed: ") + e.what());
            }
            best = std::min (best, std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count());
        }
        hop = chooseHop (best);
        computeSeconds = (float) best;
    }
    int H = (int) std::lround (hop * modelRate);
    hopNow = (float) hop;
    state = State::buffering;

    // Audio that arrived during loading is old news: start from now
    inFifo.finishedRead (inFifo.getNumReady());

    std::vector<float> hist[2] { std::vector<float> ((size_t) S, 0.0f), std::vector<float> ((size_t) S, 0.0f) };
    std::vector<float> norm[2] { std::vector<float> ((size_t) S), std::vector<float> ((size_t) S) };
    std::vector<float> pend[2];
    StreamResampler inRs[2], outRs[8];
    for (auto& r : inRs)
        r.reset (rate, modelRate);
    for (auto& r : outRs)
        r.reset (modelRate, rate);

    std::vector<float> prevTail[8], emitted, outv[8], tmp;
    bool havePrev = false, first = true;
    int slowRuns = 0;

    while (! threadShouldExit())
    {
        // Drain the input FIFO and resample to 44.1 kHz
        if (const int ready = inFifo.getNumReady(); ready > 0)
        {
            int s1, z1, s2, z2;
            inFifo.prepareToRead (ready, s1, z1, s2, z2);
            for (int c = 0; c < 2; ++c)
            {
                tmp.assign (inData[c].data() + s1, inData[c].data() + s1 + z1);
                tmp.insert (tmp.end(), inData[c].data() + s2, inData[c].data() + s2 + z2);
                inRs[c].push (tmp.data(), (int) tmp.size());
                inRs[c].pull (pend[c]);
            }
            inFifo.finishedRead (z1 + z2);
        }

        if ((int) pend[0].size() < H || (int) pend[1].size() < H)
        {
            wait (5);
            continue;
        }

        // Slide the window by H
        double sum = 0.0;
        for (int c = 0; c < 2; ++c)
        {
            std::memmove (hist[c].data(), hist[c].data() + H, sizeof (float) * (size_t) (S - H));
            std::copy (pend[c].begin(), pend[c].begin() + H, hist[c].begin() + (S - H));
            pend[c].erase (pend[c].begin(), pend[c].begin() + H);
        }

        // Normalise by the window's mono mix (as the offline separation does per track)
        for (int i = 0; i < S; ++i)
            sum += 0.5 * ((double) hist[0][(size_t) i] + (double) hist[1][(size_t) i]);
        const double mean = sum / S;
        double var = 0.0;
        for (int i = 0; i < S; ++i)
        {
            const double d = 0.5 * ((double) hist[0][(size_t) i] + (double) hist[1][(size_t) i]) - mean;
            var += d * d;
        }
        const double stdev = std::sqrt (var / (S - 1)) + 1.0e-8;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < S; ++i)
                norm[c][(size_t) i] = (float) (((double) hist[c][(size_t) i] - mean) / stdev);

        const auto t0 = std::chrono::steady_clock::now();
        try
        {
            model->runSegment (norm[0].data(), norm[1].data(), segPtrs.data());
        }
        catch (const std::exception& e)
        {
            return setError (juce::String ("Stem separation failed: ") + e.what());
        }
        const float compute = (float) std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        computeSeconds = compute;

        // Keep [regionStart, regionStart + H), cross-fading its first X samples with the
        // previous run's tail; keep [H, H + X) of this region as the next tail.
        // (The previous tail always sits at S - R - X - H after the slide, so H may change.)
        const int regionStart = S - R - H - X;
        emitted.resize ((size_t) H);
        for (int k = 0; k < 8; ++k)
        {
            const float* src = seg[(size_t) k].data() + regionStart;
            for (int i = 0; i < H; ++i)
            {
                const float v = (float) ((double) src[i] * stdev + mean);
                if (i < X && havePrev)
                {
                    const float w = (float) i / (float) X;
                    emitted[(size_t) i] = prevTail[k][(size_t) i] * (1.0f - w) + v * w;
                }
                else
                {
                    emitted[(size_t) i] = v;
                }
            }
            prevTail[k].resize ((size_t) X);
            for (int i = 0; i < X; ++i)
                prevTail[k][(size_t) i] = (float) ((double) src[H + i] * stdev + mean);

            outRs[k].push (emitted.data(), H);
            outRs[k].pull (outv[k]);
        }
        havePrev = true;

        // Hand the stems to the audio thread
        size_t count = outv[0].size();
        for (auto& v : outv)
            count = std::min (count, v.size());
        if (count > 0)
        {
            int s1, z1, s2, z2;
            outFifo.prepareToWrite ((int) count, s1, z1, s2, z2);
            for (int k = 0; k < 8; ++k)
            {
                std::copy (outv[k].begin(), outv[k].begin() + z1, outData[k].data() + s1);
                std::copy (outv[k].begin() + z1, outv[k].begin() + z1 + z2, outData[k].data() + s2);
                outv[k].erase (outv[k].begin(), outv[k].begin() + (z1 + z2));
            }
            outFifo.finishedWrite (z1 + z2);
        }

        if (first)
        {
            delaySeconds = (float) (hop + lookaheadSeconds + fadeSeconds + marginSeconds) + compute;
            first = false;
        }

        // Machine busier than at the start: lengthen the hop (one rebuffer, then steady again)
        slowRuns = compute > hop * 0.95 ? slowRuns + 1 : 0;
        if (slowRuns >= 2 && hop < maxHopSeconds())
        {
            hop = chooseHop (compute);
            H = (int) std::lround (hop * modelRate);
            hopNow = (float) hop;
            delaySeconds = (float) (hop + lookaheadSeconds + fadeSeconds + marginSeconds) + compute;
            slowRuns = 0;
        }

        // Too slow even at the longest hop: drop the backlog rather than drift ever further behind
        const bool hopeless = compute > maxHopSeconds() * 0.95;
        if (hopeless && (int) pend[0].size() > 2 * H)
            for (auto& p : pend)
                p.erase (p.begin(), p.end() - H);
        state = hopeless ? State::tooSlow : State::live;
    }
}
