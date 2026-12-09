#pragma once

#include "Interp.h"
#include "SoundSource.h"

namespace mixer
{
    /** Das, was der Sampler-Kanal spielt: ein Sample mit Grundton (PB Mixer 2: „wie ein Audiofile“). */
    struct PlaySample
    {
        SampleData data;                 // 24 bit gepackt
        double sampleRate = 48000.0;
        int rootNote = 60;
        double fineCents = 0.0;
        int loopStart = 0, loopEnd = 0;
        PlayMode mode = PlayMode::oneShot;

        bool hasLoop() const { return mode != PlayMode::oneShot && loopEnd > loopStart + 16; }
        static std::shared_ptr<PlaySample> from (const EditedSound&, int rootNote, double fineCents);
    };
    using PlaySamplePtr = std::shared_ptr<const PlaySample>;

    //==============================================================================
    /** Hüllkurve: Verzögerung, Attack, Hold, Decay, Sustain, Release, Spannung je Segment (-1..1). */
    struct EnvParams
    {
        float delay = 0.0f, attack = 0.002f, hold = 0.0f, decay = 0.3f, sustain = 1.0f, release = 0.08f;   // Sekunden, sustain 0..1
        float tensionA = 0.0f, tensionD = 0.0f, tensionR = 0.0f;
    };

    class Envelope
    {
    public:
        void start (const EnvParams&, double sampleRate);
        void noteOff();
        float next() noexcept;
        bool done() const noexcept { return stage == Stage::off; }
        bool releasing() const noexcept { return stage == Stage::release; }
        float value() const noexcept { return level; }

        /** Segmentform mit Spannung: x 0..1 -> 0..1 (t > 0 = schneller Beginn, t < 0 = langsamer Beginn). */
        static float shape (float x, float tension) noexcept;

    private:
        enum class Stage { off, delay, attack, hold, decay, sustain, release };
        void enter (Stage);
        EnvParams p;
        double sr = 48000.0;
        Stage stage = Stage::off;
        int pos = 0, len = 0;
        float level = 0.0f, from = 0.0f;
    };

    //==============================================================================
    /** LFO je Stimme (startet mit dem Note-On). */
    enum class LfoShape { sine = 0, triangle = 1, square = 2, custom = 3 };

    /** Eigene LFO-Form: Punkte (x 0..1 aufsteigend, y -1..1), je Punkt die Spannung des Abschnitts bis zum nächsten
        (-1..1, wie bei den Hüllkurven). Erster Punkt bei x = 0, letzter bei x = 1. */
    struct LfoPoint { float x = 0.0f, y = 0.0f, tension = 0.0f; };
    using LfoCurve = std::vector<LfoPoint>;
    constexpr int lfoTableSize = 256;
    using LfoTable = std::array<float, lfoTableSize + 1>;   // ein Zyklus, letzter Wert = erster (Wiederholung)

    struct LfoShapes
    {
        static constexpr int maxPoints = 32;
        /** Wert der Kurve an Phase x (0..1). */
        static float evaluate (const LfoCurve&, float x) noexcept;
        static LfoTable table (const LfoCurve&);
        /** Vorlage aus einer festen Form (zum Weiterbearbeiten). */
        static LfoCurve fromShape (LfoShape);
        /** Punkte aufräumen: sortiert, Grenzen, Anfang/Ende bei 0 und 1, höchstens maxPoints. */
        static LfoCurve sanitize (LfoCurve);
        static juce::String toString (const LfoCurve&);
        static LfoCurve fromString (const juce::String&);
    };

    struct LfoParams
    {
        LfoShape shape = LfoShape::sine;
        const LfoTable* table = nullptr;          // bei LfoShape::custom; gehört dem Processor (Doppelpuffer), nie freigegeben
        float delay = 0.0f, attack = 0.0f;   // Sekunden
        float rateHz = 2.0f;                 // frei
        float beats = 1.0f;                  // synchron: Länge einer Periode in Vierteln
        bool sync = false;
        float depth = 1.0f;                  // 0..1
    };

    enum class FilterType { off = 0, lp12, lp24, hp12, hp24, bandpass, notch };
    struct FilterParams
    {
        FilterType type = FilterType::off;
        float cutoff = 20000.0f;             // Hz
        float resonance = 0.0f;              // 0..1
        float keyTrack = 0.0f;               // 0..1 (1 = Cutoff folgt der Taste voll)
        float drive = 0.0f;                  // 0..1
    };

    /** Modulation: Quelle -> Ziel mit Stärke -1..1. */
    enum class ModSource { env1 = 0, env2, env3, lfo1, lfo2, lfo3, velocity, key, count };
    enum class ModTarget { volume = 0, pan, pitch, cutoff, resonance, drive, count };
    constexpr int maxModSlots = 16;
    struct ModSlot { int source = -1, target = -1; float amount = 0.0f; };
    juce::StringArray modSourceNames();
    juce::StringArray modTargetNames();

