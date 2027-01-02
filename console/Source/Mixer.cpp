#include "Mixer.h"

#include <cmath>

namespace
{
float dbToGain (float db) noexcept
{
    return db <= Mixer::minDb ? 0.0f : std::pow (10.0f, db * 0.05f);
}

void bumpMax (std::atomic<float>& a, float v) noexcept
{
    float cur = a.load (std::memory_order_relaxed);
    while (v > cur && ! a.compare_exchange_weak (cur, v, std::memory_order_relaxed))
    {
    }
}

// Linear ramp from current to target over n samples; leaves current at target.
struct Ramp
{
    float value, step;
    Ramp (float& current, float target, int n) noexcept
        : value (current), step (n > 0 ? (target - current) / (float) n : 0.0f)
    {
        current = target;
    }
    float next() noexcept
    {
        const float v = value;
        value += step;
        return v;
    }
};


const char* kindName (sysaudio::SourceKind k)
{
    switch (k)
    {
        case sysaudio::SourceKind::app: return "app";
        case sysaudio::SourceKind::input: return "input";
        case sysaudio::SourceKind::stem: return "stem";
        case sysaudio::SourceKind::otherApps: break;
    }
    return "other";
}

sysaudio::SourceKind kindFromName (const juce::String& s)
{
    if (s == "app") return sysaudio::SourceKind::app;
    if (s == "input") return sysaudio::SourceKind::input;
    if (s == "stem") return sysaudio::SourceKind::stem;
    return sysaudio::SourceKind::otherApps;
}
} // namespace

//==============================================================================
void Mixer::Meter::push (const float* l, const float* r, int n) noexcept
{
    float pl = 0.0f, pr = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        pl = std::max (pl, std::abs (l[i]));
        pr = std::max (pr, std::abs (r[i]));
    }
    bumpMax (left, std::isfinite (pl) ? pl : 0.0f);
    bumpMax (right, std::isfinite (pr) ? pr : 0.0f);
    if (pl >= 1.0f || pr >= 1.0f)
        over.store (true, std::memory_order_relaxed);
}

void Mixer::Limiter::prepare (double sr)
{
    look = juce::jmax (8, (int) std::round (0.0015 * sr));
    release = 1.0f - std::exp (-1.0f / (float) (0.08 * sr)); // ~80 ms
    delayL.assign ((size_t) look, 0.0f);
    delayR.assign ((size_t) look, 0.0f);
    minHist.assign ((size_t) look + 1, 1.0f); // one longer than the delay, so the gain is down in time
    avgHist.assign ((size_t) look, 1.0f);
    avgSum = (double) look;
    pos = minPos = 0;
    held = 1.0f;
}

void Mixer::Limiter::process (float* l, float* r, int n) noexcept
{
    if (delayL.empty())
        return;
    float most = 0.0f;
    const int window = look + 1;
    for (int i = 0; i < n; ++i)
    {
        float a = std::isfinite (l[i]) ? l[i] : 0.0f;
        float b = std::isfinite (r[i]) ? r[i] : 0.0f;
        const float peak = std::max (std::abs (a), std::abs (b));
        minHist[(size_t) minPos] = peak > ceiling ? ceiling / peak : 1.0f;
        minPos = (minPos + 1) % window;

        float m = 1.0f;
        for (int k = 0; k < window; ++k)
            m = std::min (m, minHist[(size_t) k]);

        held = m < held ? m : held + (m - held) * release;

        avgSum += (double) held - (double) avgHist[(size_t) pos];
        avgHist[(size_t) pos] = held;
        const float g = (float) (avgSum / (double) look);

        const float dl = delayL[(size_t) pos], dr = delayR[(size_t) pos];
        delayL[(size_t) pos] = a;
        delayR[(size_t) pos] = b;
        pos = (pos + 1) % look;

        l[i] = juce::jlimit (-1.0f, 1.0f, dl * g);
        r[i] = juce::jlimit (-1.0f, 1.0f, dr * g);
        most = std::max (most, 1.0f - g);
    }
    if (most > 0.0f)
    {
        const float db = -juce::Decibels::gainToDecibels (1.0f - most, -100.0f);
        float cur = reductionDb.load (std::memory_order_relaxed);
        while (db > cur && ! reductionDb.compare_exchange_weak (cur, db, std::memory_order_relaxed)) {}
    }
}

