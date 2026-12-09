#include "Spectral.h"
#include <juce_dsp/juce_dsp.h>

using namespace juce;

namespace mixer
{
    namespace
    {
        using Complex = dsp::Complex<float>;
        constexpr int order = 11, N = 1 << order, hop = N / 4;

        /** Hann-Fenster; Analyse und Synthese mit demselben Fenster, Summe der Quadrate bei Hop N/4 = 1,5. */
        const std::vector<float>& window()
        {
            static const std::vector<float> w = []
            {
                std::vector<float> v ((size_t) N);
                for (int i = 0; i < N; ++i) v[(size_t) i] = 0.5f - 0.5f * std::cos (MathConstants<float>::twoPi * i / N);
                return v;
            }();
            return w;
        }

        /** STFT beider Signale (je Kanal), frame verändert X (Spektrum von A) mit Hilfe von Y (Spektrum von B). */
        template <typename FrameFn>
        AudioBuffer<float> stft (const AudioBuffer<float>& a, const AudioBuffer<float>& b, const std::atomic<bool>* cancel, FrameFn&& frame)
        {
            const int len = a.getNumSamples();
            AudioBuffer<float> out (2, len);
            out.clear();
            dsp::FFT fft (order);
            const auto& w = window();
            std::vector<Complex> ta ((size_t) N), fa ((size_t) N), tb ((size_t) N), fb ((size_t) N);
            const float norm = 1.0f / 1.5f;   // Overlap-Add mit Hann^2 bei 75 % Überlappung
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto* xa = a.getReadPointer (jmin (ch, a.getNumChannels() - 1));
                const auto* xb = b.getReadPointer (jmin (ch, b.getNumChannels() - 1));
                auto* y = out.getWritePointer (ch);
                int frameIndex = 0;
                for (int start = -N + hop; start < len; start += hop, ++frameIndex)
                {
                    if (cancel != nullptr && cancel->load()) return out;
                    for (int i = 0; i < N; ++i)
                    {
                        const int k = start + i;
                        const bool in = k >= 0 && k < len;
                        ta[(size_t) i] = { in ? xa[k] * w[(size_t) i] : 0.0f, 0.0f };
                        tb[(size_t) i] = { (k >= 0 && k < b.getNumSamples()) ? xb[k] * w[(size_t) i] : 0.0f, 0.0f };
                    }
                    fft.perform (ta.data(), fa.data(), false);
                    fft.perform (tb.data(), fb.data(), false);
                    frame (fa, fb, ch, frameIndex);
                    // Hermitesche Symmetrie herstellen, damit das Ergebnis reell bleibt
                    for (int i = 1; i < N / 2; ++i) fa[(size_t) (N - i)] = std::conj (fa[(size_t) i]);
                    fft.perform (fa.data(), ta.data(), true);
                    for (int i = 0; i < N; ++i)
                    {
                        const int k = start + i;
                        if (k >= 0 && k < len)
                            y[k] += ta[(size_t) i].real() * w[(size_t) i] * norm;
                    }
                }
            }
            return out;
        }
    }

    AudioBuffer<float> Spectral::voice (const AudioBuffer<float>& a, const AudioBuffer<float>& b, float amount, int bands, float smoothing,
                                        const std::atomic<bool>* cancel)
    {
        bands = jlimit (4, 128, bands);
        // logarithmisch verteilte Bänder über die Bins 1..N/2
        std::vector<int> edges ((size_t) bands + 1);
        for (int k = 0; k <= bands; ++k)
            edges[(size_t) k] = jlimit (1, N / 2, (int) std::round (std::pow ((double) (N / 2), (double) k / bands)));
        for (int k = 1; k <= bands; ++k)
            edges[(size_t) k] = jmax (edges[(size_t) k], edges[(size_t) k - 1] + 1);

        std::array<std::vector<float>, 2> smoothB { std::vector<float> ((size_t) bands, 0.0f), std::vector<float> ((size_t) bands, 0.0f) };
        const float k = jlimit (0.0f, 1.0f, amount);
        const float sm = jlimit (0.0f, 0.95f, smoothing);

        return stft (a, b, cancel, [&] (std::vector<Complex>& X, std::vector<Complex>& Y, int ch, int)
        {
            std::vector<float> envA ((size_t) bands), envB ((size_t) bands);
            for (int bd = 0; bd < bands; ++bd)
            {
                double ea = 0.0, eb = 0.0;
                const int lo = edges[(size_t) bd], hi = jmin (N / 2, edges[(size_t) bd + 1]);
                for (int i = lo; i < hi; ++i) { ea += std::norm (X[(size_t) i]); eb += std::norm (Y[(size_t) i]); }
                const int n = jmax (1, hi - lo);
                envA[(size_t) bd] = (float) std::sqrt (ea / n);
                auto& s = smoothB[(size_t) ch][(size_t) bd];
                s = sm * s + (1.0f - sm) * (float) std::sqrt (eb / n);
                envB[(size_t) bd] = s;
            }
            for (int bd = 0; bd < bands; ++bd)
            {
                const float ratio = envA[(size_t) bd] > 1.0e-9f ? envB[(size_t) bd] / envA[(size_t) bd] : 0.0f;
                const float g = std::pow (jmax (1.0e-9f, ratio), k);   // k = 0: A unverändert, k = 1: ganz die Hüllkurve von B
                const int lo = edges[(size_t) bd], hi = jmin (N / 2, edges[(size_t) bd + 1]);
                for (int i = lo; i < hi; ++i) X[(size_t) i] *= (envA[(size_t) bd] > 1.0e-9f ? g : 0.0f);
            }
            X[0] *= 1.0f - k;
            X[(size_t) (N / 2)] *= 1.0f - k;
        });
    }

    AudioBuffer<float> Spectral::room (const AudioBuffer<float>& a, const AudioBuffer<float>& b, float amount, int predelay, float irLength)
    {
        const int len = a.getNumSamples();
        const int irLen = jmax (1, (int) (b.getNumSamples() * jlimit (0.01f, 1.0f, irLength)));
        predelay = jmax (0, predelay);
        int fftOrder = 1;
        while ((1 << fftOrder) < len + irLen + predelay) ++fftOrder;
        const int M = 1 << fftOrder;
        dsp::FFT fft (fftOrder);
        std::vector<Complex> x ((size_t) M), X ((size_t) M), h ((size_t) M), H ((size_t) M);

        AudioBuffer<float> out (2, len);
        const float k = jlimit (0.0f, 1.0f, amount);
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* xa = a.getReadPointer (jmin (ch, a.getNumChannels() - 1));
            const auto* ir = b.getReadPointer (jmin (ch, b.getNumChannels() - 1));
            double e = 0.0;
            for (int i = 0; i < irLen; ++i) e += (double) ir[i] * ir[i];
            const float g = e > 1.0e-12 ? (float) (1.0 / std::sqrt (e)) : 0.0f;   // Energie der IR auf 1 normiert
            std::fill (x.begin(), x.end(), Complex {});
            std::fill (h.begin(), h.end(), Complex {});
            for (int i = 0; i < len; ++i) x[(size_t) i] = { xa[i], 0.0f };
            for (int i = 0; i < irLen; ++i)
            {
                const float fade = i > irLen - 64 ? (float) (irLen - i) / 64.0f : 1.0f;   // Ende der IR weich
                h[(size_t) (i + predelay)] = { ir[i] * g * fade, 0.0f };
            }
            fft.perform (x.data(), X.data(), false);
            fft.perform (h.data(), H.data(), false);
            for (int i = 0; i < M; ++i) X[(size_t) i] *= H[(size_t) i];
            fft.perform (X.data(), x.data(), true);
            auto* y = out.getWritePointer (ch);
            for (int i = 0; i < len; ++i)
                y[i] = (1.0f - k) * xa[i] + k * x[(size_t) i].real();
        }
        return out;
    }

    AudioBuffer<float> Spectral::morph (const AudioBuffer<float>& a, const AudioBuffer<float>& b, float position, float smoothing,
                                        const std::atomic<bool>* cancel)
    {
        const float k = jlimit (0.0f, 1.0f, position);
        const float sm = jlimit (0.0f, 0.95f, smoothing);
        std::array<std::vector<float>, 2> magA { std::vector<float> ((size_t) N / 2 + 1, 0.0f), std::vector<float> ((size_t) N / 2 + 1, 0.0f) };
        auto magB = magA;
        return stft (a, b, cancel, [&] (std::vector<Complex>& X, std::vector<Complex>& Y, int ch, int)
        {
            for (int i = 0; i <= N / 2; ++i)
            {
                const float ma = std::abs (X[(size_t) i]), mb = std::abs (Y[(size_t) i]);
                auto& sa = magA[(size_t) ch][(size_t) i];
                auto& sb = magB[(size_t) ch][(size_t) i];
                sa = sm * sa + (1.0f - sm) * ma;
                sb = sm * sb + (1.0f - sm) * mb;
                const float mag = (1.0f - k) * sa + k * sb;
                const Complex ua = ma > 1.0e-12f ? X[(size_t) i] / ma : Complex {};
                const Complex ub = mb > 1.0e-12f ? Y[(size_t) i] / mb : Complex {};
                Complex dir = (1.0f - k) * ua + k * ub;
                const float d = std::abs (dir);
                dir = d > 1.0e-12f ? dir / d : (k < 0.5f ? ua : ub);
                X[(size_t) i] = dir * mag;
            }
        });
    }
}
