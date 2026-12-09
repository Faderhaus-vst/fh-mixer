// PB Mixer 2 - Messprogramm (Etappe 1: Sound-Quellen, Bearbeiten, Sampler, Speichern/Laden).
#include "MixerProcessor.h"
#include "BakeStore.h"
#include "PbTest.h"

using namespace juce;
using namespace mixer;

// Der Editor gehört nicht zum Test
AudioProcessorEditor* MixerProcessor::createEditor() { return nullptr; }
std::unique_ptr<DocumentWindow> createPluginWindow (AudioPluginInstance&, const String&, std::function<void()>) { return nullptr; }

namespace
{
    constexpr double sr = 48000.0;
    constexpr int bs = 512;

    double frequency (const AudioBuffer<float>& b, int from, int to, double rate = sr)
    {
        double mean = 0.0;
        for (int i = from; i < to; ++i) mean += b.getSample (0, i);
        mean /= jmax (1, to - from);
        int crossings = 0, first = -1, last = -1;
        for (int i = from + 1; i < to; ++i)
            if ((b.getSample (0, i - 1) - mean) < 0.0 && (b.getSample (0, i) - mean) >= 0.0)
            {
                if (first < 0) first = i;
                last = i;
                ++crossings;
            }
        return crossings > 1 ? (crossings - 1) * rate / (double) (last - first) : 0.0;
    }

    double rms (const AudioBuffer<float>& b, int from = 0, int to = -1)
    {
        if (to < 0) to = b.getNumSamples();
        double s = 0.0;
        for (int i = from; i < to; ++i) s += (double) b.getSample (0, i) * b.getSample (0, i);
        return std::sqrt (s / jmax (1, to - from));
    }
    double db (double x) { return 20.0 * std::log10 (jmax (1.0e-12, x)); }

    Sound sine (double hz, double seconds, double rate, float amp = 0.5f)
    {
        Sound s;
        s.sampleRate = rate;
        s.audio.setSize (2, (int) (seconds * rate));
        for (int i = 0; i < s.length(); ++i)
        {
            const float v = amp * (float) std::sin (MathConstants<double>::twoPi * hz * i / rate);
            s.audio.setSample (0, i, v);
            s.audio.setSample (1, i, v);
        }
        return s;
    }

    File writeSine (const File& dir, const String& name, double hz, double seconds, double rate = sr)
    {
        const auto s = sine (hz, seconds, rate);
        const auto f = dir.getChildFile (name);
        String err;
        BakeStore::writeAudio (f, s.audio, s.length(), rate, err);
        return f;
    }

    void setParam (MixerProcessor& p, const String& pid, float value)
    {
        auto* param = p.params.getParameter (pid);
        param->setValueNotifyingHost (param->convertTo0to1 (value));
    }

    std::unique_ptr<MixerProcessor> makeProcessor (const File& dir)
    {
        auto p = std::make_unique<MixerProcessor>();
        p->setFoldersForTest (dir.getChildFile ("Sounds"), dir.getChildFile ("Export"));
        p->setPlayConfigDetails (0, 2, sr, bs);
        p->prepareToPlay (sr, bs);
        return p;
    }

    AudioBuffer<float> play (MixerProcessor& p, int note, int onSamples, int total)
    {
        AudioBuffer<float> out (2, total);
        out.clear();
        for (int start = 0; start < total; start += bs)
        {
            const int n = jmin (bs, total - start);
            AudioBuffer<float> block (2, n);
            MidiBuffer midi;
            if (start == 0 && note >= 0) midi.addEvent (MidiMessage::noteOn (1, note, (uint8) 127), 0);
            if (note >= 0 && onSamples >= start && onSamples < start + n) midi.addEvent (MidiMessage::noteOff (1, note), onSamples - start);
            p.processBlock (block, midi);
            out.copyFrom (0, start, block, 0, 0, n);
            out.copyFrom (1, start, block, 1, 0, n);
        }
        return out;
    }

    void silence (MixerProcessor& p) { play (p, -1, 0, (int) (2.0 * sr)); }

    /** Test-Effekt: Gain, gemeldete Latenz, versteckte Verzögerung, optional ein Echo (Ausklang). Zählt Aufrufe. */
    class TestFx : public AudioPluginInstance
    {
    public:
        TestFx (float gainToUse, int reportedDelay, int hiddenDelay = 0, float echo = 0.0f)
            : AudioPluginInstance (BusesProperties().withInput ("In", AudioChannelSet::stereo(), true).withOutput ("Out", AudioChannelSet::stereo(), true)),
              gain (gainToUse), reported (reportedDelay), hidden (hiddenDelay), echoGain (echo) {}
        std::atomic<int> calls { 0 };
        const String getName() const override { return "TestFx"; }
        void fillInPluginDescription (PluginDescription& d) const override
        {
            d.name = "TestFx"; d.pluginFormatName = "Test"; d.fileOrIdentifier = "test:fx"; d.isInstrument = false;
            d.numInputChannels = d.numOutputChannels = 2;
        }
        void prepareToPlay (double rate, int) override
        {
            setLatencySamples (reported);
            const int d = reported + hidden;
            for (auto& b : buf) b.assign ((size_t) d + 1, 0.0f);
            for (auto& e : echoBuf) e.assign ((size_t) (rate * 0.1), 0.0f);
            pos = epos = 0;
        }
        void releaseResources() override {}
        void reset() override
        {
            for (auto& b : buf) std::fill (b.begin(), b.end(), 0.0f);
            for (auto& e : echoBuf) std::fill (e.begin(), e.end(), 0.0f);
            pos = epos = 0;
        }
        void processBlock (AudioBuffer<float>& b, MidiBuffer&) override
        {
            ++calls;
            const int d = reported + hidden;
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                for (int ch = 0; ch < 2; ++ch)
                {
                    float x = b.getSample (ch, i) * gain;
                    if (echoGain > 0.0f && ! echoBuf[(size_t) ch].empty())
                    {
                        auto& e = echoBuf[(size_t) ch];
                        const float y = x + echoGain * e[(size_t) epos];
                        e[(size_t) epos] = y;
                        x = y;
                    }
                    auto& line = buf[(size_t) ch];
                    line[(size_t) pos] = x;
                    b.setSample (ch, i, line[(size_t) ((pos + 1) % (d + 1))]);
                }
                pos = (pos + 1) % (d + 1);
                if (! echoBuf[0].empty()) epos = (epos + 1) % (int) echoBuf[0].size();
            }
        }
        using AudioProcessor::processBlock;
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        double getTailLengthSeconds() const override { return echoGain > 0.0f ? 2.0 : 0.0; }
        AudioProcessorEditor* createEditor() override { return nullptr; }
        bool hasEditor() const override { return false; }
        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram (int) override {}
        const String getProgramName (int) override { return {}; }
        void changeProgramName (int, const String&) override {}
        void getStateInformation (MemoryBlock&) override {}
        void setStateInformation (const void*, int) override {}
    private:
        float gain;
        int reported, hidden;
        float echoGain;
        std::array<std::vector<float>, 2> buf, echoBuf;
        int pos = 0, epos = 0;
    };

    AudioBuffer<float> sampler (PlaySamplePtr smp, int note, int holdSamples, int total, SamplerSettings s = {})
    {
        int len = 0;
        auto out = MixerProcessor::renderOffline (smp, { { 0, MidiMessage::noteOn (1, note, (uint8) 127) }, { holdSamples, MidiMessage::noteOff (1, note) } },
                                                  holdSamples, sr, s, len);
        AudioBuffer<float> r (2, total);
        r.clear();
        for (int ch = 0; ch < 2; ++ch) r.copyFrom (ch, 0, out, ch, 0, jmin (total, len));
        return r;
    }
}

