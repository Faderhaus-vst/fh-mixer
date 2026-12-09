#include "Sampler.h"

namespace mixer
{
    //==============================================================================
    std::shared_ptr<PlaySample> PlaySample::from (const EditedSound& e, int rootNote, double fineCents)
    {
        // Die Loop-Überblendung steckt schon im bearbeiteten Sound (SoundTools::edit, Einstellung Xfade)
        auto p = std::make_shared<PlaySample>();
        p->data.setFrom (e.sound.audio, e.sound.audio.getNumSamples());
        p->sampleRate = e.sound.sampleRate;
        p->rootNote = rootNote;
        p->fineCents = fineCents;
        p->loopStart = e.loopStart;
        p->loopEnd = e.loopEnd;
        p->mode = e.mode;
        return p;
    }

    //==============================================================================
    float LfoShapes::evaluate (const LfoCurve& c, float x) noexcept
    {
        if (c.empty()) return 0.0f;
        if (x <= c.front().x) return c.front().y;
        for (size_t i = 1; i < c.size(); ++i)
            if (x <= c[i].x)
            {
                const auto& a = c[i - 1];
                const auto& b = c[i];
                const float span = b.x - a.x;
                if (span <= 1.0e-6f) return b.y;   // senkrechter Sprung (Rechteck)
                return a.y + (b.y - a.y) * Envelope::shape ((x - a.x) / span, a.tension);
            }
        return c.back().y;
    }

    LfoTable LfoShapes::table (const LfoCurve& c)
    {
        LfoTable t {};
        for (int i = 0; i < lfoTableSize; ++i)
            t[(size_t) i] = evaluate (c, (float) i / (float) lfoTableSize);
        t[(size_t) lfoTableSize] = t[0];
        return t;
    }

    LfoCurve LfoShapes::fromShape (LfoShape s)
    {
        switch (s)
        {
            case LfoShape::triangle: return { { 0.0f, -1.0f, 0.0f }, { 0.5f, 1.0f, 0.0f }, { 1.0f, -1.0f, 0.0f } };
            case LfoShape::square:   return { { 0.0f, 1.0f, 0.0f }, { 0.5f, 1.0f, 0.0f }, { 0.5f, -1.0f, 0.0f }, { 1.0f, -1.0f, 0.0f } };
            case LfoShape::sine:
            case LfoShape::custom:
            default:
                // Viertelwellen mit Spannung: nahe am Sinus (Abweichung höchstens etwa 2 % des Ausschlags)
                return { { 0.0f, 0.0f, 0.19f }, { 0.25f, 1.0f, -0.19f }, { 0.5f, 0.0f, 0.19f }, { 0.75f, -1.0f, -0.19f }, { 1.0f, 0.0f, 0.0f } };
        }
    }

    LfoCurve LfoShapes::sanitize (LfoCurve c)
    {
        for (auto& p : c)
        {
            p.x = juce::jlimit (0.0f, 1.0f, p.x);
            p.y = juce::jlimit (-1.0f, 1.0f, p.y);
            p.tension = juce::jlimit (-1.0f, 1.0f, p.tension);
        }
        std::stable_sort (c.begin(), c.end(), [] (const LfoPoint& a, const LfoPoint& b) { return a.x < b.x; });
        if (c.size() > (size_t) maxPoints) c.resize ((size_t) maxPoints);
        if (c.empty()) return fromShape (LfoShape::sine);
        if (c.size() == 1) c.push_back ({ 1.0f, c.front().y, 0.0f });
        c.front().x = 0.0f;
        c.back().x = 1.0f;
        return c;
    }

    juce::String LfoShapes::toString (const LfoCurve& c)
    {
        juce::StringArray parts;
        for (auto& p : c)
            parts.add (juce::String (p.x, 4) + "," + juce::String (p.y, 4) + "," + juce::String (p.tension, 3));
        return parts.joinIntoString (";");
    }

    LfoCurve LfoShapes::fromString (const juce::String& s)
    {
        LfoCurve c;
        for (auto& part : juce::StringArray::fromTokens (s, ";", ""))
        {
            const auto v = juce::StringArray::fromTokens (part, ",", "");
            if (v.size() >= 2)
                c.push_back ({ v[0].getFloatValue(), v[1].getFloatValue(), v.size() > 2 ? v[2].getFloatValue() : 0.0f });
        }
        return sanitize (c);
    }

