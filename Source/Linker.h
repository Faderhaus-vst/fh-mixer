#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

/** PB Mixer 2: A und B verknüpfen (offline). Beide Eingänge haben dieselbe Länge und Samplerate.
    Jede Art liefert ein „nasses“ Signal; Mix blendet zwischen A (trocken) und diesem Signal:
        out = (1 - mix) * a + mix * nass
    Stärke bedeutet je Art etwas anderes (siehe KONZEPT.md §3). */
namespace mixer
{
    enum class LinkMode { mix = 0, difference, ring, amplitude, phase, envelope, voice, room, morph };

    struct LinkSettings
    {
        LinkMode mode = LinkMode::mix;
        float amount = 1.0f;     // Stärke 0..1
        float wet = 1.0f;        // Mix 0..1
        int offsetB = 0;         // Samples, positiv = B später
        float param1 = 0.0f, param2 = 0.0f;   // je Art (siehe paramNames)
    };

    struct Linker
    {
        static juce::StringArray modeNames();
        /** Namen und Bereiche der zwei Zusatzregler je Art (leer = ungenutzt). */
        static juce::StringArray paramNames (LinkMode);

        static juce::AudioBuffer<float> link (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, double sampleRate,
                                              const LinkSettings&, const std::atomic<bool>* cancel = nullptr);

        /** Versatz für B (Samples), bei dem A und B am besten übereinanderliegen (Kreuzkorrelation über +-20 ms). */
        static int align (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, double sampleRate);
    };
}