std::pair<float, float> Mixer::Meter::take() noexcept
{
    return { left.exchange (0.0f), right.exchange (0.0f) };
}

Mixer::Channel::Channel (juce::AudioPluginFormatManager& fm, int id)
    : uid (id), chain (std::make_unique<PluginChain> (fm, channelSlots))
{
    l.assign ((size_t) sysaudio::maxBlock, 0.0f);
    r.assign ((size_t) sysaudio::maxBlock, 0.0f);
    dryL.assign ((size_t) sysaudio::maxBlock, 0.0f);
    dryR.assign ((size_t) sysaudio::maxBlock, 0.0f);
}

Mixer::Aux::Aux (juce::AudioPluginFormatManager& fm) : chain (std::make_unique<PluginChain> (fm, auxSlots))
{
    l.assign ((size_t) sysaudio::maxBlock, 0.0f);
    r.assign ((size_t) sysaudio::maxBlock, 0.0f);
}

//==============================================================================
Mixer::Mixer()
{
    formatManager.addDefaultFormats(); // AU + VST3 (JUCE_PLUGINHOST_AU / _VST3)

    for (int i = 0; i < numAux; ++i)
    {
        aux[(size_t) i] = std::make_unique<Aux> (formatManager);
        aux[(size_t) i]->name = "AUX " + juce::String (i + 1);
    }
    mainLimiter.prepare (sampleRate);
    recordLimiter.prepare (sampleRate);
    monitorChain = std::make_unique<PluginChain> (formatManager, busSlots);
    recordChain = std::make_unique<PluginChain> (formatManager, busSlots);

    mainL.assign ((size_t) sysaudio::maxBlock, 0.0f);
    mainR.assign ((size_t) sysaudio::maxBlock, 0.0f);
    recL.assign ((size_t) sysaudio::maxBlock, 0.0f);
    recR.assign ((size_t) sysaudio::maxBlock, 0.0f);
}

Mixer::~Mixer()
{
    const juce::SpinLock::ScopedLockType sl (structureLock);
    channels.clear();
}

//==============================================================================
Mixer::Channel& Mixer::addChannel (const sysaudio::SourceSpec& source, const juce::String& name)
{
    auto ch = std::make_unique<Channel> (formatManager, nextUid++);
    ch->source = source;
    ch->name = name;
    ch->chain->prepare (sampleRate, blockSize);

    auto& ref = *ch;
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        channels.push_back (std::move (ch));
        relinkStems();
    }
    structureChanged();
    return ref;
}

void Mixer::removeChannel (int uid)
{
    std::vector<std::unique_ptr<Channel>> old;
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        for (auto it = channels.begin(); it != channels.end();)
        {
            // the channel itself, and its stem channels if it's split
            if ((*it)->uid == uid || (*it)->stemOf == uid)
            {
                old.push_back (std::move (*it));
                it = channels.erase (it);
            }
            else
            {
                ++it;
            }
        }
        relinkStems();
    }
    if (! old.empty())
    {
        for (auto& c : old)
        {
            c->chain->onSlotAboutToChange = nullptr;
            c->chain->onSlotChanged = nullptr;
        }
        old.clear(); // stops any splitter worker
        structureChanged();
    }
}

bool Mixer::anySoloed() const
{
    for (auto& c : channels)
        if (c->solo.load())
            return true;
    for (auto& a : aux)
        if (a->solo.load())
            return true;
    return false;
}

void Mixer::clearSolos()
{
    for (auto& c : channels)
        c->solo = false;
    for (auto& a : aux)
        a->solo = false;
}

void Mixer::relinkStems()
{
    for (auto& c : channels)
    {
        c->parent = nullptr;
        if (c->source.kind == sysaudio::SourceKind::stem)
            for (auto& p : channels)
                if (p->uid == c->stemOf)
                    c->parent = p.get();
    }
}

