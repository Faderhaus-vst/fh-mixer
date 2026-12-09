#include "SoundSource.h"
#include "PbI18n.h"

using namespace juce;

namespace mixer
{
    namespace
    {
        AudioFormatManager& formats()
        {
            static AudioFormatManager fm;
            static const bool registered = (fm.registerBasicFormats(), true);   // einmal, threadsicher
            ignoreUnused (registered);
            return fm;
        }

        /** Kaiser-gefensterter Sinc-Kern als Tabelle (für resample). */
        struct Kernel
        {
            static constexpr int halfTaps = 16, perUnit = 512;
            std::vector<float> table;   // über t in [0, halfTaps], Schritt 1/perUnit
            Kernel()
            {
                const double beta = 8.0;
                const auto i0 = [] (double x)
                {
                    double s = 1.0, t = 1.0;
                    for (int k = 1; k < 30; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; }
                    return s;
                };
                const double norm = i0 (beta);
                table.resize ((size_t) (halfTaps * perUnit + 2));
                for (size_t i = 0; i < table.size(); ++i)
                {
                    const double t = (double) i / perUnit;
                    const double s = t < 1.0e-9 ? 1.0 : std::sin (MathConstants<double>::pi * t) / (MathConstants<double>::pi * t);
                    const double u = t / halfTaps;
                    const double w = u >= 1.0 ? 0.0 : i0 (beta * std::sqrt (1.0 - u * u)) / norm;
                    table[i] = (float) (s * w);
                }
            }
            float at (double t) const
            {
                t = std::abs (t);
                const double f = t * perUnit;
                const int i = (int) f;
                if (i >= (int) table.size() - 1) return 0.0f;
                const float mu = (float) (f - i);
                return table[(size_t) i] + mu * (table[(size_t) i + 1] - table[(size_t) i]);
            }
        };

        const Kernel& kernel()
        {
            static const Kernel k;
            return k;
        }

        void fade (AudioBuffer<float>& b, int from, int count, bool in)
        {
            count = jmin (count, b.getNumSamples() - from);
            for (int ch = 0; ch < b.getNumChannels(); ++ch)
            {
                auto* d = b.getWritePointer (ch);
                for (int i = 0; i < count; ++i)
                {
                    const float t = (float) (i + 1) / (float) (count + 1);
                    const float g = 0.5f - 0.5f * std::cos (MathConstants<float>::pi * (in ? t : 1.0f - t));
                    d[from + i] *= g;
                }
            }
        }
    }