    struct SamplerSettings
    {
        int polyphony = 32;
        float bendRange = 2.0f;          // Halbtöne
        bool keyTrack = true;            // Tonhöhe folgt der Taste
        float velocitySens = 0.7f;       // 0 = immer voll, 1 = Velocity ganz
        float gain = 1.0f;
        float panL = 1.0f, panR = 1.0f;
        float pan = 0.0f;                // -1..1 (für Modulation)
        float pitchCents = 0.0f;         // Kanal-Tonhöhe
        bool eco = false;
        float glideMs = 0.0f;            // Portamento
        float declickMs = 3.0f;          // kurze Blenden an Start, Ende, Note-Off und Stimmenwechsel; 0 = aus
        bool mono = false;               // eine Stimme, gehaltene Tasten als Stapel (letzte Taste gewinnt)
        bool legato = false;             // mono: überlappende Noten starten Hüllkurven und Sample nicht neu
        bool gate = false;               // klingt nur, solange die Taste gehalten wird: Note-Off bricht ab (Declick-Blende)
        double bpm = 120.0;
        std::array<EnvParams, 3> env;    // env[0] = Lautstärke
        std::array<bool, 3> envSync { false, false, false };   // Zeiten in Vierteln statt Sekunden
        std::array<LfoParams, 3> lfo;
        FilterParams filter;
        std::array<ModSlot, maxModSlots> mods;
        EnvParams& amp = env[0];

        SamplerSettings() = default;
        SamplerSettings (const SamplerSettings& o) { *this = o; }
        SamplerSettings& operator= (const SamplerSettings& o)
        {
            polyphony = o.polyphony; bendRange = o.bendRange; keyTrack = o.keyTrack; velocitySens = o.velocitySens; gain = o.gain;
            panL = o.panL; panR = o.panR; pan = o.pan; pitchCents = o.pitchCents; eco = o.eco; glideMs = o.glideMs; bpm = o.bpm;
            mono = o.mono; legato = o.legato; gate = o.gate; declickMs = o.declickMs;
            env = o.env; envSync = o.envSync; lfo = o.lfo; filter = o.filter; mods = o.mods;
            return *this;
        }
    };

    /** Zustandsvariables Filter (TPT/SVF), 12 oder 24 dB, je Kanal. */
    struct VoiceFilter
    {
        float ic1[2][2] {}, ic2[2][2] {};   // [Stufe][Kanal]
        float g = 0.0f, k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
        void set (float cutoffHz, float resonance, double sampleRate) noexcept;
        float process (float x, int ch, FilterType) noexcept;
        void reset() noexcept { std::memset (ic1, 0, sizeof (ic1)); std::memset (ic2, 0, sizeof (ic2)); }
    };

    /** Spielt ein PlaySample über die Tastatur: Stimmen, One-Shot/Loop/Ping-Pong, drei Hüllkurven, drei LFOs,
        Filter, Glide, Pitchbend, Sustain-Pedal, Modulationsmatrix. Latenz 0. Audio-Thread alloziert nichts. */
    class Sampler
    {
    public:
        static constexpr int maxVoices = 64;

        void prepare (double sampleRate, int maxBlockSize);
        void setSample (PlaySamplePtr);
        PlaySamplePtr sample() const { return handover.latest(); }
        void collectGarbage() { handover.collect(); }

        /** Ersetzt den Inhalt von out[start, start+n). MIDI-Positionen absolut im Puffer. */
        void render (juce::AudioBuffer<float>& out, int start, int numSamples, const juce::MidiBuffer&, const SamplerSettings&);
        void allNotesOff (bool immediately);
        int activeVoices() const noexcept { return numActive.load(); }

        /** Letzter Wert einer Quelle der jüngsten Stimme (für die Anzeige). */
        float lastModValue (ModSource s) const noexcept { return display[(size_t) s].load(); }

    private:
        struct Voice
        {
            bool active = false, keyDown = false, sustained = false, killing = false, gateKill = false;
            int note = -1, channel = 1, velocity = 100;
            double pos = 0.0;
            int dir = 1;
            float velGain = 1.0f, killGain = 1.0f;
            float glideFrom = 0.0f;              // Halbtöne relativ zur Note am Anfang
            int glideLeft = 0, glideTotal = 0;
            int fadeInLeft = 0, fadeInTotal = 0; // Declick am Start
            float lastGain = -1.0f, lastPanL = 1.0f, lastPanR = 1.0f;   // Rampe der Steuerwerte (keine Stufen alle 16 Samples)
            juce::uint64 age = 0, seq = 0;
            const PlaySample* sample = nullptr;
            std::array<Envelope, 3> env;
            std::array<double, 3> lfoPhase {};
            int lfoAge = 0;
            VoiceFilter filter;
            Envelope& amp() { return env[0]; }
        };

        void noteOn (int channel, int note, int velocity, const SamplerSettings&, const PlaySample&, juce::uint64 seq);
        void startVoice (int channel, int note, int velocity, const SamplerSettings&, const PlaySample&, juce::uint64 seq);
        void noteOff (int channel, int note, const SamplerSettings&, const PlaySample*, juce::uint64 seq);
        Voice* monoVoice();
        void legatoTo (Voice&, int note, const SamplerSettings&);
        void removeHeld (int note);
        void release (Voice&, const SamplerSettings&);
        void gateOff (Voice&);
        void renderVoice (Voice&, float* l, float* r, int n, const SamplerSettings&);
        static EnvParams synced (const EnvParams&, bool sync, double bpm);

        Handover<PlaySample> handover;
        double sampleRate = 48000.0;
        std::array<Voice, maxVoices + 8> voices;
        juce::uint64 ageCounter = 1;
        float bend = 0.0f;
        bool pedal = false;
        bool gate = false;                // Stand von SamplerSettings::gate beim letzten render
        int lastNote = -1;
        std::array<int, 32> held {};      // mono: gehaltene Tasten, älteste zuerst
        int numHeld = 0;
        std::atomic<int> numActive { 0 };
        std::array<std::atomic<float>, (size_t) ModSource::count> display {};
    };
}
