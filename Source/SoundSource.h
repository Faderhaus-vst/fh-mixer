#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include "MixerTypes.h"

/** PB Mixer 2: Sound-Dateien als Quellen (Slot A, Slot B) und die Bearbeitung jeder Stufe.

    Eine Stufe (A, B oder Ergebnis) nimmt ein Quell-Sample und macht daraus ein bearbeitetes Sample:
      Ausschnitt (Start/Ende) -> Tonhöhe (Oktave/Cent, per Resampling) -> Pegel/Polarität -> Ein-/Ausblenden.
    Loop-Punkte liegen relativ im Ausschnitt. Wie die Stufe im nächsten Schritt „verbraucht“ wird, bestimmt die
    Abspielart: One-Shot (einmal, dann Stille), Loop (wiederholt mit Crossfade), Ping-Pong (vor und zurück). */
namespace mixer
{
    enum class PlayMode { oneShot = 0, loop = 1, pingPong = 2 };
    inline juce::StringArray playModeNames() { return { "One-Shot", "Loop", "Ping-Pong" }; }

    /** Ein Sample mit Samplerate (Quelle oder Zwischenergebnis). */
    struct Sound
    {
        juce::AudioBuffer<float> audio;   // immer 2 Kanäle
        double sampleRate = 48000.0;
        int length() const { return audio.getNumSamples(); }
        double seconds() const { return audio.getNumSamples() / juce::jmax (1.0, sampleRate); }
        bool empty() const { return audio.getNumSamples() == 0; }
    };
    using SoundPtr = std::shared_ptr<const Sound>;

    /** Einstellungen einer Stufe. Positionen relativ (0..1), damit sie zu jeder Datei passen. */
    struct StageSettings
    {
        double start = 0.0, end = 1.0;            // Ausschnitt der Quelle
        double loopStart = 0.0, loopEnd = 1.0;    // relativ im Ausschnitt
        int octave = 0;                           // -4..4
        double cents = 0.0;                       // -100..100
        PlayMode mode = PlayMode::oneShot;
        float levelDb = 0.0f;
        bool invert = false;
        double fadeInMs = 0.0, fadeOutMs = 0.0, crossfadeMs = 10.0;

        double pitchRatio() const { return std::pow (2.0, octave + cents / 1200.0); }
        bool operator== (const StageSettings& o) const
        {
            return start == o.start && end == o.end && loopStart == o.loopStart && loopEnd == o.loopEnd && octave == o.octave
                && cents == o.cents && mode == o.mode && levelDb == o.levelDb && invert == o.invert && fadeInMs == o.fadeInMs
                && fadeOutMs == o.fadeOutMs && crossfadeMs == o.crossfadeMs;
        }
        bool operator!= (const StageSettings& o) const { return ! (*this == o); }
    };

    /** Bearbeitetes Sample einer Stufe, mit Loop-Punkten in Samples. */
    struct EditedSound
    {
        Sound sound;
        int loopStart = 0, loopEnd = 0;
        PlayMode mode = PlayMode::oneShot;
        bool hasLoop() const { return mode != PlayMode::oneShot && loopEnd > loopStart + 16; }
    };

    struct SoundTools
    {
        /** Sound-Datei laden (WAV, AIFF, FLAC, OGG, MP3), Mono wird Stereo. Höchstens maxSeconds. */
        static std::shared_ptr<Sound> load (const juce::File&, juce::String& error, double maxSeconds = 600.0);
        static bool canLoad (const juce::File&);
        static juce::String fileFilter();

        /** Bearbeiten: Ausschnitt, Tonhöhe (Resampling auf targetRate), Pegel, Polarität, Fades. */
        static EditedSound edit (const Sound& source, const StageSettings&, double targetRate);

        /** Stufe für length Samples „verbrauchen“: One-Shot dann Stille, Loop mit Crossfade, Ping-Pong. */
        static juce::AudioBuffer<float> consume (const EditedSound&, int length, double crossfadeMs);

        /** Hochwertiges Resampling (Sinc, mit Tiefpass beim Herunterrechnen). ratio = Ausgangslänge / Eingangslänge. */
        static juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& in, int numSamples, double ratio);

        /** Grundton per Autokorrelation (Note 0..127), -1 wenn nichts Tonales gefunden. */
        static int detectRootNote (const Sound&);

        //--- Werkzeuge (einmalig) -------------------------------------------------------------
        enum class Tool { removeDc, normalize, reverse, invert, fadeStereo, swapStereo, trimSilence };
        static juce::StringArray toolNames();
        static void apply (Tool, juce::AudioBuffer<float>&);
    };
}