    //==============================================================================
    std::shared_ptr<Sound> SoundTools::load (const File& file, String& error, double maxSeconds)
    {
        std::unique_ptr<AudioFormatReader> reader (formats().createReaderFor (file));
        if (reader == nullptr)
        {
            error = pb::tr ("err.cantRead", file.getFileName());
            return {};
        }
        if (reader->lengthInSamples <= 0)
        {
            error = pb::tr ("err.empty");
            return {};
        }
        const int64 maxLen = (int64) (maxSeconds * reader->sampleRate);
        const int len = (int) jmin (reader->lengthInSamples, maxLen);
        auto s = std::make_shared<Sound>();
        s->sampleRate = reader->sampleRate > 0 ? reader->sampleRate : 48000.0;
        s->audio.setSize (2, len);
        s->audio.clear();
        reader->read (&s->audio, 0, len, 0, true, true);
        if (reader->numChannels == 1)
            s->audio.copyFrom (1, 0, s->audio, 0, 0, len);
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* d = s->audio.getWritePointer (ch);
            for (int i = 0; i < len; ++i)
                if (! std::isfinite (d[i])) d[i] = 0.0f;
        }
        return s;
    }

    bool SoundTools::canLoad (const File& f)
    {
        return f.hasFileExtension ("wav;aif;aiff;flac;ogg;mp3");
    }

    String SoundTools::fileFilter()
    {
        return "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3";
    }

    //==============================================================================
    AudioBuffer<float> SoundTools::resample (const AudioBuffer<float>& in, int numSamples, double ratio)
    {
        numSamples = jmin (numSamples, in.getNumSamples());
        const int outLen = jmax (1, (int) std::llround (numSamples * ratio));
        AudioBuffer<float> out (2, outLen);
        out.clear();
        if (numSamples <= 0)
            return out;
        if (std::abs (ratio - 1.0) < 1.0e-9)
        {
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, 0, in, jmin (ch, in.getNumChannels() - 1), 0, jmin (outLen, numSamples));
            return out;
        }
        const auto& k = kernel();
        const double fc = jmin (1.0, ratio);                 // beim Herunterrechnen Tiefpass
        const double width = Kernel::halfTaps / fc;
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* x = in.getReadPointer (jmin (ch, in.getNumChannels() - 1));
            auto* y = out.getWritePointer (ch);
            for (int i = 0; i < outLen; ++i)
            {
                const double p = i / ratio;
                const int a = (int) std::ceil (p - width), b = (int) std::floor (p + width);
                double sum = 0.0;
                for (int n = jmax (0, a); n <= jmin (numSamples - 1, b); ++n)
                    sum += x[n] * k.at ((p - n) * fc);
                y[i] = (float) (sum * fc);
            }
        }
        return out;
    }

    EditedSound SoundTools::edit (const Sound& src, const StageSettings& s, double targetRate)
    {
        EditedSound e;
        e.mode = s.mode;
        e.sound.sampleRate = targetRate;
        const int len = src.length();
        if (len <= 0)
            return e;

        int s0 = jlimit (0, len - 1, (int) std::llround (jlimit (0.0, 1.0, s.start) * len));
        int s1 = jlimit (0, len, (int) std::llround (jlimit (0.0, 1.0, s.end) * len));
        if (s1 < s0 + 64) s1 = jmin (len, s0 + 64);
        const int cropLen = s1 - s0;

        AudioBuffer<float> crop (2, cropLen);
        for (int ch = 0; ch < 2; ++ch)
            crop.copyFrom (ch, 0, src.audio, ch, s0, cropLen);

        const double ratio = (targetRate / src.sampleRate) / s.pitchRatio();
        e.sound.audio = resample (crop, cropLen, ratio);
        auto& a = e.sound.audio;
        const int n = a.getNumSamples();

        a.applyGain (Decibels::decibelsToGain (s.levelDb, -100.0f) * (s.invert ? -1.0f : 1.0f));
        const int fi = jmin (n / 2, (int) (s.fadeInMs * 0.001 * targetRate));
        const int fo = jmin (n / 2, (int) (s.fadeOutMs * 0.001 * targetRate));
        if (fi > 0) fade (a, 0, fi, true);
        if (fo > 0) fade (a, n - fo, fo, false);

        double ls = jlimit (0.0, 1.0, s.loopStart), le = jlimit (0.0, 1.0, s.loopEnd);
        if (le < ls) std::swap (ls, le);
        e.loopStart = (int) std::llround (ls * n);
        e.loopEnd = (int) std::llround (le * n);

        // Loop: Crossfade ins Sample einrechnen, damit loopEnd -> loopStart nahtlos springt
        if (e.mode == PlayMode::loop && e.hasLoop())
        {
            int X = (int) (s.crossfadeMs * 0.001 * targetRate);
            X = jmin (X, (e.loopEnd - e.loopStart) / 3);
            // Declick: ohne Platz vor dem Loop-Start (Standard: Loop ab 0) gab es keine Überblendung und jeder Durchlauf
            // klickte. Dann beginnt der Loop um die Überblendlänge später: der erste Durchlauf spielt den Anfang einmal.
            if (e.loopStart < X)
                e.loopStart = X;
            for (int ch = 0; ch < 2 && X > 1; ++ch)
            {
                auto* d = a.getWritePointer (ch);
                for (int i = 0; i < X; ++i)
                {
                    const float t = (float) (i + 1) / (float) X;
                    const float ga = std::cos (t * MathConstants<float>::halfPi), gb = std::sin (t * MathConstants<float>::halfPi);
                    d[e.loopEnd - X + i] = d[e.loopEnd - X + i] * ga + d[e.loopStart - X + i] * gb;
                }
            }
        }
        return e;
    }

    AudioBuffer<float> SoundTools::consume (const EditedSound& e, int length, double)
    {
        AudioBuffer<float> out (2, jmax (1, length));
        out.clear();
        const auto& a = e.sound.audio;
        const int n = a.getNumSamples();
        if (n == 0)
            return out;

        if (! e.hasLoop())
        {
            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom (ch, 0, a, ch, 0, jmin (n, length));
            return out;
        }

        int pos = 0, dir = 1;
        for (int i = 0; i < length; ++i)
        {
            out.setSample (0, i, a.getSample (0, pos));
            out.setSample (1, i, a.getSample (1, pos));
            pos += dir;
            if (e.mode == PlayMode::loop)
            {
                if (pos >= e.loopEnd) pos = e.loopStart;
            }
            else   // Ping-Pong
            {
                if (dir > 0 && pos >= e.loopEnd) { pos = e.loopEnd - 2; dir = -1; }
                else if (dir < 0 && pos < e.loopStart) { pos = e.loopStart + 1; dir = 1; }
            }
            pos = jlimit (0, n - 1, pos);
        }
        return out;
    }

    //==============================================================================
    int SoundTools::detectRootNote (const Sound& s)
    {
        const int len = s.length();
        const int N = jmin (8192, len / 2);
        if (N < 1024)
            return -1;
        const int from = jmin (len - N, len / 10);
        std::vector<float> x ((size_t) N);
        for (int i = 0; i < N; ++i)
            x[(size_t) i] = 0.5f * (s.audio.getSample (0, from + i) + s.audio.getSample (1, from + i));

        const int minLag = jmax (2, (int) (s.sampleRate / 2000.0)), maxLag = jmin (N / 2, (int) (s.sampleRate / 30.0));
        std::vector<double> r ((size_t) maxLag + 1, 0.0);
        double e0 = 0.0;
        for (int i = 0; i < N - maxLag; ++i) e0 += (double) x[(size_t) i] * x[(size_t) i];
        if (e0 < 1.0e-9)
            return -1;
        double best = 0.0;
        for (int lag = minLag; lag <= maxLag; ++lag)
        {
            double sum = 0.0, el = 0.0;
            for (int i = 0; i < N - maxLag; ++i)
            {
                sum += (double) x[(size_t) i] * x[(size_t) (i + lag)];
                el += (double) x[(size_t) (i + lag)] * x[(size_t) (i + lag)];
            }
            r[(size_t) lag] = sum / std::sqrt (e0 * jmax (1.0e-12, el));
            best = jmax (best, r[(size_t) lag]);
        }
        if (best < 0.5)
            return -1;
        // erstes deutliches Maximum (gegen Oktavfehler)
        for (int lag = minLag + 1; lag < maxLag; ++lag)
            if (r[(size_t) lag] > 0.9 * best && r[(size_t) lag] >= r[(size_t) lag - 1] && r[(size_t) lag] >= r[(size_t) lag + 1])
            {
                // parabolische Verfeinerung
                const double a = r[(size_t) lag - 1], b = r[(size_t) lag], c = r[(size_t) lag + 1];
                const double d = (a - c) / (2.0 * (a - 2.0 * b + c) + 1.0e-12);
                const double f = s.sampleRate / (lag + d);
                return jlimit (0, 127, (int) std::lround (69.0 + 12.0 * std::log2 (f / 440.0)));
            }
        return -1;
    }

    //==============================================================================
    StringArray SoundTools::toolNames()
    {
        // Schlüssel (Wörterbuch Source/Strings.cpp), angezeigt über pb::tr
        return { "tool.dc", "tool.normalize", "tool.reverse", "tool.invert", "tool.stereoToMid", "tool.swap", "tool.trim" };
    }

    void SoundTools::apply (Tool t, AudioBuffer<float>& b)
    {
        const int n = b.getNumSamples();
        if (n == 0) return;
        switch (t)
        {
            case Tool::removeDc:
                for (int ch = 0; ch < b.getNumChannels(); ++ch)
                {
                    double mean = 0.0;
                    for (int i = 0; i < n; ++i) mean += b.getSample (ch, i);
                    mean /= n;
                    auto* d = b.getWritePointer (ch);
                    for (int i = 0; i < n; ++i) d[i] -= (float) mean;
                }
                break;
            case Tool::normalize:
            {
                const float peak = b.getMagnitude (0, n);
                if (peak > 1.0e-9f) b.applyGain (Decibels::decibelsToGain (-0.1f) / peak);
                break;
            }
            case Tool::reverse:
                b.reverse (0, n);
                break;
            case Tool::invert:
                b.applyGain (-1.0f);
                break;
            case Tool::fadeStereo:
                if (b.getNumChannels() >= 2)
                {
                    auto* l = b.getWritePointer (0);
                    auto* r = b.getWritePointer (1);
                    for (int i = 0; i < n; ++i)
                    {
                        const float w = 1.0f - (float) i / (float) jmax (1, n - 1);   // Breite 1 -> 0
                        const float mid = 0.5f * (l[i] + r[i]), side = 0.5f * (l[i] - r[i]) * w;
                        l[i] = mid + side;
                        r[i] = mid - side;
                    }
                }
                break;
            case Tool::swapStereo:
                if (b.getNumChannels() >= 2)
                {
                    AudioBuffer<float> tmp (1, n);
                    tmp.copyFrom (0, 0, b, 0, 0, n);
                    b.copyFrom (0, 0, b, 1, 0, n);
                    b.copyFrom (1, 0, tmp, 0, 0, n);
                }
                break;
            case Tool::trimSilence:
            {
                const float thr = Decibels::decibelsToGain (-60.0f);
                int first = 0, last = n - 1;
                const auto loud = [&] (int i) { for (int ch = 0; ch < b.getNumChannels(); ++ch) if (std::abs (b.getSample (ch, i)) > thr) return true; return false; };
                while (first < n && ! loud (first)) ++first;
                while (last > first && ! loud (last)) --last;
                if (first >= last) break;
                const int len = last - first + 1;
                AudioBuffer<float> c (b.getNumChannels(), len);
                for (int ch = 0; ch < b.getNumChannels(); ++ch) c.copyFrom (ch, 0, b, ch, first, len);
                b = std::move (c);
                break;
            }
        }
    }
}
