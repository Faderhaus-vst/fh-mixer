#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

/** PB Mixer 2: spektrale Verknüpfungen (offline, STFT 2048, Hop 512, Hann).
      Stimme  Kreuzsynthese: die spektrale Hüllkurve von B (in Bändern) prägt A, A wird dabei geglättet („weiß“)
      Raum    Faltung: A gefaltet mit B als Impulsantwort (eine große FFT, Energie der IR normiert)
      Morph   spektraler Übergang A -> B: Beträge und Phasenrichtung je Bin gemischt */
namespace mixer
{
    struct Spectral
    {
        /** amount 0..1, bands 8..64, smoothing 0..0.95 (zeitliche Glättung der Hüllkurve von B). */
        static juce::AudioBuffer<float> voice (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b,
                                               float amount, int bands, float smoothing, const std::atomic<bool>* cancel);

        /** amount 0..1 (trocken A <-> gefaltet), predelay in Samples, irLength = Anteil von B (0..1). Länge = Länge von A. */
        static juce::AudioBuffer<float> room (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b,
                                              float amount, int predelaySamples, float irLength);

        /** position 0..1 (A -> B), smoothing 0..0.95. */
        static juce::AudioBuffer<float> morph (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b,
                                               float position, float smoothing, const std::atomic<bool>* cancel);
    };
}
