#include "FxChains.h"
#include "PbI18n.h"

using namespace juce;

namespace mixer
{
    namespace
    {

        struct Entry { AudioPluginInstance* plugin = nullptr; int channels = 2; bool monoIn = false, monoOut = false; };

        bool isProcessed (const FxSlot& s)
        {
            if (s.plugin == nullptr) return false;
            return ! s.bypassed.load() || s.plugin->getBypassParameter() != nullptr;
        }

        Entry entryFor (AudioPluginInstance* p)
        {
            Entry e;
            e.plugin = p;
            e.monoIn = p->getMainBusNumInputChannels() == 1;
            e.monoOut = p->getMainBusNumOutputChannels() == 1;
            e.channels = jlimit (2, maxFxChannels, jmax (p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()));
            return e;
        }

        void runEntries (const std::vector<Entry>& entries, AudioBuffer<float>& work, int n, MidiBuffer& midi)
        {
            for (auto& e : entries)
            {
                for (int ch = 2; ch < e.channels; ++ch)
                    work.clear (ch, 0, n);
                if (e.monoIn)
                {
                    work.addFrom (0, 0, work, 1, 0, n);
                    work.applyGain (0, 0, n, 0.5f);
                }
                AudioBuffer<float> view (work.getArrayOfWritePointers(), e.channels, n);
                midi.clear();
                e.plugin->processBlock (view, midi);
                if (e.monoOut)
                    work.copyFrom (1, 0, work, 0, 0, n);
            }
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* d = work.getWritePointer (ch);
                for (int i = 0; i < n; ++i)
                    if (! std::isfinite (d[i])) d[i] = 0.0f;   // ein Plugin mit NaN legt nicht alles lahm
            }
        }
    }

    struct FxChains::Snapshot
    {
        std::array<std::vector<Entry>, numChains> chains;
        std::vector<std::shared_ptr<FxSlot>> keep;
        uint64 seq = 0;
    };

    FxChains::FxChains()
    {
        for (auto& c : changes) c.store (0);
        prepare (48000.0, 512);
    }

    FxChains::~FxChains()
    {
        pending.store (nullptr);
        current = nullptr;
        published.clear();
        for (auto& c : model) c.clear();
    }

    bool FxChains::configure (AudioPluginInstance& p, String& error)
    {
        if (p.getBusCount (true) == 0 || p.getBusCount (false) == 0)
        {
            error = pb::tr ("err.noAudioBus");
            return false;
        }
        const auto original = p.getBusesLayout();
        const auto stereo = AudioChannelSet::stereo(), mono = AudioChannelSet::mono();
        const auto tryLayout = [&] (const AudioChannelSet& in, const AudioChannelSet& out, bool disableAux)
        {
            auto layout = original;
            layout.inputBuses.getReference (0) = in;
            layout.outputBuses.getReference (0) = out;
            if (disableAux)
            {
                for (int i = 1; i < layout.inputBuses.size(); ++i)  layout.inputBuses.getReference (i) = AudioChannelSet::disabled();
                for (int i = 1; i < layout.outputBuses.size(); ++i) layout.outputBuses.getReference (i) = AudioChannelSet::disabled();
            }
            return p.setBusesLayout (layout);
        };
        bool ok = false;
        for (auto [in, out] : { std::pair { stereo, stereo }, std::pair { mono, stereo }, std::pair { mono, mono } })
            for (bool disableAux : { true, false })
                ok = ok || tryLayout (in, out, disableAux);
        if (! ok)
            p.setBusesLayout (original);
        const int mi = p.getMainBusNumInputChannels(), mo = p.getMainBusNumOutputChannels();
        if (mi < 1 || mi > 2 || mo < 1 || mo > 2)
        {
            error = pb::tr ("err.notStereo", mi, mo);
            return false;
        }
        if (p.getTotalNumInputChannels() > maxFxChannels || p.getTotalNumOutputChannels() > maxFxChannels)
        {
            error = pb::tr ("err.tooManyChannels");
            return false;
        }
        return true;
    }

    bool FxChains::prepareSlot (FxSlot& s, String& error)
    {
        if (! configure (*s.plugin, error))
            return false;
        s.plugin->setRateAndBufferSizeDetails (sampleRate.load(), blockSize);
        s.plugin->prepareToPlay (sampleRate.load(), blockSize);
        s.latency = s.plugin->getLatencySamples();
        return true;
    }

    void FxChains::prepare (double sr, int bs)
    {
        const ScopedLock sl (modelLock);
        sampleRate.store (sr);
        blockSize = jmax (16, bs);
        work.setSize (maxFxChannels, blockSize, false, true, false);
        midi.ensureSize (256);
        for (auto& c : model)
            for (auto& s : c)
                if (s->plugin != nullptr)
                {
                    s->plugin->releaseResources();
                    String ignored;
                    prepareSlot (*s, ignored);
                }
    }

    void FxChains::reset()
    {
        const ScopedLock sl (modelLock);
        for (auto& c : model)
            for (auto& s : c)
                if (s->plugin != nullptr)
                    s->plugin->reset();
    }

    void FxChains::process (AudioBuffer<float>& buffer, unsigned mask, AudioPlayHead* playHead)
    {
        audioInside.store (true);
        if (exclusive.load() || mask == 0)
        {
            audioInside.store (false);
            return;
        }
        if (auto* next = pending.exchange (nullptr))
        {
            current = next;
            acknowledged.store (next->seq);
        }
        if (current == nullptr)
        {
            audioInside.store (false);
            return;
        }
        if (playHead != lastPlayHead)
        {
            lastPlayHead = playHead;
            for (auto& c : current->chains)
                for (auto& e : c)
                    e.plugin->setPlayHead (playHead);
        }

        const int total = buffer.getNumSamples();
        for (int start = 0; start < total; start += blockSize)
        {
            const int n = jmin (blockSize, total - start);
            work.copyFrom (0, 0, buffer, 0, start, n);
            work.copyFrom (1, 0, buffer, 1, start, n);
            for (int c = 0; c < numChains; ++c)
                if ((mask & (1u << c)) != 0 && ! current->chains[(size_t) c].empty())
                    runEntries (current->chains[(size_t) c], work, n, midi);
            buffer.copyFrom (0, start, work, 0, 0, n);
            buffer.copyFrom (1, start, work, 1, 0, n);
        }
        audioInside.store (false);
    }

    //==============================================================================
    std::shared_ptr<FxSlot> FxChains::add (int c, std::unique_ptr<AudioPluginInstance> plugin, int index, String& error)
    {
        if (plugin == nullptr || ! isPositiveAndBelow (c, numChains))
        {
            error = pb::tr ("err.noPlugin");
            return {};
        }
        std::shared_ptr<FxSlot> slot;
        {
            const ScopedLock sl (modelLock);
            slot = std::make_shared<FxSlot> (nextId++);
            slot->description = plugin->getPluginDescription();
            slot->plugin = std::move (plugin);
            if (! prepareSlot (*slot, error))
                return {};
            auto& v = model[(size_t) c];
            if (index < 0 || index > (int) v.size()) index = (int) v.size();
            v.insert (v.begin() + index, slot);
        }
        markChanged (c);
        publish();
        return slot;
    }

    std::shared_ptr<FxSlot> FxChains::take (int slotId)
    {
        const ScopedLock sl (modelLock);
        for (int c = 0; c < numChains; ++c)
            for (auto it = model[(size_t) c].begin(); it != model[(size_t) c].end(); ++it)
                if ((*it)->id == slotId)
                {
                    auto s = *it;
                    model[(size_t) c].erase (it);
                    markChanged (c);
                    return s;
                }
        return {};
    }

    void FxChains::remove (int slotId)
    {
        if (find (slotId) == nullptr) return;
        if (onSlotRemoved) onSlotRemoved (slotId);
        take (slotId);
        publish();
    }

    void FxChains::move (int slotId, int c, int index)
    {
        if (! isPositiveAndBelow (c, numChains)) return;
        auto s = take (slotId);
        if (s == nullptr) return;
        {
            const ScopedLock sl (modelLock);
            auto& v = model[(size_t) c];
            index = jlimit (0, (int) v.size(), index < 0 ? (int) v.size() : index);
            v.insert (v.begin() + index, s);
        }
        markChanged (c);
        publish();
    }

    void FxChains::setBypassed (int slotId, bool b)
    {
        auto s = find (slotId);
        if (s == nullptr) return;
        s->bypassed.store (b);
        if (s->plugin != nullptr)
            if (auto* bp = s->plugin->getBypassParameter())
                bp->setValueNotifyingHost (b ? 1.0f : 0.0f);
        markChanged (chainOf (slotId));
        publish();
    }

    void FxChains::clear (int c)
    {
        if (! isPositiveAndBelow (c, numChains)) return;
        std::vector<int> ids;
        {
            const ScopedLock sl (modelLock);
            for (auto& s : model[(size_t) c]) ids.push_back (s->id);
        }
        if (onSlotRemoved)
            for (auto i : ids) onSlotRemoved (i);
        {
            const ScopedLock sl (modelLock);
            model[(size_t) c].clear();
        }
        markChanged (c);
        publish();
    }

    std::vector<std::shared_ptr<FxSlot>> FxChains::chain (int c) const
    {
        const ScopedLock sl (modelLock);
        return isPositiveAndBelow (c, numChains) ? model[(size_t) c] : std::vector<std::shared_ptr<FxSlot>>();
    }

    std::shared_ptr<FxSlot> FxChains::find (int slotId) const
    {
        const ScopedLock sl (modelLock);
        for (auto& c : model)
            for (auto& s : c)
                if (s->id == slotId) return s;
        return {};
    }

    int FxChains::chainOf (int slotId) const
    {
        const ScopedLock sl (modelLock);
        for (int c = 0; c < numChains; ++c)
            for (auto& s : model[(size_t) c])
                if (s->id == slotId) return c;
        return 0;
    }

    bool FxChains::hasActive (int c) const
    {
        const ScopedLock sl (modelLock);
        if (! isPositiveAndBelow (c, numChains)) return false;
        for (auto& s : model[(size_t) c])
            if (isProcessed (*s)) return true;
        return false;
    }

    int FxChains::latency (int c) const
    {
        const ScopedLock sl (modelLock);
        int sum = 0;
        if (isPositiveAndBelow (c, numChains))
            for (auto& s : model[(size_t) c])
                if (isProcessed (*s)) sum += s->latency;
        return sum;
    }

    double FxChains::tailSeconds (int c) const
    {
        const ScopedLock sl (modelLock);
        double t = 0.0;
        if (isPositiveAndBelow (c, numChains))
            for (auto& s : model[(size_t) c])
                if (isProcessed (*s)) t = jmax (t, s->plugin->getTailLengthSeconds());
        return t;
    }

    //==============================================================================
    void FxChains::beginExclusive()
    {
        exclusive.store (true);
        while (audioInside.load())
            Thread::yield();
    }

    void FxChains::endExclusive()
    {
        lastPlayHead = nullptr;
        exclusive.store (false);
    }

    AudioBuffer<float> FxChains::renderThrough (int c, const AudioBuffer<float>& input, double sr, double maxTailSeconds,
                                                const std::atomic<bool>* cancel, std::atomic<float>* progress)
    {
        std::vector<Entry> entries;
        int lat = 0;
        {
            const ScopedLock sl (modelLock);
            if (isPositiveAndBelow (c, numChains))
                for (auto& s : model[(size_t) c])
                    if (isProcessed (*s))
                    {
                        entries.push_back (entryFor (s->plugin.get()));
                        lat += s->latency;
                    }
        }
        const int inLen = input.getNumSamples();
        if (entries.empty())
        {
            AudioBuffer<float> copy (2, jmax (1, inLen));
            for (int ch = 0; ch < 2; ++ch) copy.copyFrom (ch, 0, input, jmin (ch, input.getNumChannels() - 1), 0, inLen);
            return copy;
        }

        for (auto& e : entries)
        {
            e.plugin->setNonRealtime (true);
            e.plugin->setPlayHead (nullptr);
            e.plugin->reset();
        }

        const int block = jmin (512, blockSize);
        const int maxTail = (int) (maxTailSeconds * sr);
        const int capacity = lat + inLen + maxTail;
        AudioBuffer<float> rec (2, capacity);
        rec.clear();
        AudioBuffer<float> w (maxFxChannels, block);
        MidiBuffer m;
        const float silence = Decibels::decibelsToGain (-90.0f);
        const int quietNeeded = (int) (0.3 * sr);
        int t = 0, lastLoud = 0;
        while (t < capacity)
        {
            const int n = jmin (block, capacity - t);
            w.clear();
            for (int ch = 0; ch < 2; ++ch)
                if (t < inLen)
                    w.copyFrom (ch, 0, input, jmin (ch, input.getNumChannels() - 1), t, jmin (n, inLen - t));
            runEntries (entries, w, n, m);
            for (int ch = 0; ch < 2; ++ch)
                rec.copyFrom (ch, t, w, ch, 0, n);
            for (int i = 0; i < n; ++i)
                if (std::abs (w.getSample (0, i)) > silence || std::abs (w.getSample (1, i)) > silence)
                    lastLoud = t + i;
            t += n;
            if (progress != nullptr)
                progress->store (jmin (1.0f, (float) t / (float) jmax (1, lat + inLen + quietNeeded)));
            if (t > lat + inLen && t - lastLoud > quietNeeded)
                break;
            if (cancel != nullptr && cancel->load())
                break;
        }
        for (auto& e : entries)
        {
            e.plugin->setNonRealtime (false);
            e.plugin->reset();
        }

        const int outLen = jmax (inLen, jmin (t, lastLoud + 1 + (int) (0.01 * sr)) - lat);
        AudioBuffer<float> out (2, jmax (1, outLen));
        out.clear();
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, 0, rec, ch, lat, jmin (outLen, capacity - lat));
        return out;
    }

    //==============================================================================
    void FxChains::publish()
    {
        auto snap = std::make_unique<Snapshot>();
        snap->seq = nextSeq++;
        {
            const ScopedLock sl (modelLock);
            for (int c = 0; c < numChains; ++c)
                for (auto& s : model[(size_t) c])
                {
                    snap->keep.push_back (s);
                    if (isProcessed (*s))
                        snap->chains[(size_t) c].push_back (entryFor (s->plugin.get()));
                }
        }
        lastPlayHead = nullptr;
        auto* raw = snap.get();
        published.push_back (std::move (snap));
        if (auto* old = pending.exchange (raw))
            published.erase (std::remove_if (published.begin(), published.end(), [old] (auto& p) { return p.get() == old; }), published.end());
        collectGarbage();
        sendChangeMessage();
    }

    void FxChains::collectGarbage()
    {
        const auto ack = acknowledged.load();
        const auto* waiting = pending.load();
        published.erase (std::remove_if (published.begin(), published.end(),
                                         [ack, waiting] (auto& p) { return p->seq < ack && p.get() != waiting; }),
                         published.end());
    }

    bool FxChains::poll()
    {
        bool changed = false;
        {
            const ScopedLock sl (modelLock);
            for (auto& c : model)
                for (auto& s : c)
                    if (s->plugin != nullptr)
                    {
                        const int l = s->plugin->getLatencySamples();
                        if (l != s->latency) { s->latency = l; changed = true; }
                    }
        }
        if (changed) publish();
        else collectGarbage();
        return changed;
    }

    std::unique_ptr<XmlElement> FxChains::saveState() const
    {
        auto xml = std::make_unique<XmlElement> ("FXCHAINS");
        const ScopedLock sl (modelLock);
        for (int c = 0; c < numChains; ++c)
        {
            auto* cx = xml->createNewChildElement ("CHAIN");
            cx->setAttribute ("index", c);
            for (auto& s : model[(size_t) c])
            {
                auto* sx = cx->createNewChildElement ("SLOT");
                sx->setAttribute ("bypass", s->bypassed.load());
                sx->addChildElement (s->description.createXml().release());
                MemoryBlock state;
                if (s->plugin != nullptr) s->plugin->getStateInformation (state);
                else state = s->storedState;
                sx->createNewChildElement ("STATE")->addTextElement (state.toBase64Encoding());
            }
        }
        return xml;
    }

    void FxChains::restoreState (const XmlElement& xml, const Factory& factory)
    {
        for (int c = 0; c < numChains; ++c) clear (c);
        for (auto* cx : xml.getChildWithTagNameIterator ("CHAIN"))
        {
            const int c = cx->getIntAttribute ("index", -1);
            if (! isPositiveAndBelow (c, numChains)) continue;
            for (auto* sx : cx->getChildWithTagNameIterator ("SLOT"))
            {
                PluginDescription desc;
                if (auto* d = sx->getChildByName ("PLUGIN")) desc.loadFromXml (*d);
                MemoryBlock state;
                if (auto* st = sx->getChildByName ("STATE")) state.fromBase64Encoding (st->getAllSubText().trim());
                String error;
                std::shared_ptr<FxSlot> slot;
                if (factory != nullptr && desc.fileOrIdentifier.isNotEmpty())
                    if (auto inst = factory (desc, sampleRate.load(), blockSize, error))
                    {
                        if (state.getSize() > 0) inst->setStateInformation (state.getData(), (int) state.getSize());
                        slot = add (c, std::move (inst), -1, error);
                    }
                if (slot == nullptr)
                {
                    const ScopedLock sl (modelLock);
                    slot = std::make_shared<FxSlot> (nextId++);
                    slot->description = desc;
                    slot->storedState = state;
                    slot->problem = error.isNotEmpty() ? error : pb::tr ("err.pluginMissing");
                    model[(size_t) c].push_back (slot);
                }
                slot->bypassed.store (sx->getBoolAttribute ("bypass"));
                if (slot->plugin != nullptr && slot->bypassed.load())
                    if (auto* bp = slot->plugin->getBypassParameter()) bp->setValueNotifyingHost (1.0f);
            }
        }
        publish();
    }
}
