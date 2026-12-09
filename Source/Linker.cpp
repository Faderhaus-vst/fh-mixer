#include "Linker.h"
#include <juce_dsp/juce_dsp.h>
#include "Spectral.h"

using namespace juce;

namespace mixer
{
    namespace
    {

        AudioBuffer<float> shifted (const AudioBuffer<float>& b, int offset, int len)
        {
            AudioBuffer<float> out (2, len);
            out.clear();
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto* s = b.getReadPointer (jmin (ch, b.getNumChannels() - 1));
                auto* d = out.getWritePointer (ch);
                for (int i = 0; i < len; ++i)
                {
                    const int j = i - offset;
                    if (j >= 0 && j < b.getNumSamples()) d[i] = s[j];
                }
            }
            return out;
        }

        double rmsOf (const AudioBuffer<float>& b)
        {
            double s = 0.0;
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
                for (int i = 0; i < b.getNumSamples(); ++i)
                    s += (double) b.getSample (ch, i) * b.getSample (ch, i);
            return std::sqrt (s / jmax (1, b.getNumSamples() * b.getNumChannels()));
        }

        float peakOf (const AudioBuffer<float>& b) { return b.getMagnitude (0, b.getNumSamples()); }

        /** a * b mit 8x Oversampling (FIR-Halbband), Latenz ausgeglichen. */
        AudioBuffer<float> ring (const AudioBuffer<float>& a, const AudioBuffer<float>& b)
        {
            using OS = dsp::Oversampling<float>;
            constexpr int block = 1024;
            const int len = a.getNumSamples();
            OS osA (2, 3, OS::filterHalfBandFIREquiripple, true, true), osB (2, 3, OS::filterHalfBandFIREquiripple, true, true);
            osA.initProcessing (block);
            osB.initProcessing (block);
            const int latency = roundToInt (osA.getLatencyInSamples());
            AudioBuffer<float> out (2, len), ia (2, block), ib (2, block), io (2, block);
            out.clear();
            for (int start = 0; start < len + latency; start += block)
            {
                const int n = jmin (block, len + latency - start);
                ia.clear(); ib.clear();
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < n; ++i)
                        if (start + i < len)
                        {
                            ia.setSample (ch, i, a.getSample (ch, start + i));
                            ib.setSample (ch, i, b.getSample (ch, start + i));
                        }
                dsp::AudioBlock<float> ba (ia.getArrayOfWritePointers(), 2, (size_t) n), bb (ib.getArrayOfWritePointers(), 2, (size_t) n);
                auto upA = osA.processSamplesUp (ba);
                auto upB = osB.processSamplesUp (bb);
                upA.multiplyBy (upB);
                dsp::AudioBlock<float> bo (io.getArrayOfWritePointers(), 2, (size_t) n);
                osA.processSamplesDown (bo);
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < n; ++i)
                        if (const int k = start + i - latency; k >= 0 && k < len)
                            out.setSample (ch, k, io.getSample (ch, i));
            }
            return out;
        }

        /** Hüllkurvenfolger (Spitzenwert, getrennte Attack/Release), Mono aus beiden Kanälen. */
        std::vector<float> follow (const AudioBuffer<float>& b, double sr, float attackMs, float releaseMs)
        {
            const int n = b.getNumSamples();
            std::vector<float> env ((size_t) n);
            const float ca = std::exp (-1.0f / (float) (jmax (0.05f, attackMs) * 0.001 * sr));
            const float cr = std::exp (-1.0f / (float) (jmax (0.05f, releaseMs) * 0.001 * sr));
            float e = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float x = jmax (std::abs (b.getSample (0, i)), std::abs (b.getSample (b.getNumChannels() > 1 ? 1 : 0, i)));
                e = x > e ? ca * e + (1.0f - ca) * x : cr * e + (1.0f - cr) * x;
                env[(size_t) i] = e;
            }
            return env;
        }
    }

    StringArray Linker::modeNames()
    {
        // Schlüssel (Wörterbuch Source/Strings.cpp); Reihenfolge = gespeicherter Index, nie ändern
        return { "choice.linkMode.mix", "choice.linkMode.difference", "choice.linkMode.ring", "choice.linkMode.amplitude",
                 "choice.linkMode.phase", "choice.linkMode.envelope", "choice.linkMode.voice", "choice.linkMode.room",
                 "choice.linkMode.morph" };
    }

    StringArray Linker::paramNames (LinkMode m)
    {
        switch (m)
        {
            case LinkMode::amplitude: return StringArray ("link.smooth", String());
            case LinkMode::phase:     return StringArray ("link.depth", String());
            case LinkMode::envelope:  return StringArray (String ("link.attack"), String ("link.release"));
            case LinkMode::voice:     return StringArray (String ("link.bands"), String ("link.smooth"));
            case LinkMode::room:      return StringArray (String ("link.predelay"), String ("link.length"));
            case LinkMode::morph:     return StringArray ("link.smooth", String());
            default:                  return StringArray (String(), String());
        }
    }

    AudioBuffer<float> Linker::link (const AudioBuffer<float>& aIn, const AudioBuffer<float>& bIn, double sr, const LinkSettings& s,
                                     const std::atomic<bool>* cancel)
    {
        const int len = aIn.getNumSamples();
        AudioBuffer<float> a (2, len);
        for (int ch = 0; ch < 2; ++ch) a.copyFrom (ch, 0, aIn, jmin (ch, aIn.getNumChannels() - 1), 0, len);
        const auto b = shifted (bIn, s.offsetB, len);
        const float k = jlimit (0.0f, 1.0f, s.amount);

        AudioBuffer<float> wet (2, len);
        wet.clear();
        switch (s.mode)
        {
            case LinkMode::mix:
            {
                // Stärke = Balance zu B, gleiche Leistung (0,5 = beide gleich laut)
                const float ga = std::cos (k * MathConstants<float>::halfPi) * MathConstants<float>::sqrt2;
                const float gb = std::sin (k * MathConstants<float>::halfPi) * MathConstants<float>::sqrt2;
                for (int ch = 0; ch < 2; ++ch)
                {
                    wet.copyFrom (ch, 0, a.getReadPointer (ch), len, jmin (1.0f, ga));
                    wet.addFrom (ch, 0, b, ch, 0, len, jmin (1.0f, gb));
                }
                break;
            }
            case LinkMode::difference:
                for (int ch = 0; ch < 2; ++ch)
                {
                    wet.copyFrom (ch, 0, a, ch, 0, len);
                    wet.addFrom (ch, 0, b, ch, 0, len, -k);
                }
                break;
            case LinkMode::ring:
            {
                auto r = ring (a, b);
                const double ra = rmsOf (a), rr = rmsOf (r);
                const float g = rr > 1.0e-9 ? (float) jlimit (0.0, 1000.0, ra / rr) : 0.0f;   // Auto-Gain auf den Pegel von A
                for (int ch = 0; ch < 2; ++ch)
                {
                    wet.copyFrom (ch, 0, a.getReadPointer (ch), len, 1.0f - k);
                    wet.addFrom (ch, 0, r, ch, 0, len, k * g);
                }
                break;
            }
            case LinkMode::amplitude:
            {
                // B (unipolar 0..1) moduliert die Lautstärke von A; Glätten = Tiefpass auf dem Modulator
                const float p = jmax (1.0e-9f, peakOf (b));
                const float smoothMs = jmax (0.0f, s.param1);
                const float c = smoothMs > 0.01f ? std::exp (-1.0f / (float) (smoothMs * 0.001 * sr)) : 0.0f;
                float m = 0.0f;
                for (int i = 0; i < len; ++i)
                {
                    const float x = 0.5f + 0.5f * (0.5f * (b.getSample (0, i) + b.getSample (1, i))) / p;
                    m = c * m + (1.0f - c) * x;
                    const float g = 1.0f - k + k * m;
                    for (int ch = 0; ch < 2; ++ch) wet.setSample (ch, i, a.getSample (ch, i) * g);
                }
                break;
            }
            case LinkMode::phase:
            {
                // B moduliert die Leseposition von A (PM): Verzögerung 0..Tiefe ms, Stärke skaliert die Tiefe
                const float p = jmax (1.0e-9f, peakOf (b));
                const double depth = k * jlimit (0.05, 20.0, (double) (s.param1 > 0.0f ? s.param1 : 2.0f)) * 0.001 * sr;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const auto* x = a.getReadPointer (ch);
                    for (int i = 0; i < len; ++i)
                    {
                        const double d = depth * (0.5 + 0.5 * b.getSample (ch, i) / p);
                        const double pos = i - d;
                        const int i0 = (int) std::floor (pos);
                        const float t = (float) (pos - i0);
                        const auto at = [&] (int j) { return j >= 0 && j < len ? x[j] : 0.0f; };
                        const float ym1 = at (i0 - 1), y0 = at (i0), y1 = at (i0 + 1), y2 = at (i0 + 2);
                        const float c1 = 0.5f * (y1 - ym1), c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2, c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
                        wet.setSample (ch, i, ((c3 * t + c2) * t + c1) * t + y0);
                    }
                }
                break;
            }
            case LinkMode::envelope:
            {
                const auto env = follow (b, sr, s.param1 > 0.0f ? s.param1 : 5.0f, s.param2 > 0.0f ? s.param2 : 80.0f);
                float peak = 1.0e-9f;
                for (auto e : env) peak = jmax (peak, e);
                for (int i = 0; i < len; ++i)
                {
                    const float g = 1.0f - k + k * env[(size_t) i] / peak;
                    for (int ch = 0; ch < 2; ++ch) wet.setSample (ch, i, a.getSample (ch, i) * g);
                }
                break;
            }
            case LinkMode::voice:   // param1 = Bänder, param2 = Glätten
                wet = Spectral::voice (a, b, k, jlimit (4, 128, roundToInt (s.param1)), s.param2, cancel);
                break;
            case LinkMode::room:    // param1 = Vorverzögerung ms, param2 = Länge der IR (Anteil von B)
                wet = Spectral::room (a, b, k, roundToInt (s.param1 * 0.001 * sr), s.param2);
                break;
            case LinkMode::morph:   // param1 = Glätten
                wet = Spectral::morph (a, b, k, s.param1, cancel);
                break;
        }

        const float w = jlimit (0.0f, 1.0f, s.wet);
        AudioBuffer<float> out (2, len);
        for (int ch = 0; ch < 2; ++ch)
        {
            out.copyFrom (ch, 0, a.getReadPointer (ch), len, 1.0f - w);
            out.addFrom (ch, 0, wet, ch, 0, len, w);
        }
        return out;
    }

    int Linker::align (const AudioBuffer<float>& a, const AudioBuffer<float>& b, double sr)
    {
        const int maxLag = (int) (0.02 * sr);
        const int n = jmin ((int) (0.5 * sr), a.getNumSamples(), b.getNumSamples());
        if (n < 64) return 0;
        double best = 0.0;
        int bestLag = 0;
        for (int lag = -maxLag; lag <= maxLag; ++lag)
        {
            double sum = 0.0;
            for (int i = 0; i < n; ++i)
                if (const int j = i - lag; j >= 0 && j < n)
                    sum += (double) (a.getSample (0, i) + a.getSample (1, i)) * (b.getSample (0, j) + b.getSample (1, j));
            if (sum > best) { best = sum; bestLag = lag; }
        }
        return bestLag;
    }
}