bool Mixer::hasStems (int uid)
{
    auto* c = findChannel (uid);
    return c != nullptr && c->splitter != nullptr;
}

void Mixer::setStems (int uid, bool on)
{
    auto* c = findChannel (uid);
    if (c == nullptr || c->source.kind == sysaudio::SourceKind::stem || on == (c->splitter != nullptr))
        return;

    if (! on)
    {
        std::unique_ptr<LiveSplitter> old;
        std::vector<std::unique_ptr<Channel>> stemsGone;
        {
            const juce::SpinLock::ScopedLockType sl (structureLock);
            old = std::move (c->splitter);
            for (auto it = channels.begin(); it != channels.end();)
                if ((*it)->stemOf == uid)
                {
                    stemsGone.push_back (std::move (*it));
                    it = channels.erase (it);
                }
                else
                {
                    ++it;
                }
            relinkStems();
        }
        for (auto& s : stemsGone)
        {
            s->chain->onSlotAboutToChange = nullptr;
            s->chain->onSlotChanged = nullptr;
        }
        stemsGone.clear();
        old.reset();
        structureChanged();
        return;
    }

    auto splitter = std::make_unique<LiveSplitter> (stemModelFile);
    splitter->prepare (sampleRate);
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        c->splitter = std::move (splitter);
    }
    addStemChannels (uid);
    structureChanged();
}

void Mixer::addStemChannels (int uid)
{
    auto* c = findChannel (uid);
    if (c == nullptr)
        return;

    // Vocals, Drums, Bass, Instruments (model order: drums 0, bass 1, other 2, vocals 3)
    const std::pair<int, const char*> stemList[] { { 3, "Vocals" }, { 0, "Drums" }, { 1, "Bass" }, { 2, "Instruments" } };
    std::vector<std::unique_ptr<Channel>> fresh;
    for (auto& [index, name] : stemList)
    {
        auto ch = std::make_unique<Channel> (formatManager, nextUid++);
        ch->source.kind = sysaudio::SourceKind::stem;
        ch->name = name;
        ch->stemOf = uid;
        ch->stemIndex = index;
        ch->rec = c->rec.load();
        ch->chain->prepare (sampleRate, blockSize);
        fresh.push_back (std::move (ch));
    }

    const juce::SpinLock::ScopedLockType sl (structureLock);
    auto pos = std::find_if (channels.begin(), channels.end(), [uid] (auto& p) { return p->uid == uid; });
    channels.insert (pos + 1, std::make_move_iterator (fresh.begin()), std::make_move_iterator (fresh.end()));
    relinkStems();
}

void Mixer::moveChannel (int uid, int delta)
{
    // Split channels and their stems stay together, in place
    if (auto* c = findChannel (uid); c == nullptr || c->splitter != nullptr || c->source.kind == sysaudio::SourceKind::stem)
        return;
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        for (size_t i = 0; i < channels.size(); ++i)
            if (channels[i]->uid == uid)
            {
                const int j = (int) i + delta;
                if (j < 0 || j >= (int) channels.size())
                    return;
                if (channels[(size_t) j]->splitter != nullptr || channels[(size_t) j]->source.kind == sysaudio::SourceKind::stem)
                    return; // don't break up a split group
                std::swap (channels[i], channels[(size_t) j]);
                break;
            }
    }
    structureChanged();
}

void Mixer::clearChannels()
{
    std::vector<std::unique_ptr<Channel>> old;
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        std::swap (old, channels);
    }
    for (auto& c : old)
    {
        c->chain->onSlotAboutToChange = nullptr;
        c->chain->onSlotChanged = nullptr;
    }
    old.clear();
    structureChanged();
}

Mixer::Channel* Mixer::findChannel (int uid)
{
    for (auto& c : channels)
        if (c->uid == uid)
            return c.get();
    return nullptr;
}

std::vector<sysaudio::SourceSpec> Mixer::sources()
{
    std::vector<sysaudio::SourceSpec> list;
    pendingOrder.clear();
    for (auto& c : channels)
    {
        if ((int) list.size() >= sysaudio::maxSources)
            break;
        if (c->source.kind == sysaudio::SourceKind::stem)
            continue; // fed by the mixer, not the engine
        list.push_back (c->source);
        pendingOrder.push_back (c->uid);
    }
    return list;
}

