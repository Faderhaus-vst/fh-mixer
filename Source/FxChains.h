#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

/** PB Mixer 2: eine VST-Effektkette je Stufe (A, B, Ergebnis). Abgeleitet von der Engine aus PB Split:
    Snapshots mit sperrfreier Übergabe an den Audio-Thread, Platzhalter für fehlende Plugins, Speichern/Laden.

      - live:     process() schickt den Ausgang des Samplers durch die gewählten Ketten (Vorschau)
      - gebacken: renderThrough() rechnet ein Sample offline durch eine Kette (mit Ausklang, Latenz abgeschnitten).
                  Das darf nur zwischen beginExclusive() und endExclusive() passieren; process() fasst dann
                  keine Plugins an. */
namespace mixer
{
    constexpr int numChains = 3;
    constexpr int maxFxChannels = 8;

    class FxSlot
    {
    public:
        explicit FxSlot (int slotId) : id (slotId) {}
        const int id;
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::PluginDescription description;
        juce::MemoryBlock storedState;   // Platzhalter: Zustand unverändert weitergeben
        juce::String problem;
        std::atomic<bool> bypassed { false };
        int latency = 0;
        bool isMissing() const { return plugin == nullptr; }
        juce::String getName() const { return description.name.isNotEmpty() ? description.name : juce::String ("Plugin"); }
    };

    class FxChains : public juce::ChangeBroadcaster
    {
    public:
        using Factory = std::function<std::unique_ptr<juce::AudioPluginInstance> (const juce::PluginDescription&, double, int, juce::String&)>;

        FxChains();
        ~FxChains() override;

        void prepare (double sampleRate, int maxBlockSize);
        void reset();

        /** Audio-Thread: Ketten mit gesetztem Bit (1 << chain) der Reihe nach auf buffer (2 Kanäle) anwenden. */
        void process (juce::AudioBuffer<float>&, unsigned chainMask, juce::AudioPlayHead*);

        //--- Modell (Message-Thread) ------------------------------------------------------
        std::shared_ptr<FxSlot> add (int chain, std::unique_ptr<juce::AudioPluginInstance>, int index, juce::String& error);
        void remove (int slotId);
        void move (int slotId, int chain, int index);
        void setBypassed (int slotId, bool);
        void clear (int chain);
        std::vector<std::shared_ptr<FxSlot>> chain (int chain) const;
        std::shared_ptr<FxSlot> find (int slotId) const;
        int chainOf (int slotId) const;
        bool hasActive (int chain) const;          // mindestens ein geladenes, nicht umgangenes Plugin
        int latency (int chain) const;
        double tailSeconds (int chain) const;
        int changeCount (int chain) const          { return changes[(size_t) juce::jlimit (0, numChains - 1, chain)].load(); }
        void markChanged (int chain)               { ++changes[(size_t) juce::jlimit (0, numChains - 1, chain)]; }

        //--- Backen ------------------------------------------------------------------------
        void beginExclusive();
        void endExclusive();
        bool isExclusive() const { return exclusive.load(); }

        /** Offline durch die Kette (Exklusiv nötig). Ausklang bis zur Stille (höchstens maxTailSeconds),
            die gemeldete Latenz wird vorn abgeschnitten. */
        juce::AudioBuffer<float> renderThrough (int chain, const juce::AudioBuffer<float>& input, double sampleRate,
                                                double maxTailSeconds, const std::atomic<bool>* cancel,
                                                std::atomic<float>* progress = nullptr);   // 0..1 über Eingang, Latenz und Ausklang-Prüfung

        //--- Zustand -----------------------------------------------------------------------
        std::unique_ptr<juce::XmlElement> saveState() const;
        void restoreState (const juce::XmlElement&, const Factory&);
        bool poll();   // Latenzen prüfen, alte Snapshots freigeben

        std::function<void (int slotId)> onSlotRemoved;
        static bool configure (juce::AudioPluginInstance&, juce::String& error);

    private:
        struct Snapshot;
        void publish();
        void collectGarbage();
        std::shared_ptr<FxSlot> take (int slotId);
        bool prepareSlot (FxSlot&, juce::String& error);

        mutable juce::CriticalSection modelLock;
        std::array<std::vector<std::shared_ptr<FxSlot>>, numChains> model;
        int nextId = 1;
        std::vector<std::unique_ptr<Snapshot>> published;
        std::atomic<Snapshot*> pending { nullptr };
        std::atomic<juce::uint64> acknowledged { 0 };
        juce::uint64 nextSeq = 1;
        Snapshot* current = nullptr;
        std::atomic<bool> exclusive { false }, audioInside { false };
        std::atomic<double> sampleRate { 48000.0 };
        int blockSize = 512;
        juce::AudioBuffer<float> work;
        juce::MidiBuffer midi;
        juce::AudioPlayHead* lastPlayHead = nullptr;
        std::array<std::atomic<int>, numChains> changes {};
    };
}
