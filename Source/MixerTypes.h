#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

/** PB Mixer: gemeinsame Typen (ohne Plugin-Formate und ohne Editor, damit der Test sie direkt prüfen kann).

    Begriffe:
      Lane   = Slot A oder B: ein Instrument und seine Effektkette.
      Zone   = ein gebackenes Sample: eine Note x eine Velocity-Stufe x eine Round-Robin-Variante.
      Bake   = alle Zonen einer Lane (ZoneSet), dazu Raster, Tempo und Samplerate.
      Mix    = das, was gespielt wird: A allein, oder A und B kombiniert (add, sub, ring). */
namespace mixer
{
    inline juce::String de (const char* utf8) { return juce::String::fromUTF8 (utf8); }

    constexpr int numLanes = 2;
    constexpr int maxLayers = 4;
    constexpr int maxVariants = 4;

    enum class Raster { everyNote = 0, everyThird = 1, everyOctave = 2 };
    enum class CombineMode { onlyA = 0, add = 1, subtract = 2, ring = 3 };


    /** Notenname wie in FL Studio (C5 = 60). */
    inline juce::String noteName (int note)
    {
        static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return juce::String (names[((note % 12) + 12) % 12]) + juce::String (note / 12);
    }

    /** Einstellungen, mit denen gebacken wird. */
    struct BakeSettings
    {
        Raster raster = Raster::everyNote;
        int layers = 2;               // Velocity-Stufen 1..4
        int lowNote = 21, highNote = 108;
        double holdSeconds = 2.0;     // gehaltene Zeit (Notenlänge)
        double tailSeconds = 4.0;     // Ausklang nach Note-Off, höchstens
        int variants = 1;             // Round-Robin 1..4
        bool freshState = false;      // je Zone den Plugin-Zustand zurückschreiben
        bool realtime = false;        // in Echtzeit-Tempo backen (für Plugins, die offline anders klingen)
        int transpose = 0;            // Halbtöne, mit denen die Lane ihr Instrument anspricht

        /** Stützpunkte (Grundnoten) des Rasters im Bereich. Bei jeder 3. Note: C, D#, F#, A; bei jeder Oktave: F#. */
        std::vector<int> rootNotes() const
        {
            std::vector<int> notes;
            const int lo = juce::jlimit (0, 127, juce::jmin (lowNote, highNote));
            const int hi = juce::jlimit (0, 127, juce::jmax (lowNote, highNote));
            for (int n = lo; n <= hi; ++n)
            {
                const int pc = n % 12;
                if (raster == Raster::everyNote
                    || (raster == Raster::everyThird && pc % 3 == 0)
                    || (raster == Raster::everyOctave && pc == 6))
                    notes.push_back (n);
            }
            // Bereich ohne passenden Stützpunkt (z.B. kleiner Bereich bei Oktav-Raster): die Mitte nehmen
            if (notes.empty())
                notes.push_back ((lo + hi) / 2);
            return notes;
        }

        /** Velocity der Stufen, gleichmäßig verteilt: 2 Stufen = 64 und 127. */
        std::vector<int> layerVelocities() const
        {
            std::vector<int> v;
            const int k = juce::jlimit (1, maxLayers, layers);
            for (int i = 0; i < k; ++i)
                v.push_back (juce::jlimit (1, 127, juce::roundToInt (127.0 * (i + 1) / k)));
            return v;
        }

        int numZones() const { return (int) rootNotes().size() * juce::jlimit (1, maxLayers, layers) * juce::jlimit (1, maxVariants, variants); }
    };

    //==============================================================================
    /** Audio einer Zone, planar, 24 bit gepackt (3 Byte je Sample) - spart 25 % gegenüber float im RAM. */
    class SampleData
    {
    public:
        SampleData() = default;

