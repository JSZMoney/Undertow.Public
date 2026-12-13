#include "PluginChain.h"

PluginChain::PluginChain (juce::AudioPluginFormatManager& fm, int numSlots) : formatManager (fm)
{
    for (int i = 0; i < numSlots; ++i)
        slots.push_back (std::make_unique<Slot>());
    midi.ensureSize (2048);
}

PluginChain::~PluginChain()
{
    for (auto& s : slots)
    {
        std::unique_ptr<juce::AudioPluginInstance> old;
        {
            const juce::SpinLock::ScopedLockType sl (lock);
            old = std::move (s->plugin);
        }
    }
}

//==============================================================================
void PluginChain::configure (juce::AudioPluginInstance& p, juce::AudioBuffer<float>& scratch, int& ins, int& outs) const
{
    // Ask for stereo in/out on the main buses, with any side-chain buses off. If the plug-in
    // refuses, keep whatever it wants; process() adapts to odd channel counts.
    auto tryLayout = [&p] (bool disableExtras) {
        auto layout = p.getBusesLayout();
        for (int i = 0; i < layout.inputBuses.size(); ++i)
            layout.inputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo()
                                                        : (disableExtras ? juce::AudioChannelSet::disabled()
                                                                         : layout.inputBuses[i]);
        for (int i = 0; i < layout.outputBuses.size(); ++i)
            layout.outputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo()
                                                         : (disableExtras ? juce::AudioChannelSet::disabled()
                                                                          : layout.outputBuses[i]);
        return p.checkBusesLayoutSupported (layout) && p.setBusesLayout (layout);
    };

    if (! tryLayout (true))
        tryLayout (false);

    p.setNonRealtime (false);
    p.prepareToPlay (sampleRate, blockSize);

    ins = p.getTotalNumInputChannels();
    outs = p.getTotalNumOutputChannels();
    scratch.setSize (juce::jmax (1, ins, outs), blockSize, false, true, false);
}

void PluginChain::prepare (double newSampleRate, int maxBlockSize)
{
    // Audio is stopped (or this chain isn't in the mix yet), so this never waits on audio.
    const juce::SpinLock::ScopedLockType sl (lock);
    sampleRate = newSampleRate;
    blockSize = juce::jmax (16, maxBlockSize);

    for (auto& s : slots)
        if (s->plugin != nullptr)
            configure (*s->plugin, s->scratch, s->ins, s->outs);
}

//==============================================================================
void PluginChain::process (float* left, float* right, int numFrames) noexcept
{
    const juce::SpinLock::ScopedTryLockType tl (lock);
    if (! tl.isLocked())
        return; // a slot is being swapped: pass this block through

    for (int offset = 0; offset < numFrames; offset += blockSize)
    {
        const int n = juce::jmin (blockSize, numFrames - offset);
        float* l = left + offset;
        float* r = right + offset;

        for (auto& sp : slots)
        {
            auto& s = *sp;
            if (s.plugin == nullptr || s.bypassed.load (std::memory_order_relaxed))
                continue;

            const int numCh = s.scratch.getNumChannels();
            if (numCh == 0 || s.scratch.getNumSamples() < n)
                continue;

            // A view of the preallocated scratch: no allocation here.
            juce::AudioBuffer<float> buffer (s.scratch.getArrayOfWritePointers(), numCh, n);
            buffer.clear();

            if (s.ins >= 2)
            {
                buffer.copyFrom (0, 0, l, n);
                buffer.copyFrom (1, 0, r, n);
            }
            else if (s.ins == 1)
            {
                buffer.copyFrom (0, 0, l, n, 0.5f);
                buffer.addFrom (0, 0, r, n, 0.5f);
            }

            midi.clear();
            s.plugin->processBlock (buffer, midi);

            if (s.outs >= 2)
            {
                juce::FloatVectorOperations::copy (l, buffer.getReadPointer (0), n);
                juce::FloatVectorOperations::copy (r, buffer.getReadPointer (1), n);
            }
            else if (s.outs == 1)
            {
                juce::FloatVectorOperations::copy (l, buffer.getReadPointer (0), n);
                juce::FloatVectorOperations::copy (r, buffer.getReadPointer (0), n);
            }
        }
    }
}