    //==============================================================================
    float Envelope::shape (float x, float t) noexcept
    {
        x = juce::jlimit (0.0f, 1.0f, x);
        if (t > 0.0f) return 1.0f - std::pow (1.0f - x, 1.0f + 4.0f * t);
        if (t < 0.0f) return std::pow (x, 1.0f - 4.0f * t);
        return x;
    }

    void Envelope::start (const EnvParams& params, double sampleRate)
    {
        p = params;
        sr = sampleRate;
        level = 0.0f;
        enter (p.delay > 0.0f ? Stage::delay : Stage::attack);
    }

    void Envelope::enter (Stage s)
    {
        stage = s;
        pos = 0;
        from = level;
        const auto samples = [this] (float sec) { return juce::jmax (1, (int) (sec * sr)); };
        switch (s)
        {
            case Stage::delay:   len = samples (p.delay); break;
            case Stage::attack:  len = samples (p.attack); break;
            case Stage::hold:    len = samples (p.hold); break;
            case Stage::decay:   len = samples (p.decay); break;
            case Stage::release: len = samples (p.release); break;
            case Stage::sustain:
            case Stage::off:     len = 1; break;
        }
    }

    void Envelope::noteOff()
    {
        if (stage != Stage::off && stage != Stage::release)
            enter (Stage::release);
    }

    float Envelope::next() noexcept
    {
        const float x = (float) pos / (float) len;
        switch (stage)
        {
            case Stage::off:     level = 0.0f; return 0.0f;
            case Stage::delay:   level = 0.0f; break;
            case Stage::attack:  level = from + (1.0f - from) * shape (x, p.tensionA); break;
            case Stage::hold:    level = 1.0f; break;
            case Stage::decay:   level = 1.0f - (1.0f - p.sustain) * shape (x, p.tensionD); break;
            case Stage::sustain: level = p.sustain; return level;
            case Stage::release: level = from * (1.0f - shape (x, p.tensionR)); break;
        }
        if (++pos >= len)
        {
            switch (stage)
            {
                case Stage::delay:   enter (Stage::attack); break;
                case Stage::attack:  level = 1.0f; enter (p.hold > 0.0f ? Stage::hold : Stage::decay); break;
                case Stage::hold:    enter (Stage::decay); break;
                case Stage::decay:   level = p.sustain; enter (Stage::sustain); break;
                case Stage::release: level = 0.0f; stage = Stage::off; break;
                default: break;
            }
        }
        return level;
    }

    //==============================================================================
    // Schlüssel des Wörterbuchs (Source/Strings.cpp), angezeigt über pb::tr
    juce::StringArray modSourceNames()
    {
        return { "mod.env1", "mod.env2", "mod.env3", "mod.lfo1", "mod.lfo2", "mod.lfo3", "mod.velocity", "mod.key" };
    }

    juce::StringArray modTargetNames()
    {
        return { "mod.volume", "mod.pan", "mod.pitch", "mod.cutoff", "mod.resonance", "mod.drive" };
    }