int main()
{
    ScopedJuceInitialiser_GUI gui;
    pbtest::Report r ("PB Mixer 2 - Etappen 1 bis 4");
    const auto dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("PbMixer2Test_" + String (Time::currentTimeMillis()));
    dir.createDirectory();

    //--- Laden ---------------------------------------------------------------------------------
    {
        const auto f = writeSine (dir, "sinus440.wav", 440.0, 1.0, 44100.0);
        String err;
        auto s = SoundTools::load (f, err);
        r.check (s != nullptr && s->length() == 44100 && std::abs (s->sampleRate - 44100.0) < 0.5, "WAV laden (44,1 kHz, 1 s)");
        r.check (! SoundTools::load (dir.getChildFile ("gibtsnicht.wav"), err) && err.isNotEmpty(), "fehlende Datei: Fehlermeldung");
        r.check (SoundTools::canLoad (File ("x.mp3")) && SoundTools::canLoad (File ("x.flac")) && ! SoundTools::canLoad (File ("x.txt")), "Formate WAV/AIFF/FLAC/OGG/MP3");
    }

    //--- Bearbeiten ----------------------------------------------------------------------------
    {
        const auto src = sine (440.0, 1.0, 44100.0);
        StageSettings st;
        auto e = SoundTools::edit (src, st, sr);
        r.check (std::abs (e.sound.length() - 48000) <= 1 && std::abs (frequency (e.sound.audio, 1000, 40000) - 440.0) < 0.5,
                 "44,1 -> 48 kHz: Länge und Tonhöhe bleiben (" + String (frequency (e.sound.audio, 1000, 40000), 2) + " Hz)");
        st.start = 0.25; st.end = 0.75;
        e = SoundTools::edit (src, st, sr);
        r.check (std::abs (e.sound.length() - 24000) <= 2, "Ausschnitt 25..75 % = 0,5 s");
        st = {};
        st.octave = 1;
        e = SoundTools::edit (src, st, sr);
        r.check (std::abs (e.sound.length() - 24000) <= 2 && std::abs (frequency (e.sound.audio, 500, 20000) - 880.0) < 1.0, "Oktave +1: halbe Länge, 880 Hz");
        st.octave = 0; st.cents = 100.0;
        e = SoundTools::edit (src, st, sr);
        r.check (std::abs (frequency (e.sound.audio, 500, 40000) - 440.0 * std::pow (2.0, 1.0 / 12.0)) < 1.0, "Cent +100 = ein Halbton");
        st = {};
        st.levelDb = -6.0f; st.invert = true;
        e = SoundTools::edit (src, st, sr);
        const auto ref = SoundTools::edit (src, {}, sr);
        r.check (std::abs (db (rms (e.sound.audio)) - db (rms (ref.sound.audio)) + 6.0) < 0.05 && e.sound.audio.getSample (0, 100) * ref.sound.audio.getSample (0, 100) < 0.0f,
                 "Pegel -6 dB und Polarität");
        st = {};
        st.fadeInMs = 100.0; st.fadeOutMs = 100.0;
        e = SoundTools::edit (src, st, sr);
        r.check (std::abs (e.sound.audio.getSample (0, 10)) < 0.01f && rms (e.sound.audio, 47000, 48000) < 0.02 && rms (e.sound.audio, 20000, 28000) > 0.3,
                 "Ein- und Ausblenden");

        // Herunterrechnen ohne Aliasing: 18 kHz bei Oktave +1 (Faktor 0,5) muss weg sein
        const auto high = sine (18000.0, 1.0, sr);
        StageSettings up;
        up.octave = 1;
        const auto eh = SoundTools::edit (high, up, sr);
        r.check (db (rms (eh.sound.audio, 1000, 20000)) < -50.0, "Resampling ohne Aliasing (18 kHz eine Oktave hoch: "
                 + String (db (rms (eh.sound.audio, 1000, 20000)), 1) + " dBFS)");
    }

    //--- Verbrauchen: One-Shot, Loop, Ping-Pong -------------------------------------------------
    {
        Sound ramp;
        ramp.sampleRate = sr;
        ramp.audio.setSize (2, 1000);
        for (int i = 0; i < 1000; ++i) { ramp.audio.setSample (0, i, i / 1000.0f); ramp.audio.setSample (1, i, i / 1000.0f); }
        StageSettings st;
        st.loopStart = 0.5; st.loopEnd = 1.0; st.crossfadeMs = 0.0;
        st.mode = PlayMode::oneShot;
        auto e = SoundTools::edit (ramp, st, sr);
        auto c = SoundTools::consume (e, 3000, 0.0);
        r.check (c.getSample (0, 999) > 0.99f && c.getSample (0, 1500) == 0.0f, "One-Shot: einmal, dann Stille");
        st.mode = PlayMode::loop;
        e = SoundTools::edit (ramp, st, sr);
        c = SoundTools::consume (e, 3000, 0.0);
        r.check (std::abs (c.getSample (0, 1000) - 0.5f) < 0.01f && std::abs (c.getSample (0, 1600) - 0.6f) < 0.01f, "Loop: springt zum Loop-Start");
        st.mode = PlayMode::pingPong;
        e = SoundTools::edit (ramp, st, sr);
        c = SoundTools::consume (e, 3000, 0.0);
        r.check (c.getSample (0, 1100) < c.getSample (0, 1000) && c.getSample (0, 1600) > c.getSample (0, 1500), "Ping-Pong: vor und zurück");
    }

    //--- Grundton -------------------------------------------------------------------------------
    {
        const auto a3 = sine (220.0, 1.0, sr);
        const auto c4 = sine (261.63, 1.0, sr);
        r.check (SoundTools::detectRootNote (a3) == 57 && SoundTools::detectRootNote (c4) == 60,
                 "Grundton erkennen: 220 Hz = " + noteName (SoundTools::detectRootNote (a3)) + ", 261,6 Hz = " + noteName (SoundTools::detectRootNote (c4)));
        Sound noise;
        noise.sampleRate = sr;
        noise.audio = pbtest::noise (1.0, sr, 0.5f);
        r.check (SoundTools::detectRootNote (noise) < 0, "Rauschen: kein Grundton");
    }

    //--- Hüllkurve -------------------------------------------------------------------------------
    {
        Envelope env;
        EnvParams p;
        p.attack = 0.01f; p.decay = 0.1f; p.sustain = 0.5f; p.release = 0.05f;
        env.start (p, sr);
        float atAttack = 0.0f, atSustain = 0.0f;
        for (int i = 0; i < (int) (0.3 * sr); ++i)
        {
            const float v = env.next();
            if (i == (int) (0.01 * sr) - 1) atAttack = v;
            atSustain = v;
        }
        env.noteOff();
        int rel = 0;
        while (! env.done() && rel < (int) sr) { env.next(); ++rel; }
        r.check (atAttack > 0.99f && std::abs (atSustain - 0.5f) < 1.0e-4f && std::abs (rel - (int) (0.05 * sr)) < 3, "Hüllkurve: Attack, Sustain, Release");
        r.check (Envelope::shape (0.5f, 1.0f) > 0.9f && Envelope::shape (0.5f, -1.0f) < 0.1f && std::abs (Envelope::shape (0.5f, 0.0f) - 0.5f) < 1.0e-6f, "Spannung formt die Kurve");
    }

    //--- Ordner der alten Version übernehmen ------------------------------------------------------
    {
        const auto base = File::getSpecialLocation (File::tempDirectory).getChildFile ("PbMixerMigrate_" + String (Time::currentTimeMillis()));
        const auto oldDir = base.getChildFile ("old").getChildFile ("PB Mixer"), newDir = base.getChildFile ("new").getChildFile ("FH Mixer");
        oldDir.getChildFile ("Sounds").createDirectory();
        oldDir.getChildFile ("Sounds").getChildFile ("a.wav").replaceWithText ("x");
        const bool moved = BakeStore::migrateFolder (oldDir, newDir);
        r.check (moved && newDir.getChildFile ("Sounds").getChildFile ("a.wav").existsAsFile() && ! oldDir.exists(),
                 "Migration: alter Ordner wird übernommen");
        oldDir.createDirectory();
        r.check (! BakeStore::migrateFolder (oldDir, newDir) && newDir.getChildFile ("Sounds").getChildFile ("a.wav").existsAsFile(),
                 "Migration: vorhandener neuer Ordner bleibt unberührt");
        base.deleteRecursively();
    }

    //--- Sampler ---------------------------------------------------------------------------------
    {
        StageSettings st;
        auto e = SoundTools::edit (sine (440.0, 1.0, sr), st, sr);
        auto smp = PlaySample::from (e, 69, 0.0);
        auto out = sampler (smp, 69, 4800, (int) (1.5 * sr));
        r.check (rms (out, 40000, 46000) > 0.1 && rms (out, 49000, 60000) < 1.0e-6, "One-Shot spielt trotz Note-Off ganz durch");
        {
            // Gate: Note-Off (und All-Notes-Off) bricht ab, nur die Declick-Blende, auch bei One-Shot
            SamplerSettings g;
            g.gate = true;
            g.declickMs = 3.0f;
            const int fade = (int) std::ceil (0.003 * sr) + 1;
            int len = 0;
            auto gated = MixerProcessor::renderOffline (smp, { { 0, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 4800, MidiMessage::noteOff (1, 69) } },
                                                        24000, sr, g, len);
            r.check (rms (gated, 2000, 4700) > 0.1 && rms (gated, 4800 + fade, 20000) < 1.0e-6,
                     "Gate: One-Shot endet " + String (fade) + " Samples (Declick) nach Note-Off");
            auto allOff = MixerProcessor::renderOffline (smp, { { 0, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 4800, MidiMessage::allNotesOff (1) } },
                                                         24000, sr, g, len);
            r.check (rms (allOff, 2000, 4700) > 0.1 && rms (allOff, 4800 + fade, 20000) < 1.0e-6, "Gate: All-Notes-Off beendet sofort");
            StageSettings loopSt;
            loopSt.mode = PlayMode::loop;
            auto loopSmp = PlaySample::from (SoundTools::edit (sine (440.0, 1.0, sr), loopSt, sr), 69, 0.0);
            g.amp.release = 0.5f;   // langer Release: Gate ignoriert ihn
            auto looped = MixerProcessor::renderOffline (loopSmp, { { 0, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 4800, MidiMessage::noteOff (1, 69) } },
                                                         24000, sr, g, len);
            r.check (rms (looped, 2000, 4700) > 0.1 && rms (looped, 4800 + fade, 20000) < 1.0e-6, "Gate: Loop endet sofort statt Release");
            g.gate = false;
            auto released = MixerProcessor::renderOffline (loopSmp, { { 0, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 4800, MidiMessage::noteOff (1, 69) } },
                                                           24000, sr, g, len);
            r.check (rms (released, 4800 + fade, 9600) > 0.01, "Gate aus: Loop klingt mit Release aus wie bisher");
        }
        out = sampler (smp, 81, 48000, 48000);
        r.check (std::abs (frequency (out, 1000, 20000) - 880.0) < 1.0, "Taste +12: 880 Hz");
        SamplerSettings fixedPitch;
        fixedPitch.keyTrack = false;
        out = sampler (smp, 81, 48000, 30000, fixedPitch);
        r.check (std::abs (frequency (out, 1000, 20000) - 440.0) < 0.5, "Taste folgt aus: immer der Grundton");

        st.mode = PlayMode::loop; st.loopStart = 0.5; st.loopEnd = 0.9;
        e = SoundTools::edit (sine (440.0, 1.0, sr), st, sr);
        smp = PlaySample::from (e, 69, 0.0);
        out = sampler (smp, 69, (int) (3.0 * sr), (int) (3.5 * sr));
        r.check (rms (out, (int) (2.5 * sr), (int) (2.9 * sr)) > 0.3 && rms (out, (int) (3.2 * sr), (int) (3.5 * sr)) < 1.0e-5, "Loop hält, solange die Taste gedrückt ist, dann Release");
        st.mode = PlayMode::pingPong;
        e = SoundTools::edit (sine (440.0, 1.0, sr), st, sr);
        smp = PlaySample::from (e, 69, 0.0);
        out = sampler (smp, 69, (int) (3.0 * sr), (int) (3.5 * sr));
        r.check (rms (out, (int) (2.5 * sr), (int) (2.9 * sr)) > 0.2 && pbtest::allFinite (out), "Ping-Pong hält");

        // CPU: 16 Stimmen, 10 s
        st.mode = PlayMode::loop;
        smp = PlaySample::from (SoundTools::edit (sine (440.0, 1.0, sr), st, sr), 60, 0.0);
        std::vector<std::pair<int, MidiMessage>> ev;
        for (int k = 0; k < 16; ++k) ev.push_back ({ 0, MidiMessage::noteOn (1, 48 + k, (uint8) 100) });
        int len = 0;
        const auto t0 = Time::getMillisecondCounterHiRes();
        MixerProcessor::renderOffline (smp, ev, (int) (10.0 * sr), sr, {}, len);
        const double ms = Time::getMillisecondCounterHiRes() - t0;
        r.check (ms < 10000.0 * 0.04, "CPU: 16 Stimmen, 10 s in " + String (ms, 0) + " ms (" + String (ms / 100.0, 2) + " % Echtzeit)");
    }

    //--- Processor: Quellen, Bearbeiten, Wiedergabe ----------------------------------------------
    auto p = makeProcessor (dir);
    {
        String err;
        const auto fa = writeSine (dir, "a440.wav", 440.0, 1.0);
        const auto fb = writeSine (dir, "b660.wav", 660.0, 2.0);
        r.check (p->loadSource (stageA, fa, err), "Slot A: Datei laden" + (err.isEmpty() ? String() : " - " + err));
        setParam (*p, id::rRoot, 69.0f);
        p->waitForIdle (20000);
        r.check (p->playSample() != nullptr && p->sourceName (stageA) == "a440", "Ergebnis entsteht aus A");
        r.check (p->soundsFolder().getNumberOfChildFiles (File::findFiles, "*_a440.wav") == 1, "Quell-Datei in den Sounds-Ordner kopiert");
        auto out = play (*p, 69, 24000, 30000);
        r.check (std::abs (frequency (out, 2000, 20000) - 440.0) < 0.5, "Grundton A spielt 440 Hz");

        setParam (*p, id::stage (stageA, id::octave), 1.0f);
        p->waitForIdle (20000);
        silence (*p);
        out = play (*p, 69, 20000, 20000);
        r.check (std::abs (frequency (out, 2000, 18000) - 880.0) < 1.0, "A Oktave +1 -> 880 Hz");
        setParam (*p, id::stage (stageA, id::octave), 0.0f);

        r.check (p->loadSource (stageB, fb, err), "Slot B laden");
        p->waitForIdle (20000);
        const auto res = p->edited (stageR);
        r.check (res != nullptr && std::abs (res->sound.seconds() - 2.0) < 0.01, "Länge automatisch: die längere Quelle (2 s)");
        setParam (*p, id::rLength, 0.5f);
        p->waitForIdle (20000);
        r.check (p->edited (stageR) != nullptr && std::abs (p->edited (stageR)->sound.seconds() - 0.5) < 0.01, "Ergebnis bestimmt die Länge (0,5 s)");
        setParam (*p, id::rLength, 0.0f);
        setParam (*p, id::bOn, 0.0f);
        p->waitForIdle (20000);
        r.check (p->edited (stageR) != nullptr && std::abs (p->edited (stageR)->sound.seconds() - 1.0) < 0.01, "B aus: Ergebnis = A");
        setParam (*p, id::bOn, 1.0f);
        p->waitForIdle (20000);

        // Vorhören: jede Stufe einzeln auf der Tastatur
        r.check (p->renderPhase() == MixerProcessor::RenderPhase::idle && p->renderProgress() == 0.0f && p->isPlayable(), "Rechnen fertig: Phase leer, spielbar");
        p->setListenStage (stageB);
        silence (*p);
        out = play (*p, 69, 20000, 20000);
        const bool soloB = p->listenStage() == stageB && std::abs (frequency (out, 2000, 18000) - 660.0) < 1.0;
        p->setListenStage (stageA);
        silence (*p);
        out = play (*p, 69, 20000, 20000);
        const bool soloA = p->listenStage() == stageA && std::abs (frequency (out, 2000, 18000) - 440.0) < 1.0;
        r.check (soloA && soloB, "Vorhören: Solo A spielt 440 Hz, Solo B 660 Hz");
        {
            String e;
            const auto f = p->exportResult (e);   // Solo A (1 s) aktiv, das Ergebnis ist 2 s lang
            const auto back = SoundTools::load (f, e);
            r.check (back != nullptr && p->edited (stageR) != nullptr && std::abs (back->seconds() - p->edited (stageR)->sound.seconds()) < 0.01
                         && back->seconds() > 1.5, "Vorhören: Export bleibt beim Ergebnis");
            f.deleteFile();
        }
        setParam (*p, id::stage (stageA, id::octave), 1.0f);   // neu rechnen während Solo A: Solo bleibt
        p->waitForIdle (20000);
        silence (*p);
        out = play (*p, 69, 20000, 20000);
        r.check (p->listenStage() == stageA && std::abs (frequency (out, 2000, 18000) - 880.0) < 1.0, "Vorhören: Solo bleibt nach dem Neu-Rechnen");
        setParam (*p, id::stage (stageA, id::octave), 0.0f);
        p->setListenStage (stageR);
        p->waitForIdle (20000);

        // A als Loop, Länge 2 s: A wiederholt sich
        setParam (*p, id::stage (stageA, id::mode), 1.0f);
        p->waitForIdle (20000);
        const auto looped = p->edited (stageR);
        r.check (looped != nullptr && rms (looped->sound.audio, (int) (1.5 * sr), (int) (1.9 * sr)) > 0.3, "A als Loop füllt die Ergebnis-Länge");
        setParam (*p, id::stage (stageA, id::mode), 0.0f);
        p->waitForIdle (20000);

        // Werkzeug + Rückgängig
        p->applyTool (stageA, SoundTools::Tool::reverse);
        p->waitForIdle (20000);
        const float rev = p->source (stageA)->audio.getSample (0, 10);
        p->undo (stageA);
        p->waitForIdle (20000);
        r.check (std::abs (rev) > 0.0f && std::abs (p->source (stageA)->audio.getSample (0, 10) - (float) (0.5 * std::sin (MathConstants<double>::twoPi * 440.0 * 10 / sr))) < 1.0e-6f,
                 "Werkzeug Umkehren und Rückgängig");

        r.check (p->detectRoot() >= 0, "Grundton erkennen im Ergebnis");
        setParam (*p, id::rRoot, 69.0f);
        p->waitForIdle (20000);
    }

    //--- Speichern / Laden --------------------------------------------------------------------------
    {
        MemoryBlock state;
        p->getStateInformation (state);
        auto q = makeProcessor (dir);
        q->setStateInformation (state.getData(), (int) state.getSize());
        q->waitForIdle (20000);
        r.check (q->hasSource (stageA) && q->hasSource (stageB) && q->sourceName (stageB) == "b660", "Laden: beide Quellen wieder da");
        r.check (q->edited (stageR) != nullptr && q->edited (stageR)->sound.length() == p->edited (stageR)->sound.length(), "Laden: gleiches Ergebnis");

        // Sounds-Ordner weg: aus dem Projekt wiederherstellen
        dir.getChildFile ("Sounds").deleteRecursively();
        auto w = makeProcessor (dir);
        w->setStateInformation (state.getData(), (int) state.getSize());
        w->waitForIdle (20000);
        r.check (w->hasSource (stageA) && w->hasSource (stageB) && dir.getChildFile ("Sounds").getNumberOfChildFiles (File::findFiles) >= 2,
                 "eingebettete Quellen aus dem Projekt wiederhergestellt");
    }

    //--- Export ---------------------------------------------------------------------------------------
    {
        String err;
        const auto f = p->exportResult (err);
        r.check (f.existsAsFile(), "Ergebnis als WAV" + (err.isEmpty() ? String() : " - " + err));
        const auto n = p->exportNote (72, 100, 0.5, err);
        r.check (n.existsAsFile(), "Note als WAV");
    }


    //--- Etappe 2: Effektketten, Backen, Verknüpfen ------------------------------------------------
    {
        auto q = makeProcessor (dir);
        String err;
        q->loadSource (stageA, writeSine (dir, "e2a.wav", 440.0, 1.0), err);
        setParam (*q, id::rRoot, 69.0f);
        q->waitForIdle (20000);
        const auto dry = play (*q, 69, 24000, 30000);

        auto fxA = std::make_unique<TestFx> (0.5f, 64);
        auto* fxARaw = fxA.get();
        q->fx.add (stageA, std::move (fxA), -1, err);
        q->waitForIdle (20000);
        silence (*q);
        q->setPlayConfigDetails (0, 2, sr, bs);
        auto live = play (*q, 69, 24000, 30000);
        r.check (q->isChainLive (stageA) && q->getLatencySamples() == 64 && std::abs (db (rms (live, 4000, 20000)) - db (rms (dry, 4000, 20000)) + 6.02) < 0.1,
                 "Kette A live: -6 dB, Latenz 64 gemeldet");

        q->setBaked (stageA, true);
        q->waitForIdle (20000);
        silence (*q);
        const int callsBefore = fxARaw->calls.load();
        auto baked = play (*q, 69, 24000, 30000);
        r.check (q->isStageBaked (stageA) && fxARaw->calls.load() == callsBefore && q->getLatencySamples() == 0,
                 "A gebacken: Kette wird nicht mehr aufgerufen, Latenz 0");
        r.check (std::abs (db (rms (baked, 4000, 20000)) - db (rms (live, 4000, 20000))) < 0.1, "gebacken klingt wie live (-6 dB)");
        double diffAligned = 0.0;
        for (int i = 2000; i < 20000; ++i) diffAligned = jmax (diffAligned, (double) std::abs (baked.getSample (0, i) - live.getSample (0, i + 64)));
        r.check (diffAligned < 1.0e-3, "gebacken: Latenz abgeschnitten (Abweichung " + String (diffAligned, 6) + ")");

        // Echo-Ausklang wird mitgebacken
        q->fx.clear (stageA);
        q->fx.add (stageA, std::make_unique<TestFx> (1.0f, 0, 0, 0.5f), -1, err);
        q->waitForIdle (20000);
        r.check (q->edited (stageA) != nullptr && q->edited (stageA)->sound.seconds() > 1.3, "Ausklang der Kette mitgebacken ("
                 + String (q->edited (stageA) != nullptr ? q->edited (stageA)->sound.seconds() : 0.0, 2) + " s statt 1 s)");
        q->fx.clear (stageA);
        q->setBaked (stageA, false);

        // B aktiv: A und B werden automatisch gebacken
        q->loadSource (stageB, writeSine (dir, "e2b.wav", 440.0, 1.0), err);
        q->fx.add (stageB, std::make_unique<TestFx> (1.0f, 0), -1, err);
        q->waitForIdle (20000);
        r.check (q->isStageBaked (stageB) && ! q->isChainLive (stageB), "mit B: Kette B wird vor dem Verknüpfen gebacken");

        const auto resultOf = [&] (LinkMode m, float amount, float wet = 1.0f)
        {
            setParam (*q, id::linkMode, (float) (int) m);
            setParam (*q, id::linkAmount, amount);
            setParam (*q, id::linkWet, wet);
            q->waitForIdle (20000);
            return q->edited (stageR)->sound.audio;
        };
        const auto onlyA = q->edited (stageA)->sound.audio;
        auto m = resultOf (LinkMode::difference, 1.0f);
        r.check (rms (m) < 1.0e-5, "Differenz: A - A = Stille (" + String (db (rms (m)), 1) + " dBFS)");
        m = resultOf (LinkMode::mix, 0.5f);
        r.check (std::abs (db (rms (m)) - db (rms (onlyA)) - 6.02) < 0.1, "Mischen 50 %: gleich laut A + B (+6 dB bei gleichem Signal)");
        m = resultOf (LinkMode::mix, 0.0f);
        r.check (std::abs (db (rms (m)) - db (rms (onlyA))) < 0.05, "Mischen 0 %: nur A");
        m = resultOf (LinkMode::ring, 1.0f);
        r.check (std::abs (frequency (m, 2000, 40000) - 880.0) < 2.0 && std::abs (db (rms (m)) - db (rms (onlyA))) < 0.5,
                 "Ring: Sinus x Sinus = 880 Hz, Auto-Gain auf A (" + String (frequency (m, 2000, 40000), 1) + " Hz)");
        m = resultOf (LinkMode::ring, 1.0f, 0.0f);
        r.check (std::abs (frequency (m, 2000, 40000) - 440.0) < 1.0, "Mix 0 %: trocken A");

        // Modulator B: langsamer Sinus (2 Hz) für Amplitude, Pluck für Hüllkurve
        q->loadSource (stageB, writeSine (dir, "lfo.wav", 2.0, 1.0), err);
        q->waitForIdle (20000);
        m = resultOf (LinkMode::amplitude, 1.0f);
        const double rTop = rms (m, (int) (0.1 * sr), (int) (0.15 * sr)), rLow = rms (m, (int) (0.35 * sr), (int) (0.4 * sr));
        r.check (rTop > 4.0 * rLow, "Amplitude: B formt die Lautstärke von A (" + String (db (rTop), 1) + " / " + String (db (rLow), 1) + " dBFS)");
        m = resultOf (LinkMode::phase, 1.0f);
        r.check (pbtest::allFinite (m) && rms (m) > 0.2, "Phase: läuft, keine NaN");
        {
            Sound pluck = sine (440.0, 1.0, sr);
            for (int i = 0; i < pluck.length(); ++i)
                for (int ch = 0; ch < 2; ++ch)
                    pluck.audio.setSample (ch, i, pluck.audio.getSample (ch, i) * std::exp (-(float) i / (float) (0.1 * sr)));
            const auto f = dir.getChildFile ("pluck.wav");
            BakeStore::writeAudio (f, pluck.audio, pluck.length(), sr, err);
            q->loadSource (stageB, f, err);
            q->waitForIdle (20000);
        }
        m = resultOf (LinkMode::envelope, 1.0f);
        r.check (rms (m, 0, 4800) > 10.0 * rms (m, (int) (0.6 * sr), (int) (0.7 * sr)), "Hüllkurve: B formt A (klingt mit B aus)");

        // Ausrichten: B mit versteckter Verzögerung 37 Samples in seiner Kette
        q->loadSource (stageB, writeSine (dir, "e2b2.wav", 440.0, 1.0), err);
        q->fx.clear (stageB);
        q->fx.add (stageB, std::make_unique<TestFx> (1.0f, 0, 37), -1, err);
        m = resultOf (LinkMode::difference, 1.0f);
        const double before = rms (m);
        const double ms = q->alignB();
        q->waitForIdle (20000);
        const double after = rms (q->edited (stageR)->sound.audio, 4000, 40000);
        r.check (std::abs (ms + 37.0 * 1000.0 / sr) < 0.03 && after < before * 0.01,
                 "Ausrichten: " + String (ms, 3) + " ms, Differenz danach " + String (db (after), 1) + " dBFS");

        // Ergebnis-Kette: live, dann gebacken
        setParam (*q, id::linkMode, (float) (int) LinkMode::mix);
        setParam (*q, id::linkAmount, 0.0f);
        q->fx.add (stageR, std::make_unique<TestFx> (0.25f, 0), -1, err);
        q->waitForIdle (20000);
        r.check (q->isChainLive (stageR) && ! q->isStageBaked (stageR), "Ergebnis-Kette live");
        q->setBaked (stageR, true);
        q->waitForIdle (20000);
        r.check (q->isStageBaked (stageR) && std::abs (db (rms (q->edited (stageR)->sound.audio)) - db (rms (q->edited (stageA)->sound.audio)) + 12.04) < 0.2,
                 "Ergebnis gebacken: -12 dB im Sample");

        // Speichern/Laden: Test-Plugins gibt es nicht als Datei -> Platzhalter, Backen-Schalter bleiben
        MemoryBlock state;
        q->getStateInformation (state);
        auto w = makeProcessor (dir);
        w->setStateInformation (state.getData(), (int) state.getSize());
        w->waitForIdle (20000);
        r.check (w->fx.chain (stageR).size() == 1 && w->fx.chain (stageR)[0]->isMissing() && w->isBakeRequested (stageR),
                 "Laden: Ketten mit Platzhaltern, Backen-Schalter bleiben");
    }


    //--- Etappe 3: Spektral-Arten, Werkzeuge auf dem Ergebnis ---------------------------------------
    {
        const auto goertzel = [] (const AudioBuffer<float>& b, double hz, int from, int to)
        {
            const double w = MathConstants<double>::twoPi * hz / sr, c = 2.0 * std::cos (w);
            double s1 = 0.0, s2 = 0.0;
            for (int i = from; i < to; ++i) { const double s0 = b.getSample (0, i) + c * s1 - s2; s2 = s1; s1 = s0; }
            return std::sqrt (s1 * s1 + s2 * s2 - c * s1 * s2) / (to - from);
        };
        const auto diffDb = [] (const AudioBuffer<float>& x, const AudioBuffer<float>& y, int from, int to)
        {
            double d = 0.0, e = 0.0;
            for (int i = from; i < to; ++i) { const double v = x.getSample (0, i) - y.getSample (0, i); d += v * v; e += (double) y.getSample (0, i) * y.getSample (0, i); }
            return 10.0 * std::log10 (jmax (1.0e-24, d) / jmax (1.0e-24, e));
        };

        const auto noise = pbtest::noise (1.0, sr, 0.3f, 2, 7);
        const auto tone = sine (440.0, 1.0, sr).audio;
        LinkSettings ls;
        ls.wet = 1.0f;

        ls.mode = LinkMode::voice; ls.amount = 0.0f; ls.param1 = 32.0f; ls.param2 = 0.0f;
        auto v0 = Linker::link (noise, tone, sr, ls);
        r.check (diffDb (v0, noise, 4000, 40000) < -40.0, "Stimme 0 %: A unverändert (" + String (diffDb (v0, noise, 4000, 40000), 1) + " dB)");
        ls.amount = 1.0f;
        auto v1 = Linker::link (noise, tone, sr, ls);
        const double at440 = goertzel (v1, 440.0, 4000, 40000), at3k = goertzel (v1, 3000.0, 4000, 40000);
        const double n440 = goertzel (noise, 440.0, 4000, 40000), n3k = goertzel (noise, 3000.0, 4000, 40000);
        r.check (at440 / jmax (1.0e-12, at3k) > 20.0 * n440 / jmax (1.0e-12, n3k), "Stimme 100 %: Rauschen bekommt die Hüllkurve des Tons (440 Hz betont)");

        ls.mode = LinkMode::room; ls.amount = 0.0f; ls.param1 = 0.0f; ls.param2 = 1.0f;
        AudioBuffer<float> click (2, (int) sr);
        click.clear();
        for (int i = 0; i < 100; ++i) { click.setSample (0, 1000 + i, 0.5f); click.setSample (1, 1000 + i, 0.5f); }
        AudioBuffer<float> ir (2, (int) (0.5 * sr));
        juce::Random rnd (3);
        for (int i = 0; i < ir.getNumSamples(); ++i)
            for (int ch = 0; ch < 2; ++ch) ir.setSample (ch, i, (rnd.nextFloat() * 2.0f - 1.0f) * std::exp (-(float) i / (float) (0.1 * sr)));
        auto room0 = Linker::link (click, ir, sr, ls);
        r.check (diffDb (room0, click, 0, (int) sr) < -60.0, "Raum 0 %: trocken");
        ls.amount = 1.0f;
        auto room1 = Linker::link (click, ir, sr, ls);
        r.check (rms (room1, (int) (0.2 * sr), (int) (0.3 * sr)) > 1.0e-3 && pbtest::allFinite (room1), "Raum 100 %: der Klick bekommt den Nachhall von B");
        ls.param1 = 100.0f;
        auto roomPre = Linker::link (click, ir, sr, ls);
        r.check (rms (roomPre, 1200, 1000 + (int) (0.09 * sr)) < 1.0e-4 && rms (roomPre, 1000 + (int) (0.1 * sr), 1000 + (int) (0.15 * sr)) > 1.0e-3,
                 "Raum: Vorverzögerung 100 ms");

        ls.mode = LinkMode::morph; ls.param1 = 0.0f;
        ls.amount = 0.0f;
        auto m0 = Linker::link (noise, tone, sr, ls);
        ls.amount = 1.0f;
        auto m1 = Linker::link (noise, tone, sr, ls);
        ls.amount = 0.5f;
        auto mh = Linker::link (noise, tone, sr, ls);
        r.check (diffDb (m0, noise, 4000, 40000) < -40.0 && std::abs (frequency (m1, 4000, 40000) - 440.0) < 1.0 && pbtest::allFinite (mh),
                 "Morph: 0 % = A, 100 % = B (" + String (frequency (m1, 4000, 40000), 1) + " Hz), 50 % läuft");

        // Werkzeuge auf dem Ergebnis, mit Rückgängig
        auto t = makeProcessor (dir);
        String err;
        t->loadSource (stageA, writeSine (dir, "e3.wav", 440.0, 1.0), err);
        setParam (*t, id::stage (stageR, id::fadeIn), 300.0f);
        t->waitForIdle (20000);
        const auto before = t->edited (stageR)->sound.audio;
        t->applyTool (stageR, SoundTools::Tool::reverse);
        t->waitForIdle (20000);
        const auto& rev = t->edited (stageR)->sound.audio;
        r.check (std::abs (rev.getSample (0, rev.getNumSamples() - 10)) < 0.01f && rms (rev, 0, 4800) > 0.2, "Ergebnis umkehren (Einblenden landet am Ende)");
        t->undo (stageR);
        t->waitForIdle (20000);
        r.check (std::abs (t->edited (stageR)->sound.audio.getSample (0, 100000 % before.getNumSamples()) - before.getSample (0, 100000 % before.getNumSamples())) < 1.0e-6f,
                 "Rückgängig auf dem Ergebnis");
        t->applyTool (stageR, SoundTools::Tool::normalize);
        MemoryBlock st;
        t->getStateInformation (st);
        auto t2 = makeProcessor (dir);
        t2->setStateInformation (st.getData(), (int) st.getSize());
        t2->waitForIdle (20000);
        r.check (t2->canUndo (stageR) && std::abs (t2->edited (stageR)->sound.audio.getMagnitude (0, t2->edited (stageR)->sound.length()) - 0.9886f) < 0.01f,
                 "Werkzeuge des Ergebnisses werden gespeichert (Normalisieren)");
    }


    //--- Etappe 4: Sampler-Kanal (Filter, Hüllkurven, LFOs, Glide, Modulation) ----------------------
    {
        const auto goertzel = [] (const AudioBuffer<float>& b, double hz, int from, int to)
        {
            const double w = MathConstants<double>::twoPi * hz / sr, c = 2.0 * std::cos (w);
            double s1 = 0.0, s2 = 0.0;
            for (int i = from; i < to; ++i) { const double s0 = b.getSample (0, i) + c * s1 - s2; s2 = s1; s1 = s0; }
            return std::sqrt (s1 * s1 + s2 * s2 - c * s1 * s2) / (to - from);
        };
        StageSettings loop;
        loop.mode = PlayMode::loop; loop.loopStart = 0.2; loop.loopEnd = 0.9;
        const auto toneSample = [&] (double hz) { return PlaySample::from (SoundTools::edit (sine (hz, 2.0, sr), loop, sr), 69, 0.0); };
        Sound noiseSound; noiseSound.sampleRate = sr; noiseSound.audio = pbtest::noise (2.0, sr, 0.3f, 2, 11);
        const auto noiseSample = PlaySample::from (SoundTools::edit (noiseSound, loop, sr), 69, 0.0);

        const auto filtered = [&] (PlaySamplePtr smp, FilterType t, float cutoff)
        {
            SamplerSettings s;
            s.filter.type = t; s.filter.cutoff = cutoff;
            return sampler (smp, 69, (int) (1.0 * sr), (int) sr, s);
        };
        const auto dry4k = sampler (toneSample (4000.0), 69, (int) sr, (int) sr);
        const auto lp4k = filtered (toneSample (4000.0), FilterType::lp24, 1000.0f);
        const auto lp12 = filtered (toneSample (4000.0), FilterType::lp12, 1000.0f);
        const double att24 = db (rms (lp4k, 10000, 40000)) - db (rms (dry4k, 10000, 40000));
        const double att12 = db (rms (lp12, 10000, 40000)) - db (rms (dry4k, 10000, 40000));
        r.check (att24 < -40.0 && att12 < -20.0 && att12 > -30.0, "Tiefpass 1 kHz bei 4 kHz: 24 dB " + String (att24, 1) + " dB, 12 dB " + String (att12, 1) + " dB");
        const auto hp = filtered (toneSample (200.0), FilterType::hp24, 2000.0f);
        r.check (db (rms (hp, 10000, 40000)) < db (rms (dry4k, 10000, 40000)) - 60.0, "Hochpass 2 kHz nimmt 200 Hz weg");
        const auto bp = filtered (toneSample (1000.0), FilterType::bandpass, 1000.0f);
        r.check (std::abs (db (rms (bp, 10000, 40000)) - db (rms (dry4k, 10000, 40000))) < 1.0, "Bandpass: Mitte bei 0 dB");
        const auto notch = filtered (toneSample (1000.0), FilterType::notch, 1000.0f);
        r.check (db (rms (notch, 10000, 40000)) < db (rms (dry4k, 10000, 40000)) - 30.0, "Kerbe nimmt genau die Frequenz weg");

        // Hüllkurve 2 -> Cutoff: Rauschen wird mit der Zeit heller
        {
            SamplerSettings s;
            s.filter.type = FilterType::lp24; s.filter.cutoff = 200.0f;
            s.env[1].attack = 0.5f; s.env[1].sustain = 1.0f;
            s.mods[0] = { (int) ModSource::env2, (int) ModTarget::cutoff, 0.8f };
            const auto out = sampler (noiseSample, 69, (int) sr, (int) sr, s);
            const double early = goertzel (out, 5000.0, 500, 4000), late = goertzel (out, 5000.0, 30000, 40000);
            r.check (late > 30.0 * early, "Hüllkurve 2 auf Cutoff: Rauschen wird heller");
        }
        // LFO 1 -> Lautstärke, 4 Hz
        {
            SamplerSettings s;
            s.lfo[0].rateHz = 4.0f;
            s.mods[0] = { (int) ModSource::lfo1, (int) ModTarget::volume, 1.0f };
            const auto out = sampler (toneSample (440.0), 69, (int) sr, (int) sr, s);
            const double peakWin = rms (out, (int) (0.0625 * sr) - 600, (int) (0.0625 * sr) + 600), lowWin = rms (out, (int) (0.1875 * sr) - 600, (int) (0.1875 * sr) + 600);
            r.check (peakWin > 10.0 * lowWin, "LFO 1 auf Lautstärke: 4 Hz Tremolo (" + String (db (peakWin), 1) + " / " + String (db (lowWin), 1) + " dBFS)");
            s.lfo[0].sync = true; s.lfo[0].beats = 1.0f; s.bpm = 120.0;   // Viertel bei 120 BPM = 2 Hz
            const auto synced = sampler (toneSample (440.0), 69, (int) sr, (int) sr, s);
            const double p2 = rms (synced, (int) (0.125 * sr) - 600, (int) (0.125 * sr) + 600), l2 = rms (synced, (int) (0.375 * sr) - 600, (int) (0.375 * sr) + 600);
            r.check (p2 > 10.0 * l2, "LFO synchron: Viertel bei 120 BPM = 2 Hz");
        }
        // LFO -> Tonhöhe
        {
            SamplerSettings s;
            s.lfo[0].shape = LfoShape::square; s.lfo[0].rateHz = 1.0f;
            s.mods[0] = { (int) ModSource::lfo1, (int) ModTarget::pitch, 1.0f / 12.0f };   // ± 1 Halbton
            const auto out = sampler (toneSample (440.0), 69, (int) sr, (int) sr, s);
            const double f1 = frequency (out, 2000, 20000), f2 = frequency (out, 26000, 46000);
            r.check (std::abs (f1 - 440.0 * std::pow (2.0, 1.0 / 12.0)) < 1.5 && std::abs (f2 - 440.0 * std::pow (2.0, -1.0 / 12.0)) < 1.5,
                     "LFO Rechteck auf Tonhöhe: +/- 1 Halbton (" + String (f1, 1) + " / " + String (f2, 1) + " Hz)");
        }
        // Velocity -> Cutoff, Taste -> Panorama
        {
            SamplerSettings s;
            s.velocitySens = 0.0f;
            s.mods[0] = { (int) ModSource::key, (int) ModTarget::pan, 1.0f };
            const auto hi = sampler (toneSample (440.0), 69 + 32, (int) sr, 20000, s);
            r.check (rms (hi, 2000, 20000) > 0.0 && hi.getMagnitude (0, 2000, 18000) < 0.6f * hi.getMagnitude (1, 2000, 18000), "Taste auf Panorama: hohe Note nach rechts");
        }
        // Glide
        {
            SamplerSettings s;
            s.glideMs = 200.0f;
            int len = 0;
            auto out = MixerProcessor::renderOffline (toneSample (440.0), { { 0, MidiMessage::noteOn (1, 69, (uint8) 100) }, { 24000, MidiMessage::noteOff (1, 69) },
                                                                            { 24000, MidiMessage::noteOn (1, 81, (uint8) 100) }, { 72000, MidiMessage::noteOff (1, 81) } },
                                                      72000, sr, s, len);
            const double fStart = frequency (out, 24600, 26000), fEnd = frequency (out, 40000, 60000);
            r.check (fStart < 700.0 && std::abs (fEnd - 880.0) < 2.0, "Glide: gleitet von 440 zu 880 Hz (" + String (fStart, 0) + " -> " + String (fEnd, 0) + " Hz)");
        }
        // Mono und Legato: 69 halten, 81 dazu, 81 loslassen -> zurück zu 69
        {
            const std::vector<std::pair<int, MidiMessage>> ev { { 0, MidiMessage::noteOn (1, 69, (uint8) 100) }, { 24000, MidiMessage::noteOn (1, 81, (uint8) 100) },
                                                                { 60000, MidiMessage::noteOff (1, 81) }, { 90000, MidiMessage::noteOff (1, 69) } };
            SamplerSettings s;
            s.mono = true;
            s.amp.attack = 0.5f;
            int len = 0;
            s.legato = true;
            const auto leg = MixerProcessor::renderOffline (toneSample (440.0), ev, 96000, sr, s, len);
            s.legato = false;
            const auto re = MixerProcessor::renderOffline (toneSample (440.0), ev, 96000, sr, s, len);
            const double legLevel = rms (leg, 24100, 25000), reLevel = rms (re, 24100, 25000);
            r.check (legLevel > 0.25 && reLevel < 0.5 * legLevel, "Legato: Hüllkurve startet nicht neu (" + String (db (legLevel), 1) + " / ohne " + String (db (reLevel), 1) + " dBFS)");
            r.check (std::abs (frequency (leg, 26000, 58000) - 880.0) < 2.0 && std::abs (frequency (leg, 64000, 88000) - 440.0) < 2.0,
                     "Legato: gleitet zur neuen Note und beim Loslassen zurück");
            r.check (std::abs (frequency (re, 64000, 88000) - 440.0) < 2.0, "Mono: Loslassen spielt die noch gehaltene Note wieder");
            SamplerSettings poly;
            const auto both = MixerProcessor::renderOffline (toneSample (440.0), ev, 96000, sr, poly, len);
            r.check (rms (both, 30000, 50000) > 1.3 * rms (leg, 30000, 50000), "Poly: beide Noten klingen gleichzeitig");
        }

        // Declick: Klick = Sprung zwischen zwei Samples. Ein 440-Hz-Ton mit 0,8 ändert sich je Sample höchstens um
        // 0,8 * 2 pi * 440 / 48000 = 0,046 - alles deutlich darüber ist ein Klick.
        {
            const auto maxJump = [] (const AudioBuffer<float>& b, int from, int to)
            {
                float m = 0.0f;
                for (int ch = 0; ch < b.getNumChannels(); ++ch)
                    for (int i = jmax (1, from); i < jmin (to, b.getNumSamples()); ++i)
                        m = jmax (m, std::abs (b.getSample (ch, i) - b.getSample (ch, i - 1)));
                return m;
            };
            // Cosinus: beginnt auf dem Maximum, endet mitten in der Schwingung (0,5003 s) - beides harte Kanten
            const auto cosSound = [&] (double seconds)
            {
                Sound c;
                c.sampleRate = sr;
                c.audio.setSize (2, (int) (seconds * sr));
                for (int i = 0; i < c.audio.getNumSamples(); ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        c.audio.setSample (ch, i, 0.8f * (float) std::cos (MathConstants<double>::twoPi * 440.0 * i / sr));
                return c;
            };
            const double limit = 0.8 * MathConstants<double>::twoPi * 440.0 / sr * 1.6;   // mit Reserve
            StageSettings one;
            const auto oneShot = PlaySample::from (SoundTools::edit (cosSound (0.5003), one, sr), 69, 0.0);
            const std::vector<std::pair<int, MidiMessage>> hit { { 100, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 40000, MidiMessage::noteOff (1, 69) } };
            int len = 0;
            SamplerSettings hard;
            hard.amp.attack = 0.0f;
            hard.amp.release = 0.0f;
            hard.velocitySens = 0.0f;
            SamplerSettings soft = hard;
            hard.declickMs = 0.0f;
            soft.declickMs = 3.0f;
            const auto clicky = MixerProcessor::renderOffline (oneShot, hit, 30000, sr, hard, len);
            const auto clean = MixerProcessor::renderOffline (oneShot, hit, 30000, sr, soft, len);
            r.check (maxJump (clicky, 0, 400) > 0.3f && maxJump (clean, 0, 400) < limit,
                     "Declick Start: Sample beginnt auf dem Maximum (ohne " + String (maxJump (clicky, 0, 400), 2) + ", mit " + String (maxJump (clean, 0, 400), 3) + ")");
            const int end = 100 + (int) (0.5003 * sr);
            r.check (maxJump (clicky, end - 50, end + 50) > 0.3f && maxJump (clean, end - 400, end + 400) < limit,
                     "Declick Ende: One-Shot endet mitten in der Schwingung (ohne " + String (maxJump (clicky, end - 50, end + 50), 2)
                     + ", mit " + String (maxJump (clean, end - 400, end + 400), 3) + ")");

            // Note-Off mit Release 0 ms (Loop, damit die Note gehalten klingt)
            StageSettings lp;
            lp.mode = PlayMode::loop;
            lp.loopStart = 0.3123;
            lp.loopEnd = 0.8789;   // absichtlich nicht auf Nulldurchgängen
            const auto looped = PlaySample::from (SoundTools::edit (cosSound (1.0), lp, sr), 69, 0.0);
            StageSettings lpHard = lp;
            lpHard.crossfadeMs = 0.0;
            const auto loopedHard = PlaySample::from (SoundTools::edit (cosSound (1.0), lpHard, sr), 69, 0.0);
            // Standard-Loop ab 0: früher ohne Überblendung (kein Platz vor dem Loop-Start) - der häufigste Klick
            StageSettings fromZero;
            fromZero.mode = PlayMode::loop;
            fromZero.loopEnd = 0.8789;
            const auto loopedZero = PlaySample::from (SoundTools::edit (cosSound (1.0), fromZero, sr), 69, 0.0);
            const std::vector<std::pair<int, MidiMessage>> held { { 0, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 90000, MidiMessage::noteOff (1, 69) } };
            const auto relHard = MixerProcessor::renderOffline (loopedHard, held, 100000, sr, hard, len);
            const auto relSoft = MixerProcessor::renderOffline (looped, held, 100000, sr, soft, len);
            r.check (maxJump (relSoft, 89000, 92000) < limit, "Declick Note-Off: Release 0 ms klickt nicht (" + String (maxJump (relSoft, 89000, 92000), 3) + ")");
            // Loop-Sprung: ohne Überblendung springt es an jedem Loop-Ende, mit nicht
            r.check (maxJump (relHard, 1000, 85000) > 0.3f && maxJump (relSoft, 1000, 85000) < limit,
                     "Declick Loop: Überblendung am Loop-Punkt (ohne " + String (maxJump (relHard, 1000, 85000), 2) + ", mit "
                     + String (maxJump (relSoft, 1000, 85000), 3) + ")");
            const auto zeroLoop = MixerProcessor::renderOffline (loopedZero, held, 100000, sr, soft, len);
            r.check (maxJump (zeroLoop, 1000, 85000) < limit, "Declick Loop ab 0: auch ohne Platz vor dem Loop-Start nahtlos ("
                     + String (maxJump (zeroLoop, 1000, 85000), 3) + ")");

            // Stimmenwechsel mono (alte Note wird ausgeblendet, neue eingeblendet)
            SamplerSettings mono = soft;
            mono.mono = true;
            const std::vector<std::pair<int, MidiMessage>> two { { 0, MidiMessage::noteOn (1, 69, (uint8) 127) }, { 20000, MidiMessage::noteOn (1, 72, (uint8) 127) },
                                                                 { 60000, MidiMessage::noteOff (1, 72) }, { 60000, MidiMessage::noteOff (1, 69) } };
            const auto steal = MixerProcessor::renderOffline (looped, two, 70000, sr, mono, len);
            r.check (maxJump (steal, 19000, 22000) < limit * 1.25, "Declick Stimmenwechsel: mono, neue Note (" + String (maxJump (steal, 19000, 22000), 3) + ")");
        }

        // Eigene LFO-Form: Vorlagen, Text, Wirkung im Sampler
        {
            const auto tri = LfoShapes::fromShape (LfoShape::triangle);
            const auto sq = LfoShapes::fromShape (LfoShape::square);
            const auto si = LfoShapes::fromShape (LfoShape::sine);
            float sineErr = 0.0f;
            for (int i = 0; i <= 100; ++i)
                sineErr = jmax (sineErr, std::abs (LfoShapes::evaluate (si, i / 100.0f) - (float) std::sin (MathConstants<double>::twoPi * i / 100.0)));
            r.check (std::abs (LfoShapes::evaluate (tri, 0.25f)) < 1.0e-5f && LfoShapes::evaluate (tri, 0.5f) > 0.999f
                         && LfoShapes::evaluate (sq, 0.25f) > 0.999f && LfoShapes::evaluate (sq, 0.75f) < -0.999f && sineErr < 0.05f,
                     "LFO-Vorlagen: Dreieck, Rechteck, Sinus (Abweichung " + String (sineErr, 3) + ")");
            LfoCurve c { { 0.0f, -1.0f, 0.0f }, { 0.4f, 0.6f, 0.5f }, { 0.4f, -0.2f, -0.3f }, { 1.0f, 1.0f, 0.0f } };
            const auto back = LfoShapes::fromString (LfoShapes::toString (c));
            bool same = back.size() == c.size();
            for (size_t i = 0; same && i < c.size(); ++i)
                same = std::abs (back[i].x - c[i].x) < 1.0e-3f && std::abs (back[i].y - c[i].y) < 1.0e-3f && std::abs (back[i].tension - c[i].tension) < 1.0e-3f;
            r.check (same, "LFO-Form: Punkte mit Spannung als Text gespeichert und gelesen");

            // Wirkung: Form konstant -1 auf die Lautstärke (100 %) = stumm, konstant +1 = doppelt so laut
            const auto lfoOnVolume = [&] (float y)
            {
                static LfoTable table;
                table = LfoShapes::table ({ { 0.0f, y, 0.0f }, { 1.0f, y, 0.0f } });
                SamplerSettings s;
                s.lfo[0].shape = LfoShape::custom;
                s.lfo[0].table = &table;
                s.mods[0] = { (int) ModSource::lfo1, (int) ModTarget::volume, 1.0f };
                return sampler (toneSample (440.0), 69, 24000, 24000, s);
            };
            const auto plain = sampler (toneSample (440.0), 69, 24000, 24000);
            const double rDown = rms (lfoOnVolume (-1.0f), 4000, 20000), rUp = rms (lfoOnVolume (1.0f), 4000, 20000), rPlain = rms (plain, 4000, 20000);
            r.check (rDown < 1.0e-4 && std::abs (db (rUp) - db (rPlain) - 6.02) < 0.2, "LFO eigene Form wirkt im Sampler (stumm / +6 dB)");
        }
        // Hüllkurven-Sync: Release in Vierteln
        {
            Envelope e;
            EnvParams p; p.release = 1.0f; p.attack = 0.001f;
            SamplerSettings s;
            s.env[0] = p; s.envSync[0] = true; s.bpm = 240.0;   // ein Viertel = 0,25 s
            const auto out = sampler (toneSample (440.0), 69, 24000, (int) sr, s);
            r.check (rms (out, 24000 + (int) (0.20 * sr), 24000 + (int) (0.22 * sr)) > 0.0 && rms (out, 24000 + (int) (0.27 * sr), 24000 + (int) (0.3 * sr)) < 1.0e-6,
                     "Sync: Release 1 Viertel bei 240 BPM = 0,25 s");
        }

        // Matrix im Processor: anlegen, ändern, speichern, löschen
        auto m = makeProcessor (dir);
        const int slot = m->addModulation (ModSource::lfo2, ModTarget::cutoff, 0.5f);
        const int same = m->addModulation (ModSource::lfo2, ModTarget::cutoff, -0.25f);
        r.check (slot >= 0 && same == slot && m->modulations().size() == 1 && std::abs (m->modulations()[0].second.amount + 0.25f) < 1.0e-6f,
                 "Modulation anlegen, gleiches Paar ändert nur die Stärke");
        {
            // Hörtest: die Hüllkurven-Anzeige zeichnet bei jeder Änderung neu - sie folgt dem Zähler parameterVersion()
            bool allSeen = true;
            for (auto* name : { "Attack", "Hold", "Decay", "Sustain", "Release", "TensA", "TensD", "TensR", "Delay" })
            {
                const auto before = m->parameterVersion();
                if (auto* param = m->params.getParameter (id::env (1, name)))
                    param->setValueNotifyingHost (jlimit (0.0f, 1.0f, param->getValue() + 0.1f));
                allSeen = allSeen && m->parameterVersion() != before;
            }
            const auto before = m->parameterVersion();
            if (auto* param = m->params.getParameter (id::lfo (1, "Rate"))) param->setValueNotifyingHost (0.3f);
            if (auto* param = m->params.getParameter (id::cutoff)) param->setValueNotifyingHost (0.4f);
            r.check (allSeen && m->parameterVersion() == before + 2, "Anzeigen: jede Änderung an Hüllkurve, LFO und Filter wird gemeldet");
        }
        m->addModulation (ModSource::lfo3, ModTarget::pan, 0.3f);
        MemoryBlock st;
        m->getStateInformation (st);
        auto m2 = makeProcessor (dir);
        m2->setStateInformation (st.getData(), (int) st.getSize());
        r.check (m2->modulations().size() == 2, "Modulationen werden gespeichert");
        m2->removeModulation (m2->modulations()[0].first);
        r.check (m2->modulations().size() == 1, "Modulation löschen");
        {
            // ältere Test-Projekte: Hüllkurve 3 als Quelle -> beim Laden verworfen (nur LFOs sind Quellen)
            auto m3 = makeProcessor (dir);
            m3->setLfoCurve (2, { { 0.0f, 0.5f, 0.0f }, { 0.3f, -0.7f, 0.4f }, { 1.0f, 0.1f, 0.0f } });
            m3->addModulation (ModSource::env3, ModTarget::pan, 0.3f);
            m3->addModulation (ModSource::lfo1, ModTarget::cutoff, 0.3f);
            MemoryBlock st3;
            m3->getStateInformation (st3);
            auto m4 = makeProcessor (dir);
            m4->setStateInformation (st3.getData(), (int) st3.getSize());
            r.check (m4->modulations().size() == 1 && m4->modulations()[0].second.source == (int) ModSource::lfo1,
                     "Laden: nur LFO-Modulationen bleiben");
            const auto c2 = m4->lfoCurve (2);
            r.check (c2.size() == 3 && std::abs (c2[1].x - 0.3f) < 1.0e-3f && std::abs (c2[1].y + 0.7f) < 1.0e-3f && std::abs (c2[1].tension - 0.4f) < 1.0e-3f
                         && roundToInt (m4->params.getRawParameterValue (id::lfo (2, "Shape"))->load()) == (int) LfoShape::custom,
                     "Laden: eigene LFO-Form bleibt erhalten");
        }

        // CPU mit Filter 24 dB, drei LFOs, zwei Mod-Hüllkurven: 16 Stimmen, 10 s
        SamplerSettings heavy;
        heavy.filter.type = FilterType::lp24; heavy.filter.cutoff = 3000.0f; heavy.filter.drive = 0.3f;
        heavy.mods[0] = { (int) ModSource::lfo1, (int) ModTarget::cutoff, 0.3f };
        heavy.mods[1] = { (int) ModSource::lfo2, (int) ModTarget::pan, 0.3f };
        heavy.mods[2] = { (int) ModSource::env2, (int) ModTarget::pitch, 0.01f };
        heavy.mods[3] = { (int) ModSource::lfo3, (int) ModTarget::volume, 0.2f };
        std::vector<std::pair<int, MidiMessage>> ev;
        for (int k = 0; k < 16; ++k) ev.push_back ({ 0, MidiMessage::noteOn (1, 48 + k, (uint8) 100) });
        int len = 0;
        const auto t0 = Time::getMillisecondCounterHiRes();
        MixerProcessor::renderOffline (toneSample (440.0), ev, (int) (10.0 * sr), sr, heavy, len);
        const double ms = Time::getMillisecondCounterHiRes() - t0;
        // Grenze 7 %: seit dem Declick gleiten Lautstärke und Panorama je Sample (vorher Stufen alle 16 Samples), etwa +1 %
        r.check (ms < 10000.0 * 0.07, "CPU mit Filter, 3 LFOs, Modulation: 16 Stimmen, 10 s in " + String (ms, 0) + " ms (" + String (ms / 100.0, 2) + " %)");
    }

    p.reset();
    dir.deleteRecursively();
    return r.finish();
}
