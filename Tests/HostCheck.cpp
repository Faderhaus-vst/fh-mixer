// PB Mixer 2 - Prüfung mit ECHTEN Plugins (nicht im CI: braucht installierte PB-Plugins auf diesem PC).
//
// Lädt einen Test-Sound in A und B, hängt echte Effekte in die Ketten (PB Gain, PB Chorus, PB Reverb),
// prüft live gegen gebacken, automatisches Backen mit B, Speichern/Laden mit neu erzeugten Plugins,
// das Ablehnen von Instrumenten in einer Kette und das Plugin-Fenster.
#include "MixerProcessor.h"
#include "BakeStore.h"
#include "PbTest.h"

using namespace juce;
using namespace mixer;

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

namespace
{
    constexpr double sr = 48000.0;
    constexpr int bs = 512;
    // installierte Faderhaus-Plugins; ältere Installationen liegen noch im Ordner vor der Umbenennung
    const File vst3Folder = File (SystemStats::getEnvironmentVariable ("CommonProgramFiles", "C:\\Program Files\\Common Files")).getChildFile ("VST3");
    const File pbFolder = vst3Folder.getChildFile ("Faderhaus").isDirectory() ? vst3Folder.getChildFile ("Faderhaus") : vst3Folder.getChildFile ("Patchbay");

    std::unique_ptr<MixerProcessor> make (const File& dir)
    {
        std::unique_ptr<MixerProcessor> p (dynamic_cast<MixerProcessor*> (createPluginFilter()));
        p->setFoldersForTest (dir.getChildFile ("Sounds"), dir.getChildFile ("Export"));
        p->setPlayConfigDetails (0, 2, sr, bs);
        p->prepareToPlay (sr, bs);
        return p;
    }

    AudioBuffer<float> play (MixerProcessor& p, int samples)
    {
        AudioBuffer<float> out (2, samples);
        for (int start = 0; start < samples; start += bs)
        {
            const int n = jmin (bs, samples - start);
            AudioBuffer<float> block (2, n);
            MidiBuffer midi;
            if (start == 0) midi.addEvent (MidiMessage::noteOn (1, 60, (uint8) 127), 0);
            if (start <= samples / 2 && samples / 2 < start + n) midi.addEvent (MidiMessage::noteOff (1, 60), samples / 2 - start);
            p.processBlock (block, midi);
            out.copyFrom (0, start, block, 0, 0, n);
            out.copyFrom (1, start, block, 1, 0, n);
        }
        return out;
    }

    double rmsDb (const AudioBuffer<float>& b, int from, int to)
    {
        double s = 0.0;
        for (int i = from; i < to; ++i) s += (double) b.getSample (0, i) * b.getSample (0, i);
        return 10.0 * std::log10 (jmax (1.0e-24, s / jmax (1, to - from)));
    }
}

int main()
{
    ScopedJuceInitialiser_GUI gui;
    pbtest::Report r ("PB Mixer 2 - echte Plugins");
    const auto dir = File::getSpecialLocation (File::tempDirectory).getChildFile ("PbMixerHostCheck_" + String (Time::currentTimeMillis()));
    dir.createDirectory();

    // Test-Sound: Sägezahn 220 Hz, 1 s
    AudioBuffer<float> saw (2, (int) sr);
    for (int i = 0; i < saw.getNumSamples(); ++i)
    {
        const float v = 0.4f * (2.0f * (float) std::fmod (220.0 * i / sr, 1.0) - 1.0f);
        saw.setSample (0, i, v);
        saw.setSample (1, i, v);
    }
    String err;
    const auto file = dir.getChildFile ("saw.wav");
    BakeStore::writeAudio (file, saw, saw.getNumSamples(), sr, err);

    auto p = make (dir);
    p->loadSource (stageA, file, err);
    p->waitForIdle (20000);
    const auto dry = play (*p, 24000);

    r.check (p->loadEffect (stageA, pbFolder.getChildFile ("PB Chorus.vst3"), err), "PB Chorus in Kette A" + (err.isEmpty() ? String() : " - " + err));
    err.clear();
    r.check (p->loadEffect (stageR, pbFolder.getChildFile ("PB Reverb.vst3"), err), "PB Reverb in die Ergebnis-Kette" + (err.isEmpty() ? String() : " - " + err));
    err.clear();
    r.check (! p->loadEffect (stageA, File (SystemStats::getEnvironmentVariable ("CommonProgramFiles", "C:\\Program Files\\Common Files"))
                                         .getChildFile ("VST3").getChildFile ("FabFilter").getChildFile ("FabFilter One.vst3"), err) && err.isNotEmpty(),
             "Instrument passt nicht in eine Kette");
    p->waitForIdle (20000);
    play (*p, (int) (3.0 * sr));   // der One-Shot der vorigen Messung muss erst ausklingen
    const auto live = play (*p, 48000);
    r.check (p->isChainLive (stageA) && p->isChainLive (stageR) && pbtest::allFinite (live) && rmsDb (live, 4000, 20000) > -40.0,
             "Ketten A und Ergebnis live (" + String (rmsDb (live, 4000, 20000), 1) + " dBFS)");

    p->setBaked (stageA, true);
    p->setBaked (stageR, true);
    p->waitForIdle (60000);
    play (*p, (int) (3.0 * sr));
    const auto baked = play (*p, 48000);
    r.check (p->isStageBaked (stageA) && p->isStageBaked (stageR) && p->getLatencySamples() == 0, "A und Ergebnis gebacken, Latenz 0");
    r.check (std::abs (rmsDb (baked, 4000, 20000) - rmsDb (live, 4000, 20000)) < 1.5,
             "gebacken etwa so laut wie live (" + String (rmsDb (baked, 4000, 20000), 1) + " / " + String (rmsDb (live, 4000, 20000), 1) + " dBFS)");
    r.check (p->edited (stageR)->sound.seconds() > 1.2, "Hall-Ausklang mitgebacken (" + String (p->edited (stageR)->sound.seconds(), 2) + " s)");

    p->loadSource (stageB, file, err);
    err.clear();
    r.check (p->loadEffect (stageB, pbFolder.getChildFile ("PB Gain.vst3"), err), "PB Gain in Kette B");
    p->waitForIdle (60000);
    r.check (p->isStageBaked (stageB), "mit B: B automatisch gebacken");

    MemoryBlock state;
    p->getStateInformation (state);
    auto q = make (dir);
    q->setStateInformation (state.getData(), (int) state.getSize());
    q->waitForIdle (60000);
    r.check (q->fx.chain (stageA).size() == 1 && ! q->fx.chain (stageA)[0]->isMissing() && q->isStageBaked (stageR),
             "Laden: echte Plugins neu erzeugt, Backen bleibt");
    r.check (q->edited (stageR) != nullptr && std::abs (q->edited (stageR)->sound.length() - p->edited (stageR)->sound.length()) < (int) (0.05 * sr),
             "Laden: gleiches Ergebnis");

    if (auto s = q->fx.chain (stageA)[0])
    {
        q->openWindow (s->id);
        r.check (q->isWindowOpen (s->id), "Plugin-Fenster geöffnet");
        q->closeWindow (s->id);
    }

    p.reset();
    q.reset();
    dir.deleteRecursively();
    return r.finish();
}