void Mixer::structureChanged()
{
    if (onStructureChanged)
        onStructureChanged();
}

//==============================================================================
void Mixer::prepare (double newSampleRate, int maxBlockSize)
{
    sampleRate = newSampleRate;
    blockSize = juce::jlimit (16, sysaudio::maxBlock, maxBlockSize);
    tape.prepare (sampleRate, blockSize);
    for (auto& tv : tvs)
        tv.prepare (newSampleRate);
    sonos.prepare (newSampleRate);
    laterL.assign ((size_t) (sampleRate * 16.0), 0.0f);
    laterR.assign (laterL.size(), 0.0f);
    laterAt = laterBy = 0;

    const juce::SpinLock::ScopedLockType sl (structureLock);
    for (auto& c : channels)
    {
        c->chain->prepare (sampleRate, blockSize);
        if (c->splitter != nullptr)
            c->splitter->prepare (sampleRate);
        const auto it = std::find (pendingOrder.begin(), pendingOrder.end(), c->uid);
        c->sourceIndex = it != pendingOrder.end() ? (int) (it - pendingOrder.begin()) : -1;
        c->gainL = c->gainR = c->gainRec = 0.0f;
        for (auto& g : c->gainSend)
            g = 0.0f;
    }
    for (auto& a : aux)
    {
        a->chain->prepare (sampleRate, blockSize);
        a->gain = a->gainRec = 0.0f;
    }
    monitorChain->prepare (sampleRate, blockSize);
    recordChain->prepare (sampleRate, blockSize);
    mainLimiter.prepare (sampleRate);
    recordLimiter.prepare (sampleRate);
    gainMain = 0.0f;
}