//==============================================================================
void PluginChain::loadPlugin (int slot, const juce::PluginDescription& desc, LoadCallback onDone,
                              const juce::MemoryBlock* state)
{
    if (! juce::isPositiveAndBelow (slot, getNumSlots()))
        return;

    auto& s = *slots[(size_t) slot];
    const int token = ++s.loadToken;
    s.loading = true;
    s.pendingDesc = desc;
    s.pendingState = state != nullptr ? *state : juce::MemoryBlock();
    changed (slot);

    juce::WeakReference<PluginChain> weak (this);

    formatManager.createPluginInstanceAsync (desc, sampleRate, blockSize,
        [weak, slot, token, onDone] (std::unique_ptr<juce::AudioPluginInstance> instance, const juce::String& error)
        {
            auto* self = weak.get();
            if (self == nullptr)
                return;

            auto& sl = *self->slots[(size_t) slot];
            if (token != sl.loadToken)
                return; // replaced or removed while loading

            sl.loading = false;

            if (instance == nullptr)
            {
                self->changed (slot);
                if (onDone)
                    onDone (error.isNotEmpty() ? error : juce::String ("The plug-in couldn't be loaded."));
                return;
            }

            if (sl.pendingState.getSize() > 0)
                instance->setStateInformation (sl.pendingState.getData(), (int) sl.pendingState.getSize());
            sl.pendingState.reset();

            juce::AudioBuffer<float> scratch;
            int ins = 0, outs = 0;
            self->configure (*instance, scratch, ins, outs);

            if (self->onSlotAboutToChange)
                self->onSlotAboutToChange (slot);

            std::unique_ptr<juce::AudioPluginInstance> old;
            {
                const juce::SpinLock::ScopedLockType lk (self->lock);
                old = std::move (sl.plugin);
                sl.plugin = std::move (instance);
                std::swap (sl.scratch, scratch);
                sl.ins = ins;
                sl.outs = outs;
            }

            if (old != nullptr)
                old->releaseResources();
            old.reset();

            self->changed (slot);
            if (onDone)
                onDone ({});
        });
}

void PluginChain::removePlugin (int slot)
{
    if (! juce::isPositiveAndBelow (slot, getNumSlots()))
        return;

    auto& s = *slots[(size_t) slot];
    ++s.loadToken;
    s.loading = false;
    s.pendingState.reset();

    if (s.plugin != nullptr)
    {
        if (onSlotAboutToChange)
            onSlotAboutToChange (slot);

        std::unique_ptr<juce::AudioPluginInstance> old;
        {
            const juce::SpinLock::ScopedLockType lk (lock);
            old = std::move (s.plugin);
            s.ins = s.outs = 0;
        }
        old->releaseResources();
    }

    changed (slot);
}

juce::AudioPluginInstance* PluginChain::getPlugin (int slot) const
{
    return juce::isPositiveAndBelow (slot, getNumSlots()) ? slots[(size_t) slot]->plugin.get() : nullptr;
}

bool PluginChain::isLoading (int slot) const
{
    return juce::isPositiveAndBelow (slot, getNumSlots()) && slots[(size_t) slot]->loading;
}

juce::String PluginChain::getSlotName (int slot) const
{
    if (! juce::isPositiveAndBelow (slot, getNumSlots()))
        return {};
    auto& s = *slots[(size_t) slot];
    if (s.loading)
        return s.pendingDesc.name;
    return s.plugin != nullptr ? s.plugin->getName() : juce::String();
}

void PluginChain::setBypassed (int slot, bool b)
{
    if (juce::isPositiveAndBelow (slot, getNumSlots()))
    {
        slots[(size_t) slot]->bypassed = b;
        changed (slot);
    }
}

bool PluginChain::isBypassed (int slot) const
{
    return juce::isPositiveAndBelow (slot, getNumSlots()) && slots[(size_t) slot]->bypassed.load();
}

void PluginChain::changed (int slot)
{
    if (onSlotChanged)
        onSlotChanged (slot);
}

//==============================================================================
std::unique_ptr<juce::XmlElement> PluginChain::saveState (const juce::String& tag) const
{
    auto xml = std::make_unique<juce::XmlElement> (tag);

    for (int i = 0; i < getNumSlots(); ++i)
    {
        auto& s = *slots[(size_t) i];
        if (s.plugin == nullptr && ! s.loading && ! s.bypassed.load())
            continue;

        auto* e = xml->createNewChildElement ("SLOT");
        e->setAttribute ("index", i);
        e->setAttribute ("bypass", s.bypassed.load());

        if (s.plugin != nullptr)
        {
            e->addChildElement (s.plugin->getPluginDescription().createXml().release());
            juce::MemoryBlock mb;
            s.plugin->getStateInformation (mb);
            e->setAttribute ("state", mb.toBase64Encoding());
        }
        else if (s.loading) // still loading: keep what we were asked to load
        {
            e->addChildElement (s.pendingDesc.createXml().release());
            if (s.pendingState.getSize() > 0)
                e->setAttribute ("state", s.pendingState.toBase64Encoding());
        }
    }
    return xml;
}

void PluginChain::restoreState (const juce::XmlElement& xml)
{
    std::vector<bool> seen ((size_t) getNumSlots(), false);

    for (auto* e : xml.getChildWithTagNameIterator ("SLOT"))
    {
        const int i = e->getIntAttribute ("index", -1);
        if (! juce::isPositiveAndBelow (i, getNumSlots()))
            continue;
        seen[(size_t) i] = true;

        setBypassed (i, e->getBoolAttribute ("bypass", false));

        juce::PluginDescription desc;
        if (auto* d = e->getChildByName ("PLUGIN"); d != nullptr && desc.loadFromXml (*d))
        {
            juce::MemoryBlock mb;
            mb.fromBase64Encoding (e->getStringAttribute ("state"));
            loadPlugin (i, desc, {}, &mb);
        }
        else
        {
            removePlugin (i);
        }
    }

    for (int i = 0; i < getNumSlots(); ++i)
        if (! seen[(size_t) i])
        {
            setBypassed (i, false);
            removePlugin (i);
        }
}
