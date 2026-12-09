#include "Interp.h"

namespace mixer
{
    namespace
    {
        struct SincTable
        {
            static constexpr int taps = 8, phases = 512;
            float table[phases + 1][taps];

            SincTable()
            {
                const double fc = 0.45;          // Grenzfrequenz relativ zur Samplerate (Durchlass bis 0,45 fs)
                const double beta = 7.0;
                const auto bessel0 = [] (double x)
                {
                    double sum = 1.0, term = 1.0;
                    for (int k = 1; k < 30; ++k)
                    {
                        term *= (x / (2.0 * k)) * (x / (2.0 * k));
                        sum += term;
                    }
                    return sum;
                };
                const double norm = bessel0 (beta);
                for (int p = 0; p <= phases; ++p)
                {
                    const double frac = (double) p / phases;
                    double sum = 0.0;
                    for (int k = 0; k < taps; ++k)
                    {
                        const double x = (double) (k - (taps / 2 - 1)) - frac;   // Abstand zur Leseposition
                        const double arg = 2.0 * fc * x;
                        const double s = std::abs (arg) < 1.0e-9 ? 1.0 : std::sin (juce::MathConstants<double>::pi * arg)
                                                                          / (juce::MathConstants<double>::pi * arg);
                        const double t = x / (taps / 2.0);
                        const double w = std::abs (t) >= 1.0 ? 0.0 : bessel0 (beta * std::sqrt (1.0 - t * t)) / norm;
                        table[p][k] = (float) (s * w);
                        sum += s * w;
                    }
                    for (int k = 0; k < taps; ++k)
                        table[p][k] = (float) (table[p][k] / sum);   // Gleichanteil 1
                }
            }
        };

        const SincTable& sincTable()
        {
            static const SincTable t;
            return t;
        }
    }

    float Interpolator::sinc (const SampleData& d, int ch, double pos) noexcept
    {
        const int i0 = (int) std::floor (pos);
        const double frac = pos - i0;
        if (frac == 0.0)
            return d.get (ch, i0);

        const auto& t = sincTable();
        const double fp = frac * SincTable::phases;
        const int p = (int) fp;
        const float mu = (float) (fp - p);
        const float* a = t.table[p];
        const float* b = t.table[p + 1];
        float sum = 0.0f;
        const int first = i0 - (SincTable::taps / 2 - 1);
        for (int k = 0; k < SincTable::taps; ++k)
            sum += d.get (ch, first + k) * (a[k] + mu * (b[k] - a[k]));
        return sum;
    }

    float Interpolator::hermite (const SampleData& d, int ch, double pos) noexcept
    {
        const int i0 = (int) std::floor (pos);
        const float x = (float) (pos - i0);
        if (x == 0.0f)
            return d.get (ch, i0);
        const float ym1 = d.get (ch, i0 - 1), y0 = d.get (ch, i0), y1 = d.get (ch, i0 + 1), y2 = d.get (ch, i0 + 2);
        const float c0 = y0;
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * x + c2) * x + c1) * x + c0;
    }

    void Interpolator::sincStereo (const SampleData& d, double pos, float& l, float& r) noexcept
    {
        const int i0 = (int) std::floor (pos);
        const double frac = pos - i0;
        if (frac == 0.0)
        {
            l = d.get (0, i0);
            r = d.get (1, i0);
            return;
        }
        const auto& t = sincTable();
        const double fp = frac * SincTable::phases;
        const int p = (int) fp;
        const float mu = (float) (fp - p);
        const float* a = t.table[p];
        const float* b = t.table[p + 1];
        float c[SincTable::taps];
        for (int k = 0; k < SincTable::taps; ++k)
            c[k] = a[k] + mu * (b[k] - a[k]);

        const int first = i0 - (SincTable::taps / 2 - 1);
        float sl = 0.0f, sr = 0.0f;
        if (first >= 0 && first + SincTable::taps <= d.getLength())
        {
            const auto* pl = d.raw (0) + (size_t) first * 3;
            const auto* pr = d.raw (1) + (size_t) first * 3;
            for (int k = 0; k < SincTable::taps; ++k)
            {
                sl += SampleData::decode (pl + k * 3) * c[k];
                sr += SampleData::decode (pr + k * 3) * c[k];
            }
        }
        else
        {
            for (int k = 0; k < SincTable::taps; ++k)
            {
                sl += d.get (0, first + k) * c[k];
                sr += d.get (1, first + k) * c[k];
            }
        }
        l = sl;
        r = sr;
    }

    void Interpolator::hermiteStereo (const SampleData& d, double pos, float& l, float& r) noexcept
    {
        l = hermite (d, 0, pos);
        r = hermite (d, 1, pos);
    }

}