void Mixer::render (const sysaudio::Block& block) noexcept
{
    juce::ScopedNoDenormals noDenormals;

    const juce::SpinLock::ScopedTryLockType tl (structureLock);
    if (! tl.isLocked())
        return; // channels are being added/removed: one silent block

    const int n = juce::jmin (block.numFrames, sysaudio::maxBlock);
    const bool print = printFx.load (std::memory_order_relaxed);

    std::fill (mainL.begin(), mainL.begin() + n, 0.0f);
    std::fill (mainR.begin(), mainR.begin() + n, 0.0f);
    std::fill (recL.begin(), recL.begin() + n, 0.0f);
    std::fill (recR.begin(), recR.begin() + n, 0.0f);
    for (auto& a : aux)
    {
        std::fill (a->l.begin(), a->l.begin() + n, 0.0f);
        std::fill (a->r.begin(), a->r.begin() + n, 0.0f);
    }

    // Solo is for listening: it only changes the monitor mix, never the sends or the record bus.
    // Several channels and aux returns can be soloed at once. An unsoloed aux return stays
    // audible while a channel that sends to it is soloed (so a soloed vocal keeps its reverb),
    // unless some aux return is itself soloed.
    bool anySolo = false, anyAuxSolo = false;
    for (auto& c : channels)
        anySolo = anySolo || (c->solo.load (std::memory_order_relaxed) && c->splitter == nullptr);
    for (auto& a : aux)
        anyAuxSolo = anyAuxSolo || a->solo.load (std::memory_order_relaxed);
    anySolo = anySolo || anyAuxSolo;
    bool auxFedBySolo[numAux] {};

    // Channel strips
    for (auto& cp : channels)
    {
        auto& c = *cp;
        float* l = c.l.data();
        float* r = c.r.data();

        const int idx = c.sourceIndex.load (std::memory_order_relaxed);
        if (c.source.kind == sysaudio::SourceKind::stem)
        {
            const auto* p = c.parent;
            if (p != nullptr && p->splitter != nullptr && c.stemIndex >= 0)
            {
                std::copy (p->splitter->stem (c.stemIndex, 0), p->splitter->stem (c.stemIndex, 0) + n, l);
                std::copy (p->splitter->stem (c.stemIndex, 1), p->splitter->stem (c.stemIndex, 1) + n, r);
            }
            else
            {
                std::fill (l, l + n, 0.0f);
                std::fill (r, r + n, 0.0f);
            }
        }
        else if (idx >= 0 && idx < block.numSources)
        {
            std::copy (block.sourceL[idx], block.sourceL[idx] + n, l);
            std::copy (block.sourceR[idx], block.sourceR[idx] + n, r);
        }
        else
        {
            std::fill (l, l + n, 0.0f);
            std::fill (r, r + n, 0.0f);
        }

        if (! print)
        {
            std::copy (l, l + n, c.dryL.data());
            std::copy (r, r + n, c.dryR.data());
        }

        c.chain->process (l, r, n);

        const float fader = dbToGain (c.faderDb.load (std::memory_order_relaxed));

        // A split channel: its fader sets the level into the splitter; it isn't heard itself
        // (solo doesn't cut it, or soloing one of its stems would silence the stems too)
        if (c.splitter != nullptr)
        {
            Ramp feed (c.gainL, c.mute.load (std::memory_order_relaxed) ? 0.0f : fader, n);
            for (int i = 0; i < n; ++i)
            {
                const float g = feed.next();
                l[i] *= g;
                r[i] *= g;
            }
            c.meter.push (l, r, n);
            c.splitter->process (l, r, n);
            continue;
        }

        const float pan = juce::jlimit (-1.0f, 1.0f, c.pan.load (std::memory_order_relaxed));
        const bool muted = c.mute.load (std::memory_order_relaxed);
        const bool soloed = c.solo.load (std::memory_order_relaxed);
        const bool on = ! muted && c.monitorOn.load (std::memory_order_relaxed) && (! anySolo || soloed);
        const float panL = pan > 0.0f ? 1.0f - pan : 1.0f;
        const float panR = pan < 0.0f ? 1.0f + pan : 1.0f;

        Ramp gl (c.gainL, on ? fader * panL : 0.0f, n);
        Ramp gr (c.gainR, on ? fader * panR : 0.0f, n);
        Ramp grec (c.gainRec, c.rec.load (std::memory_order_relaxed) ? 1.0f : 0.0f, n);

        // Sends (before the fader is applied, so pre-fader buses can skip it)
        for (int k = 0; k < numAux; ++k)
        {
            auto& a = *aux[(size_t) k];
            const float level = dbToGain (c.sendDb[k].load (std::memory_order_relaxed));
            const float target = muted ? 0.0f : level * (a.preFader.load (std::memory_order_relaxed) ? 1.0f : fader);
            if (soloed && target > 0.0f)
                auxFedBySolo[k] = true;
            if (target == 0.0f && c.gainSend[k] == 0.0f)
                continue;
            Ramp gs (c.gainSend[k], target, n);
            float* al = a.l.data();
            float* ar = a.r.data();
            for (int i = 0; i < n; ++i)
            {
                const float v = gs.next();
                al[i] += l[i] * v;
                ar[i] += r[i] * v;
            }
        }

        const float* rl = print ? l : c.dryL.data();
        const float* rr = print ? r : c.dryR.data();

        for (int i = 0; i < n; ++i)
        {
            const float sr = grec.next();
            recL[(size_t) i] += rl[i] * sr;
            recR[(size_t) i] += rr[i] * sr;

            l[i] *= gl.next();
            r[i] *= gr.next();
            mainL[(size_t) i] += l[i];
            mainR[(size_t) i] += r[i];
        }
        c.meter.push (l, r, n);
    }

    // Aux returns
    for (int k = 0; k < numAux; ++k)
    {
        auto& a = *aux[(size_t) k];
        a.chain->process (a.l.data(), a.r.data(), n);
        const float target = a.mute.load (std::memory_order_relaxed) ? 0.0f : dbToGain (a.faderDb.load (std::memory_order_relaxed));
        const bool heard = ! anySolo || a.solo.load (std::memory_order_relaxed) || (! anyAuxSolo && auxFedBySolo[k]);
        Ramp g (a.gain, target, n);
        Ramp gmon (a.gainMon, heard ? 1.0f : 0.0f, n);
        Ramp gr (a.gainRec, print && a.rec.load (std::memory_order_relaxed) ? 1.0f : 0.0f, n);
        for (int i = 0; i < n; ++i)
        {
            const float v = g.next(), vr = gr.next(), vm = gmon.next();
            a.l[(size_t) i] *= v;
            a.r[(size_t) i] *= v;
            mainL[(size_t) i] += a.l[(size_t) i] * vm;
            mainR[(size_t) i] += a.r[(size_t) i] * vm;
            recL[(size_t) i] += a.l[(size_t) i] * vr;
            recR[(size_t) i] += a.r[(size_t) i] * vr;
        }
        a.meter.push (a.l.data(), a.r.data(), n);
    }

    tape.playInto (mainL.data(), mainR.data(), recL.data(), recR.data(), n);

    // Monitor (inserts first, then volume)
    monitorChain->process (mainL.data(), mainR.data(), n);
    float monitor = monitorMute.load (std::memory_order_relaxed) ? 0.0f : dbToGain (monitorDb.load (std::memory_order_relaxed));
    if (dim.load (std::memory_order_relaxed))
        monitor *= dbToGain (dimDb);
    const bool monoSum = mono.load (std::memory_order_relaxed);
    Ramp gm (gainMain, monitor, n);
    for (int i = 0; i < n; ++i)
    {
        const float g = gm.next();
        float a = mainL[(size_t) i], b = mainR[(size_t) i];
        if (monoSum)
            a = b = 0.5f * (a + b);
        block.mainL[i] = std::isfinite (a) ? a * g : 0.0f;
        block.mainR[i] = std::isfinite (b) ? b * g : 0.0f;
    }
    mainMeter.push (block.mainL, block.mainR, n);
    mainLimiter.process (block.mainL, block.mainR, n);
    bool casting = sonos.isPulling();
    for (auto& tv : tvs)
    {
        tv.capture (block.mainL, block.mainR, n);
        casting = casting || tv.isPulling();
    }
    sonos.capture (block.mainL, block.mainR, n);
    delayLocal (block.mainL, block.mainR, n, casting);
    if (casting && castMutesLocal.load (std::memory_order_relaxed))
    {
        std::fill (block.mainL, block.mainL + n, 0.0f);
        std::fill (block.mainR, block.mainR + n, 0.0f);
    }

    // Record bus
    recordChain->process (recL.data(), recR.data(), n);
    recordMeter.push (recL.data(), recR.data(), n);
    recordLimiter.process (recL.data(), recR.data(), n);
    tape.capture (recL.data(), recR.data(), n);
    if (block.recordL != nullptr && block.recordR != nullptr)
    {
        std::copy (recL.begin(), recL.begin() + n, block.recordL);
        std::copy (recR.begin(), recR.begin() + n, block.recordR);
    }
}