        void setFrom (const juce::AudioBuffer<float>& source, int numSamples)
        {
            length = juce::jmax (0, numSamples);
            channels = juce::jlimit (1, 2, source.getNumChannels());
            for (int ch = 0; ch < 2; ++ch)
            {
                auto& b = bytes[(size_t) ch];
                if (ch >= channels) { b.clear(); continue; }
                b.assign ((size_t) length * 3 + 1, 0);   // +1: decode liest 4 Byte am Stück
                const float* s = source.getReadPointer (ch);
                for (int i = 0; i < length; ++i)
                {
                    const float x = juce::jlimit (-1.0f, 1.0f - 1.0f / 8388608.0f, std::isfinite (s[i]) ? s[i] : 0.0f);
                    const int v = (int) std::lrint (x * 8388608.0f);
                    auto* p = b.data() + (size_t) i * 3;
                    p[0] = (juce::uint8) (v & 0xff);
                    p[1] = (juce::uint8) ((v >> 8) & 0xff);
                    p[2] = (juce::uint8) ((v >> 16) & 0xff);
                }
            }
        }

        int getLength() const noexcept   { return length; }
        int getChannels() const noexcept { return channels; }

        /** Sample lesen; außerhalb des Bereichs 0. Mono-Daten liefern auf Kanal 1 denselben Wert. */
        inline float get (int ch, int i) const noexcept
        {
            if ((unsigned) i >= (unsigned) length)
                return 0.0f;
            return decode (bytes[(size_t) (ch < channels ? ch : 0)].data() + (size_t) i * 3);
        }

        void copyTo (juce::AudioBuffer<float>& dest) const
        {
            dest.setSize (2, juce::jmax (1, length), false, false, true);
            dest.clear();
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* d = dest.getWritePointer (ch);
                for (int i = 0; i < length; ++i)
                    d[i] = get (ch, i);
            }
        }

        size_t bytesUsed() const { return (bytes[0].empty() ? 0 : bytes[0].size() - 1) + (bytes[1].empty() ? 0 : bytes[1].size() - 1); }

        /** Rohdaten eines Kanals (3 Byte je Sample, little endian); Mono liefert auf Kanal 1 Kanal 0. */
        const juce::uint8* raw (int ch) const noexcept { return bytes[(size_t) (ch < channels ? ch : 0)].data(); }

        static inline float decode (const juce::uint8* p) noexcept
        {
            juce::uint32 v;
            std::memcpy (&v, p, 4);   // ein Zugriff statt drei (Puffer hat 1 Byte Reserve am Ende)
            return (float) ((int) (v << 8) >> 8) * (1.0f / 8388608.0f);
        }

