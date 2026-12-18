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
        case sysaudio::SourceKind::otherApps: break;
    }
    return "other";
}

sysaudio::SourceKind kindFromName (const juce::String& s)
{
    if (s == "app") return sysaudio::SourceKind::app;
    if (s == "input") return sysaudio::SourceKind::input;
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
    }
    structureChanged();
    return ref;
}

void Mixer::removeChannel (int uid)
{
    std::unique_ptr<Channel> old;
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        for (auto it = channels.begin(); it != channels.end(); ++it)
            if ((*it)->uid == uid)
            {
                old = std::move (*it);
                channels.erase (it);
                break;
            }
    }
    if (old != nullptr)
    {
        old->chain->onSlotAboutToChange = nullptr;
        old->chain->onSlotChanged = nullptr;
        old.reset();
        structureChanged();
    }
}

void Mixer::moveChannel (int uid, int delta)
{
    {
        const juce::SpinLock::ScopedLockType sl (structureLock);
        for (size_t i = 0; i < channels.size(); ++i)
            if (channels[i]->uid == uid)
            {
                const int j = (int) i + delta;
                if (j < 0 || j >= (int) channels.size())
                    return;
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

    const juce::SpinLock::ScopedLockType sl (structureLock);
    for (auto& c : channels)
    {
        c->chain->prepare (sampleRate, blockSize);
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

    bool anySolo = false;
    for (auto& c : channels)
        anySolo = anySolo || c->solo.load (std::memory_order_relaxed);

    // Channel strips
    for (auto& cp : channels)
    {
        auto& c = *cp;
        float* l = c.l.data();
        float* r = c.r.data();

        const int idx = c.sourceIndex.load (std::memory_order_relaxed);
        if (idx >= 0 && idx < block.numSources)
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
        const float pan = juce::jlimit (-1.0f, 1.0f, c.pan.load (std::memory_order_relaxed));
        const bool on = ! c.mute.load (std::memory_order_relaxed) && (! anySolo || c.solo.load (std::memory_order_relaxed));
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
            const float target = on ? level * (a.preFader.load (std::memory_order_relaxed) ? 1.0f : fader) : 0.0f;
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
    for (auto& ap : aux)
    {
        auto& a = *ap;
        a.chain->process (a.l.data(), a.r.data(), n);
        const float target = a.mute.load (std::memory_order_relaxed) ? 0.0f : dbToGain (a.faderDb.load (std::memory_order_relaxed));
        Ramp g (a.gain, target, n);
        Ramp gr (a.gainRec, print && a.rec.load (std::memory_order_relaxed) ? 1.0f : 0.0f, n);
        for (int i = 0; i < n; ++i)
        {
            const float v = g.next(), vr = gr.next();
            a.l[(size_t) i] *= v;
            a.r[(size_t) i] *= v;
            mainL[(size_t) i] += a.l[(size_t) i];
            mainR[(size_t) i] += a.r[(size_t) i];
            recL[(size_t) i] += a.l[(size_t) i] * vr;
            recR[(size_t) i] += a.r[(size_t) i] * vr;
        }
        a.meter.push (a.l.data(), a.r.data(), n);
    }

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

    // Record bus
    recordChain->process (recL.data(), recR.data(), n);
    recordMeter.push (recL.data(), recR.data(), n);
    recordLimiter.process (recL.data(), recR.data(), n);
    if (block.recordL != nullptr && block.recordR != nullptr)
    {
        std::copy (recL.begin(), recL.begin() + n, block.recordL);
        std::copy (recR.begin(), recR.begin() + n, block.recordR);
    }
}

//==============================================================================
std::unique_ptr<juce::XmlElement> Mixer::saveState() const
{
    auto xml = std::make_unique<juce::XmlElement> ("MIXER");
    xml->setAttribute ("version", 2);
    xml->setAttribute ("monitorDb", (double) monitorDb.load());
    xml->setAttribute ("monitorMute", monitorMute.load());
    xml->setAttribute ("dim", dim.load());
    xml->setAttribute ("mono", mono.load());
    xml->setAttribute ("printFx", printFx.load());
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
    outputUid = xml.getStringAttribute ("output").toStdString();
    recordUid = xml.getStringAttribute ("record").toStdString();
    inputUid = xml.getStringAttribute ("input").toStdString();

    // Build the new channel list without telling anyone, then announce it once.
    auto handler = std::move (onStructureChanged);
    onStructureChanged = nullptr;
    clearChannels();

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
        if (auto* chain = e->getChildByName ("CHAIN"))
            c.chain->restoreState (*chain);
    }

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