//==============================================================================
void Mixer::delayLocal (float* l, float* r, int n, bool casting) noexcept
{
    const size_t size = laterL.size();
    if (size == 0)
        return;
    const auto wanted = casting ? juce::jmin (size - 1, (size_t) (juce::jmax (0.0, localDelay.load (std::memory_order_relaxed)) * sampleRate)) : (size_t) 0;
    const float step = 1.0f / (float) (0.02 * sampleRate);
    for (int i = 0; i < n; ++i)
    {
        laterL[laterAt] = l[i];
        laterR[laterAt] = r[i];
        if (laterBy != wanted)
        {
            laterGain -= step;
            if (laterGain <= 0.0f)
            {
                laterGain = 0.0f;
                laterBy = wanted;
            }
        }
        else if (laterGain < 1.0f)
            laterGain = juce::jmin (1.0f, laterGain + step);
        const size_t from = laterAt >= laterBy ? laterAt - laterBy : laterAt + size - laterBy;
        l[i] = laterL[from] * laterGain;
        r[i] = laterR[from] * laterGain;
        if (++laterAt == size)
            laterAt = 0;
    }
}

std::unique_ptr<juce::XmlElement> Mixer::saveState() const
{
    auto xml = std::make_unique<juce::XmlElement> ("MIXER");
    xml->setAttribute ("version", 2);
    xml->setAttribute ("monitorDb", (double) monitorDb.load());
    xml->setAttribute ("monitorMute", monitorMute.load());
    xml->setAttribute ("dim", dim.load());
    xml->setAttribute ("mono", mono.load());
    xml->setAttribute ("printFx", printFx.load());
    xml->setAttribute ("tapeMon", tape.toMonitor.load());
    xml->setAttribute ("tapeRec", tape.toRecord.load());
    xml->setAttribute ("tapeDb", (double) tape.levelDb.load());
    xml->setAttribute ("output", juce::String (outputUid));
    xml->setAttribute ("record", juce::String (recordUid));
    xml->setAttribute ("input", juce::String (inputUid));

    for (auto& c : channels)
    {
        auto* e = xml->createNewChildElement ("CHANNEL");
        e->setAttribute ("kind", kindName (c->source.kind));
        e->setAttribute ("app", juce::String (c->source.appId));
        e->setAttribute ("device", juce::String (c->source.deviceUid));
        e->setAttribute ("inputChannel", c->source.inputChannel);
        e->setAttribute ("stereo", c->source.stereo);
        e->setAttribute ("name", c->name);
        e->setAttribute ("faderDb", (double) c->faderDb.load());
        e->setAttribute ("pan", (double) c->pan.load());
        for (int k = 0; k < numAux; ++k)
            e->setAttribute ("send" + juce::String (k + 1), (double) c->sendDb[k].load());
        e->setAttribute ("mute", c->mute.load());
        e->setAttribute ("solo", c->solo.load());
        e->setAttribute ("rec", c->rec.load());
        e->setAttribute ("mon", c->monitorOn.load());
        if (c->splitter != nullptr)
            e->setAttribute ("stems", true);
        if (c->source.kind == sysaudio::SourceKind::stem)
        {
            e->setAttribute ("stemIndex", c->stemIndex);
            for (size_t p = 0; p < channels.size(); ++p) // parent by position in this list
                if (channels[p]->uid == c->stemOf)
                    e->setAttribute ("stemOf", (int) p);
        }
        e->addChildElement (c->chain->saveState ("CHAIN").release());
    }

    for (int k = 0; k < numAux; ++k)
    {
        auto& a = *aux[(size_t) k];
        auto* e = xml->createNewChildElement ("AUX");
        e->setAttribute ("index", k);
        e->setAttribute ("faderDb", (double) a.faderDb.load());
        e->setAttribute ("mute", a.mute.load());
        e->setAttribute ("pre", a.preFader.load());
        e->setAttribute ("rec", a.rec.load());
        e->setAttribute ("solo", a.solo.load());
        e->addChildElement (a.chain->saveState ("CHAIN").release());
    }
    xml->addChildElement (monitorChain->saveState ("MONITORCHAIN").release());
    xml->addChildElement (recordChain->saveState ("RECORDCHAIN").release());
    return xml;
}