    private:
        std::array<std::vector<juce::uint8>, 2> bytes;
        int length = 0, channels = 0;
    };

    //==============================================================================
    /** Eine gebackene Zone. Aufbau der Daten:
          [0, releaseStart)          Hauptteil (Anschlag + Sustain), mit Loop [loopStart, loopEnd) darin
          [releaseStart, length)     Release-Teil (Ausklang nach Note-Off)
        One-Shot: Klang ist vor dem Note-Off verklungen - kein Loop, kein Release, wird ganz abgespielt. */
    struct Zone
    {
        int rootNote = 60;
        int layer = 0, variant = 0;
        int velocity = 127;
        int releaseStart = 0;
        int loopStart = 0, loopEnd = 0;     // loopEnd <= loopStart: kein Loop
        bool oneShot = false;
        SampleData data;

        /** RMS-Hüllkurve in Schritten von rmsStep Samples (für den Pegelabgleich beim Release-Übergang). */
        std::vector<float> rms;
        int rmsStep = 480;

        bool hasLoop() const noexcept { return loopEnd > loopStart + 16; }
        float rmsAt (int sample) const noexcept
        {
            if (rms.empty()) return 0.0f;
            return rms[(size_t) juce::jlimit (0, (int) rms.size() - 1, sample / juce::jmax (1, rmsStep))];
        }

        void computeRms (double sampleRate)
        {
            rmsStep = juce::jmax (16, juce::roundToInt (sampleRate * 0.01));
            const int n = data.getLength();
            rms.assign ((size_t) (n / rmsStep + 1), 0.0f);
            for (size_t k = 0; k < rms.size(); ++k)
            {
                double sum = 0.0;
                int count = 0;
                const int a = (int) k * rmsStep, b = juce::jmin (n, a + rmsStep);
                for (int i = a; i < b; ++i)
                {
                    const float l = data.get (0, i), r = data.get (1, i);
                    sum += 0.5 * (l * l + r * r);
                    ++count;
                }
                rms[k] = count > 0 ? (float) std::sqrt (sum / count) : 0.0f;
            }
        }
    };

    /** Alle Zonen einer Lane (oder der Mix). Unveränderlich, sobald sie veröffentlicht sind. */
    struct ZoneSet
    {
        double sampleRate = 48000.0;
        double tempo = 120.0;
        int timeSigNum = 4, timeSigDen = 4;
        BakeSettings settings;
        std::vector<int> roots;              // sortiert
        std::vector<int> velocities;         // je Stufe
        int variants = 1;
        std::vector<Zone> zones;             // Index = (rootIndex * layers + layer) * variants + variant

        int layers() const { return (int) velocities.size(); }

        const Zone* find (int rootIndex, int layer, int variant) const
        {
            const int idx = (rootIndex * layers() + layer) * variants + variant;
            return juce::isPositiveAndBelow (idx, (int) zones.size()) ? &zones[(size_t) idx] : nullptr;
        }

        /** Nächster Stützpunkt zu einer Note (bei Gleichstand der tiefere: dann wird nach oben transponiert). */
        int nearestRoot (int note) const
        {
            int best = 0, bestDist = 1000;
            for (int i = 0; i < (int) roots.size(); ++i)
            {
                const int d = std::abs (roots[(size_t) i] - note);
                if (d < bestDist) { best = i; bestDist = d; }
            }
            return best;
        }

        size_t bytesUsed() const
        {
            size_t sum = 0;
            for (auto& z : zones) sum += z.data.bytesUsed();
            return sum;
        }

        double longestReleaseSeconds() const
        {
            int longest = 0;
            for (auto& z : zones)
                longest = juce::jmax (longest, z.oneShot ? z.data.getLength() : z.data.getLength() - z.releaseStart);
            return longest / juce::jmax (1.0, sampleRate);
        }
    };

    using ZoneSetPtr = std::shared_ptr<const ZoneSet>;

    /** Einstellungen für die Kombination von A und B (und Pegel/Panorama der Lanes). */
    struct MixSettings
    {
        CombineMode mode = CombineMode::onlyA;
        float balance = 0.0f;        // -1 (nur A) .. +1 (nur B); bei Ring: -1 = A, 0 = A x B, +1 = B
        int offsetB = 0;             // Samples, positiv = B später
        bool polarityB = false;
        std::array<float, numLanes> gain { 1.0f, 1.0f };
        std::array<float, numLanes> pan { 0.0f, 0.0f };   // -1..1 (Balance)

        bool operator== (const MixSettings& o) const
        {
            return mode == o.mode && balance == o.balance && offsetB == o.offsetB && polarityB == o.polarityB
                && gain == o.gain && pan == o.pan;
        }
        bool operator!= (const MixSettings& o) const { return ! (*this == o); }

        /** Gleiche Leistung: in der Mitte beide 1, ganz links A = sqrt(2), B = 0. */
        void balanceGains (float& gA, float& gB) const
        {
            const float t = (juce::jlimit (-1.0f, 1.0f, balance) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
            gA = std::cos (t) * juce::MathConstants<float>::sqrt2;
            gB = std::sin (t) * juce::MathConstants<float>::sqrt2;
        }
    };

    /** Panorama als Balance: Mitte = beide Seiten unverändert. */
    inline void panGains (float pan, float& l, float& r)
    {
        const float p = juce::jlimit (-1.0f, 1.0f, pan);
        l = p > 0.0f ? 1.0f - p : 1.0f;
        r = p < 0.0f ? 1.0f + p : 1.0f;
    }
}