    //==============================================================================
    void VoiceFilter::set (float cutoffHz, float resonance, double sr) noexcept
    {
        const float fc = juce::jlimit (20.0f, (float) (sr * 0.45), cutoffHz);
        g = std::tan (juce::MathConstants<float>::pi * fc / (float) sr);
        k = 2.0f - 1.98f * juce::jlimit (0.0f, 1.0f, resonance);   // Dämpfung: 2 (keine Resonanz) .. 0,02 (fast Selbstschwingung)
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    float VoiceFilter::process (float x, int ch, FilterType type) noexcept
    {
        const int stages = (type == FilterType::lp24 || type == FilterType::hp24) ? 2 : 1;
        for (int s = 0; s < stages; ++s)
        {
            float& c1 = ic1[s][ch];
            float& c2 = ic2[s][ch];
            const float v3 = x - c2;
            const float v1 = a1 * c1 + a2 * v3;
            const float v2 = c2 + a2 * c1 + a3 * v3;
            c1 = 2.0f * v1 - c1;
            c2 = 2.0f * v2 - c2;
            const float low = v2, band = v1, high = x - k * v1 - v2;
            switch (type)
            {
                case FilterType::lp12: case FilterType::lp24: x = low; break;
                case FilterType::hp12: case FilterType::hp24: x = high; break;
                case FilterType::bandpass: x = band * k; break;   // Durchlass in der Mitte etwa 0 dB
                case FilterType::notch: x = low + high; break;
                case FilterType::off: break;
            }
        }
        return x;
    }

    //==============================================================================
    EnvParams Sampler::synced (const EnvParams& p, bool sync, double bpm)
    {
        if (! sync) return p;
        const float beat = (float) (60.0 / juce::jmax (20.0, bpm));   // Sekunden je Viertel; Werte gelten dann als Viertel
        EnvParams q = p;
        q.delay *= beat; q.attack *= beat; q.hold *= beat; q.decay *= beat; q.release *= beat;
        return q;
    }

    void Sampler::prepare (double sr, int)
    {
        sampleRate = sr;
        allNotesOff (true);
    }

    void Sampler::setSample (PlaySamplePtr s)
    {
        handover.publish (std::move (s));
    }

    void Sampler::allNotesOff (bool immediately)
    {
        for (auto& v : voices)
        {
            if (! v.active) continue;
            if (immediately) v.active = false;
            else if (gate) { v.keyDown = v.sustained = false; gateOff (v); }
            else { v.keyDown = v.sustained = false; for (auto& e : v.env) e.noteOff(); }
        }
        pedal = false;
        numHeld = 0;
        if (immediately) numActive.store (0);
    }

    void Sampler::render (juce::AudioBuffer<float>& out, int start, int numSamples, const juce::MidiBuffer& midi, const SamplerSettings& s)
    {
        const auto* item = handover.acquire();
        const PlaySample* smp = item != nullptr ? item->ptr.get() : nullptr;
        const juce::uint64 seq = item != nullptr ? item->seq : 0;
        gate = s.gate;

        auto* L = out.getWritePointer (0, start);
        auto* R = out.getWritePointer (out.getNumChannels() > 1 ? 1 : 0, start);
        juce::FloatVectorOperations::clear (L, numSamples);
        if (R != L) juce::FloatVectorOperations::clear (R, numSamples);

        int pos = 0;
        const auto renderUpTo = [&] (int until)
        {
            if (until <= pos) return;
            for (auto& v : voices)
                if (v.active && v.sample != nullptr)
                    renderVoice (v, L + pos, R + pos, until - pos, s);
            pos = until;
        };

        for (const auto meta : midi)
        {
            if (meta.samplePosition < start || meta.samplePosition >= start + numSamples) continue;
            renderUpTo (meta.samplePosition - start);
            const auto m = meta.getMessage();
            if (m.isNoteOn())
            {
                if (smp != nullptr && smp->data.getLength() > 0)
                    noteOn (m.getChannel(), m.getNoteNumber(), m.getVelocity(), s, *smp, seq);
            }
            else if (m.isNoteOff()) noteOff (m.getChannel(), m.getNoteNumber(), s, smp != nullptr && smp->data.getLength() > 0 ? smp : nullptr, seq);
            else if (m.isPitchWheel()) bend = juce::jlimit (-1.0f, 1.0f, (float) (m.getPitchWheelValue() - 8192) / 8192.0f);
            else if (m.isSustainPedalOn()) pedal = true;
            else if (m.isSustainPedalOff())
            {
                pedal = false;
                for (auto& v : voices)
                    if (v.active && v.sustained && ! v.keyDown) { v.sustained = false; release (v, s); }
            }
            else if (m.isAllNotesOff() || m.isAllSoundOff()) allNotesOff (m.isAllSoundOff());
            else if (m.isResetAllControllers()) { bend = 0.0f; pedal = false; }
        }
        renderUpTo (numSamples);

        if (R != L)
        {
            juce::FloatVectorOperations::multiply (L, s.gain, numSamples);
            juce::FloatVectorOperations::multiply (R, s.gain, numSamples);
        }
        else juce::FloatVectorOperations::multiply (L, s.gain, numSamples);

        juce::uint64 minSeq = seq;
        int active = 0;
        for (auto& v : voices)
            if (v.active) { ++active; minSeq = juce::jmin (minSeq, v.seq); }
        handover.release (minSeq);
        numActive.store (active);
    }

    void Sampler::noteOn (int channel, int note, int velocity, const SamplerSettings& s, const PlaySample& smp, juce::uint64 seq)
    {
        if (! s.mono)
        {
            numHeld = 0;
            startVoice (channel, note, velocity, s, smp, seq);
            return;
        }
        removeHeld (note);
        if (numHeld == (int) held.size()) removeHeld (held[0]);
        held[(size_t) numHeld++] = note;

        // Legato: läuft schon eine gehaltene Note, gleitet sie nur zur neuen Tonhöhe (Hüllkurven, LFOs und Sample laufen weiter)
        if (s.legato)
            if (auto* v = monoVoice(); v != nullptr && v->keyDown && v->sample == &smp)
            {
                legatoTo (*v, note, s);
                return;
            }
        startVoice (channel, note, velocity, s, smp, seq);
    }

    Sampler::Voice* Sampler::monoVoice()
    {
        Voice* best = nullptr;
        for (auto& v : voices)
            if (v.active && ! v.killing && (best == nullptr || v.age > best->age))
                best = &v;
        return best;
    }

    void Sampler::legatoTo (Voice& v, int note, const SamplerSettings& s)
    {
        // aktuelle Tonhöhe (inklusive laufendem Gleiten) als Startpunkt, damit es nicht springt
        const float now = (float) v.note + (v.glideLeft > 0 ? v.glideFrom * (float) v.glideLeft / (float) v.glideTotal : 0.0f);
        v.note = note;
        v.keyDown = true;
        v.sustained = false;
        if (s.glideMs > 0.5f && std::abs (now - (float) note) > 1.0e-4f)
        {
            v.glideFrom = now - (float) note;
            v.glideTotal = v.glideLeft = juce::jmax (1, (int) (s.glideMs * 0.001 * sampleRate));
        }
        else
            v.glideLeft = 0;
        lastNote = note;
    }

    void Sampler::removeHeld (int note)
    {
        int w = 0;
        for (int i = 0; i < numHeld; ++i)
            if (held[(size_t) i] != note)
                held[(size_t) w++] = held[(size_t) i];
        numHeld = w;
    }

    void Sampler::startVoice (int channel, int note, int velocity, const SamplerSettings& s, const PlaySample& smp, juce::uint64 seq)
    {
        for (auto& v : voices)
            if (v.active && v.note == note && v.channel == channel && (v.keyDown || v.sustained))
            {
                v.keyDown = v.sustained = false;
                v.killing = true;   // gleiche Taste neu: alte Stimme schnell ausblenden
            }

        int playing = 0;
        for (auto& v : voices) if (v.active && ! v.killing) ++playing;
        const int limit = s.mono ? 1 : juce::jlimit (1, maxVoices, s.polyphony);
        while (playing >= limit)
        {
            Voice* victim = nullptr;
            for (auto& v : voices)
                if (v.active && ! v.killing && (victim == nullptr || (v.amp().releasing() && ! victim->amp().releasing())
                                                || (v.amp().releasing() == victim->amp().releasing() && v.age < victim->age)))
                    victim = &v;
            if (victim == nullptr) break;
            victim->killing = true;
            --playing;
        }

        Voice* voice = nullptr;
        for (auto& v : voices) if (! v.active) { voice = &v; break; }
        if (voice == nullptr) return;

        *voice = Voice();
        voice->active = true;
        voice->keyDown = true;
        voice->note = note;
        voice->velocity = velocity;
        voice->channel = channel;
        voice->sample = &smp;
        voice->seq = seq;
        voice->age = ageCounter++;
        const float vel = (float) velocity / 127.0f;
        voice->velGain = 1.0f - s.velocitySens + s.velocitySens * vel * vel;
        for (int e = 0; e < 3; ++e)
        {
            auto ep = synced (s.env[(size_t) e], s.envSync[(size_t) e], s.bpm);
            if (e == 0 && s.declickMs > 0.0f)
            {
                // Declick: Lautstärke-Hüllkurve nie ganz ohne Attack/Release (0 ms wäre ein Sprung)
                const float minSec = s.declickMs * 0.001f;
                ep.attack = juce::jmax (ep.attack, minSec);
                ep.release = juce::jmax (ep.release, minSec);
            }
            voice->env[(size_t) e].start (ep, sampleRate);
        }
        if (s.declickMs > 0.0f)
            voice->fadeInTotal = voice->fadeInLeft = juce::jmax (1, (int) (s.declickMs * 0.001 * sampleRate));
        if (s.glideMs > 0.5f && lastNote >= 0 && lastNote != note)
        {
            voice->glideFrom = (float) (lastNote - note);
            voice->glideTotal = voice->glideLeft = juce::jmax (1, (int) (s.glideMs * 0.001 * sampleRate));
        }
        lastNote = note;
    }

    void Sampler::noteOff (int channel, int note, const SamplerSettings& s, const PlaySample* smp, juce::uint64 seq)
    {
        if (s.mono)
        {
            const bool wasTop = numHeld > 0 && held[(size_t) numHeld - 1] == note;
            removeHeld (note);
            // die gespielte Taste losgelassen, andere noch gehalten: zurück zur zuletzt gehaltenen
            if (wasTop && numHeld > 0 && ! pedal)
                if (auto* v = monoVoice(); v != nullptr && v->keyDown && v->note == note)
                {
                    const int back = held[(size_t) numHeld - 1];
                    if (s.legato) { legatoTo (*v, back, s); return; }
                    if (smp != nullptr) { startVoice (channel, back, v->velocity, s, *smp, seq); return; }
                }
        }
        for (auto& v : voices)
            if (v.active && v.note == note && v.channel == channel && v.keyDown)
            {
                v.keyDown = false;
                if (pedal) v.sustained = true;
                else release (v, s);
            }
    }

    void Sampler::release (Voice& v, const SamplerSettings& s)
    {
        // Gate: sofort aus (nur die Declick-Blende), auch bei One-Shot
        if (s.gate) { gateOff (v); return; }
        // One-Shot spielt durch wie ein Drum-Sample; sonst gehen alle Hüllkurven in den Release
        if (v.sample != nullptr && v.sample->mode == PlayMode::oneShot)
            return;
        for (auto& e : v.env) e.noteOff();
    }

    void Sampler::gateOff (Voice& v)
    {
        if (! v.killing) v.killGain = 1.0f;
        v.killing = v.gateKill = true;
    }

    void Sampler::renderVoice (Voice& v, float* L, float* R, int n, const SamplerSettings& s)
    {
        const auto& smp = *v.sample;
        const auto& d = smp.data;
        const int len = d.getLength();
        const bool loop = smp.hasLoop();
        const float killStep = 1.0f / (float) juce::jmax (1.0, sampleRate * juce::jmax (0.005, s.declickMs * 0.001));
        // Gate: genau die Declick-Zeit (mindestens 1 ms gegen Knacken)
        const float gateStep = 1.0f / (float) juce::jmax (1.0, sampleRate * juce::jmax (0.001, s.declickMs * 0.001));
        constexpr int control = 16;
        const float endFade = s.declickMs > 0.0f ? (float) (s.declickMs * 0.001 * sampleRate) : 0.0f;   // Ausblenden vor dem Sample-Ende
        float rampL = 0.0f, rampR = 0.0f;   // Änderung je Sample bis zum nächsten Steuerwert (Lautstärke × Panorama je Kanal)

        // aktive Modulationen einmal sammeln
        struct Active { int src, tgt; float amt; };
        std::array<Active, maxModSlots> mods {};
        int numMods = 0;
        for (auto& m : s.mods)
            if (m.source >= 0 && m.target >= 0 && m.amount != 0.0f && m.source < (int) ModSource::count && m.target < (int) ModTarget::count)
                mods[(size_t) numMods++] = { m.source, m.target, m.amount };

        unsigned used = 0;
        for (int m = 0; m < numMods; ++m) used |= 1u << mods[(size_t) m].src;
        const bool useE2 = (used & (1u << (int) ModSource::env2)) != 0, useE3 = (used & (1u << (int) ModSource::env3)) != 0;
        std::array<double, 3> lfoInc {};
        std::array<bool, 3> useLfo {};
        for (int lf = 0; lf < 3; ++lf)
        {
            const auto& lp = s.lfo[(size_t) lf];
            useLfo[(size_t) lf] = (used & (1u << ((int) ModSource::lfo1 + lf))) != 0;
            lfoInc[(size_t) lf] = (lp.sync ? s.bpm / 60.0 / juce::jmax (0.0625, (double) lp.beats) : (double) lp.rateHz) / sampleRate;
        }
        const float keyValue = (float) (v.note - 60) / 64.0f;
        const float velValue = (float) v.velocity / 127.0f;
        const bool filterOn = s.filter.type != FilterType::off;

        double ratio = 1.0;
        float outL = v.lastPanL, outR = v.lastPanR, drive = s.filter.drive;   // laufende Werte der Rampe
        std::array<float, (size_t) ModSource::count> src {};

        for (int i = 0; i < n; ++i)
        {
            // Hüllkurven laufen je Sample, LFO-Phasen auch
            const float ampEnv = v.env[0].next();
            const float e2 = useE2 ? v.env[1].next() : 0.0f, e3 = useE3 ? v.env[2].next() : 0.0f;

            if ((i % control) == 0)
            {
                // Quellen
                src[(size_t) ModSource::env1] = ampEnv;
                src[(size_t) ModSource::env2] = e2;
                src[(size_t) ModSource::env3] = e3;
                for (int l = 0; l < 3; ++l)
                {
                    if (! useLfo[(size_t) l]) continue;
                    const auto& lp = s.lfo[(size_t) l];
                    const double ph = v.lfoPhase[(size_t) l];
                    float val = 0.0f;
                    switch (lp.shape)
                    {
                        case LfoShape::sine:     val = (float) std::sin (juce::MathConstants<double>::twoPi * ph); break;
                        case LfoShape::triangle: val = (float) (1.0 - 4.0 * std::abs (ph - 0.5)); break;   // -1..1, Start bei -1
                        case LfoShape::square:   val = ph < 0.5 ? 1.0f : -1.0f; break;
                        case LfoShape::custom:
                            if (lp.table != nullptr)
                            {
                                const double fi = ph * lfoTableSize;
                                const int i0 = juce::jlimit (0, lfoTableSize - 1, (int) fi);
                                const float fr = (float) (fi - i0);
                                val = (*lp.table)[(size_t) i0] + fr * ((*lp.table)[(size_t) i0 + 1] - (*lp.table)[(size_t) i0]);
                            }
                            break;
                    }
                    const float t = (float) v.lfoAge / (float) sampleRate;
                    float fade = t < lp.delay ? 0.0f : (lp.attack > 0.0f ? juce::jmin (1.0f, (t - lp.delay) / lp.attack) : 1.0f);
                    src[(size_t) ModSource::lfo1 + (size_t) l] = val * fade * lp.depth;
                }
                src[(size_t) ModSource::velocity] = velValue;
                src[(size_t) ModSource::key] = keyValue;

                // Ziele
                float volume = 1.0f, pan = s.pan, cents = 0.0f, cutOct = 0.0f, reso = s.filter.resonance;
                drive = s.filter.drive;
                for (int m = 0; m < numMods; ++m)
                {
                    const float x = src[(size_t) mods[(size_t) m].src] * mods[(size_t) m].amt;
                    switch ((ModTarget) mods[(size_t) m].tgt)
                    {
                        case ModTarget::volume:    volume *= juce::jmax (0.0f, 1.0f + x); break;
                        case ModTarget::pan:       pan += x; break;
                        case ModTarget::pitch:     cents += x * 1200.0f; break;   // Stärke 100 % = eine Oktave
                        case ModTarget::cutoff:    cutOct += x * 8.0f; break;     // Stärke 100 % = acht Oktaven
                        case ModTarget::resonance: reso += x; break;
                        case ModTarget::drive:     drive += x; break;
                        default: break;
                    }
                }
                // Lautstärke und Panorama gleiten über den Steuerblock (sonst Stufen alle 16 Samples = Knistern)
                float targetL = 1.0f, targetR = 1.0f;
                panGains (pan, targetL, targetR);
                if (v.lastGain < 0.0f) { v.lastGain = 0.0f; outL = volume * targetL; outR = volume * targetR; }
                const float steps = (float) juce::jmin (control, n - i);
                rampL = (volume * targetL - outL) / steps;
                rampR = (volume * targetR - outR) / steps;

                // Tonhöhe mit Glide
                float glide = 0.0f;
                if (v.glideLeft > 0)
                    glide = v.glideFrom * (float) v.glideLeft / (float) v.glideTotal;
                const int semis = s.keyTrack ? v.note - smp.rootNote : 0;
                const double totalCents = (semis + glide) * 100.0 + smp.fineCents + s.pitchCents + bend * s.bendRange * 100.0 + cents;
                ratio = std::pow (2.0, totalCents / 1200.0) * smp.sampleRate / sampleRate;

                if (filterOn)
                {
                    const float keyOct = s.filter.keyTrack * (float) (v.note - 60) / 12.0f;
                    v.filter.set (s.filter.cutoff * std::pow (2.0f, cutOct + keyOct), reso, sampleRate);
                }

                if (i == 0)
                    for (size_t q = 0; q < src.size(); ++q) display[q].store (src[q]);
            }

            float l, r;
            if (s.eco) Interpolator::hermiteStereo (d, v.pos, l, r);
            else       Interpolator::sincStereo (d, v.pos, l, r);

            if (filterOn)
            {
                if (drive > 0.001f)
                {
                    // schnelle tanh-Näherung (Padé), normiert auf die Verstärkung
                    const float dg = 1.0f + 9.0f * juce::jlimit (0.0f, 1.0f, drive);
                    const auto th = [] (float x) { x = juce::jlimit (-3.0f, 3.0f, x); const float x2 = x * x; return x * (27.0f + x2) / (27.0f + 9.0f * x2); };
                    const float norm = 1.0f / th (dg);
                    l = th (l * dg) * norm;
                    r = th (r * dg) * norm;
                }
                l = v.filter.process (l, 0, s.filter.type);
                r = v.filter.process (r, 1, s.filter.type);
            }

            outL += rampL;
            outR += rampR;
            float g = v.velGain * ampEnv;
            if (v.fadeInLeft > 0)   // Declick: der Startpunkt liegt selten auf einem Nulldurchgang
            {
                g *= 1.0f - (float) v.fadeInLeft / (float) v.fadeInTotal;
                --v.fadeInLeft;
            }
            if (endFade > 0.0f && ! loop && (len - 1 - v.pos) < endFade * ratio)   // Declick: vor dem Ende ausblenden statt abschneiden
                g *= juce::jmax (0.0f, (float) ((len - 1 - v.pos) / (endFade * ratio)));
            if (v.killing)
            {
                v.killGain -= v.gateKill ? juce::jmax (killStep, gateStep) : killStep;
                if (v.killGain <= 0.0f) { v.active = false; return; }
                g *= v.killGain;
            }
            L[i] += l * g * outL;
            R[i] += r * g * outR;

            for (int lf = 0; lf < 3; ++lf)
                if (useLfo[(size_t) lf])
                {
                    auto& ph = v.lfoPhase[(size_t) lf];
                    ph += lfoInc[(size_t) lf];
                    if (ph >= 1.0) ph -= 1.0;
                }
            ++v.lfoAge;
            if (v.glideLeft > 0) --v.glideLeft;

            v.pos += ratio * v.dir;
            if (loop)
            {
                if (smp.mode == PlayMode::loop)
                {
                    if (v.pos >= smp.loopEnd) v.pos -= (double) (smp.loopEnd - smp.loopStart);
                }
                else   // Ping-Pong
                {
                    if (v.dir > 0 && v.pos >= smp.loopEnd - 1) { v.pos = 2.0 * (smp.loopEnd - 1) - v.pos; v.dir = -1; }
                    else if (v.dir < 0 && v.pos <= smp.loopStart) { v.pos = 2.0 * smp.loopStart - v.pos; v.dir = 1; }
                }
            }
            if (v.pos >= len || v.pos < 0.0 || v.amp().done())
            {
                v.active = false;
                return;
            }
        }
        v.lastPanL = outL;   // Rampe läuft im nächsten Block weiter
        v.lastPanR = outR;
    }
}