void Mixer::restoreState (const juce::XmlElement& xml)
{
    if (! xml.hasTagName ("MIXER"))
        return;

    monitorDb = (float) xml.getDoubleAttribute ("monitorDb", 0.0);
    monitorMute = xml.getBoolAttribute ("monitorMute", false);
    dim = xml.getBoolAttribute ("dim", false);
    mono = xml.getBoolAttribute ("mono", false);
    printFx = xml.getBoolAttribute ("printFx", true);
    tape.toMonitor = xml.getBoolAttribute ("tapeMon", true);
    tape.toRecord = xml.getBoolAttribute ("tapeRec", false);
    tape.levelDb = (float) xml.getDoubleAttribute ("tapeDb", 0.0);
    outputUid = xml.getStringAttribute ("output").toStdString();
    recordUid = xml.getStringAttribute ("record").toStdString();
    inputUid = xml.getStringAttribute ("input").toStdString();

    // Build the new channel list without telling anyone, then announce it once.
    auto handler = std::move (onStructureChanged);
    onStructureChanged = nullptr;
    clearChannels();

    std::vector<int> uidsByPosition;
    for (auto* e : xml.getChildWithTagNameIterator ("CHANNEL"))
    {
        sysaudio::SourceSpec s;
        s.kind = kindFromName (e->getStringAttribute ("kind"));
        s.appId = e->getStringAttribute ("app").toStdString();
        s.deviceUid = e->getStringAttribute ("device").toStdString();
        s.inputChannel = e->getIntAttribute ("inputChannel", 0);
        s.stereo = e->getBoolAttribute ("stereo", false);

        auto& c = addChannel (s, e->getStringAttribute ("name", "Channel"));
        c.faderDb = (float) e->getDoubleAttribute ("faderDb", 0.0);
        c.pan = (float) e->getDoubleAttribute ("pan", 0.0);
        for (int k = 0; k < numAux; ++k)
            c.sendDb[k] = (float) e->getDoubleAttribute ("send" + juce::String (k + 1), minDb);
        c.mute = e->getBoolAttribute ("mute", false);
        c.solo = e->getBoolAttribute ("solo", false);
        c.rec = e->getBoolAttribute ("rec", true);
        c.monitorOn = e->getBoolAttribute ("mon", true);
        if (auto* chain = e->getChildByName ("CHAIN"))
            c.chain->restoreState (*chain);
        uidsByPosition.push_back (c.uid);

        if (s.kind == sysaudio::SourceKind::stem)
        {
            const int p = e->getIntAttribute ("stemOf", -1);
            c.stemOf = juce::isPositiveAndBelow (p, (int) uidsByPosition.size()) ? uidsByPosition[(size_t) p] : 0;
            c.stemIndex = juce::jlimit (0, stems::numSources - 1, e->getIntAttribute ("stemIndex", 0));
        }
        if (e->getBoolAttribute ("stems", false))
        {
            auto splitter = std::make_unique<LiveSplitter> (stemModelFile);
            splitter->prepare (sampleRate);
            const juce::SpinLock::ScopedLockType sl (structureLock);
            c.splitter = std::move (splitter);
        }
    }
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        // Stem channels whose split channel is gone are dropped
        channels.erase (std::remove_if (channels.begin(), channels.end(),
                                        [this] (auto& ch) {
                                            if (ch->source.kind != sysaudio::SourceKind::stem)
                                                return false;
                                            auto* p = findChannel (ch->stemOf);
                                            return p == nullptr || p->splitter == nullptr;
                                        }),
                        channels.end());
        relinkStems();
    }
    // A split channel saved without its stem channels gets fresh ones
    std::vector<int> needStems;
    for (auto& ch : channels)
        if (ch->splitter != nullptr
            && std::none_of (channels.begin(), channels.end(), [&] (auto& x) { return x->stemOf == ch->uid; }))
            needStems.push_back (ch->uid);
    for (int uid : needStems)
        addStemChannels (uid);

    for (int k = 0; k < numAux; ++k)
    {
        const juce::XmlElement* e = nullptr;
        for (auto* x : xml.getChildWithTagNameIterator ("AUX"))
            if (x->getIntAttribute ("index", -1) == k)
                e = x;

        auto& a = *aux[(size_t) k];
        a.faderDb = e != nullptr ? (float) e->getDoubleAttribute ("faderDb", 0.0) : 0.0f;
        a.mute = e != nullptr && e->getBoolAttribute ("mute", false);
        a.preFader = e != nullptr && e->getBoolAttribute ("pre", false);
        a.rec = e == nullptr || e->getBoolAttribute ("rec", true);
        a.solo = e != nullptr && e->getBoolAttribute ("solo", false);
        const juce::XmlElement empty ("CHAIN");
        const auto* chain = e != nullptr ? e->getChildByName ("CHAIN") : nullptr;
        a.chain->restoreState (chain != nullptr ? *chain : empty);
    }

    const juce::XmlElement emptyChain ("CHAIN");
    const auto* mon = xml.getChildByName ("MONITORCHAIN");
    const auto* rec = xml.getChildByName ("RECORDCHAIN");
    monitorChain->restoreState (mon != nullptr ? *mon : emptyChain);
    recordChain->restoreState (rec != nullptr ? *rec : emptyChain);

    onStructureChanged = std::move (handler);
    structureChanged();
}
