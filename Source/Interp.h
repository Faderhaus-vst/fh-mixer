#pragma once

#include "MixerTypes.h"
#include <atomic>

namespace mixer
{
    //==============================================================================
    /** Übergabe eines unveränderlichen Objekts vom Message-Thread an den Audio-Thread, ohne Sperren.
        Der Audio-Thread meldet mit release (minSeq) die älteste Version, die er noch benutzt; ältere gibt der
        Message-Thread in collect() frei. */
    template <typename T>
    class Handover
    {
    public:
        struct Item { std::shared_ptr<const T> ptr; juce::uint64 seq = 0; };

        ~Handover() { pending.store (nullptr); }

        /** Message-Thread. */
        void publish (std::shared_ptr<const T> p)
        {
            auto item = std::make_unique<Item>();
            item->ptr = std::move (p);
            item->seq = nextSeq++;
            auto* raw = item.get();
            const juce::SpinLock::ScopedLockType sl (ownedLock);
            owned.push_back (std::move (item));
            if (auto* old = pending.exchange (raw))
                owned.erase (std::remove_if (owned.begin(), owned.end(), [old] (auto& i) { return i.get() == old; }), owned.end());
            collectLocked();
        }

        /** Message-Thread: Versionen freigeben, die der Audio-Thread sicher nicht mehr benutzt. */
        void collect()
        {
            const juce::SpinLock::ScopedLockType sl (ownedLock);
            collectLocked();
        }

        /** Audio-Thread: neueste Version holen (oder die bisherige). */
        const Item* acquire() noexcept
        {
            if (auto* n = pending.exchange (nullptr))
                current = n;
            return current;
        }

        /** Audio-Thread: älteste noch benutzte Version. */
        void release (juce::uint64 minSeqInUse) noexcept { acknowledged.store (minSeqInUse); }

        /** Message-Thread: zuletzt veröffentlicht (auch wenn der Audio-Thread es noch nicht geholt hat). */
        std::shared_ptr<const T> latest() const
        {
            const juce::SpinLock::ScopedLockType sl (ownedLock);
            return owned.empty() ? nullptr : owned.back()->ptr;
        }

    private:
        void collectLocked()
        {
            const auto ack = acknowledged.load();
            const auto* waiting = pending.load();
            if (owned.size() <= 1)
                return;
            // das zuletzt veröffentlichte nie freigeben
            for (size_t i = 0; i + 1 < owned.size();)
            {
                if (owned[i]->seq < ack && owned[i].get() != waiting)
                    owned.erase (owned.begin() + (long) i);
                else
                    ++i;
            }
        }

        mutable juce::SpinLock ownedLock;   // nur Message-Thread-Seiten (publish/collect/latest)
        std::vector<std::unique_ptr<Item>> owned;
        std::atomic<Item*> pending { nullptr };
        std::atomic<juce::uint64> acknowledged { 0 };
        juce::uint64 nextSeq = 1;
        Item* current = nullptr;           // nur Audio-Thread
    };

    /** Interpolation (Sinc 8 Punkte, Kaiser-Fenster, 512 Phasen; oder kubisch-hermitesch). */
    struct Interpolator
    {
        static float sinc (const SampleData&, int ch, double pos) noexcept;
        static float hermite (const SampleData&, int ch, double pos) noexcept;
        /** Beide Kanäle in einem Durchgang (Koeffizienten nur einmal, ohne Bereichsprüfung je Sample). */
        static void sincStereo (const SampleData&, double pos, float& l, float& r) noexcept;
        static void hermiteStereo (const SampleData&, double pos, float& l, float& r) noexcept;
    };
}
