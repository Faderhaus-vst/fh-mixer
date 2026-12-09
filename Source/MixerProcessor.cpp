#include "MixerProcessor.h"
#include "BakeStore.h"
#include "PbI18n.h"

using namespace juce;
using namespace mixer;

//==============================================================================
class MixerProcessor::Worker : public Thread
{
public:
    Worker (std::function<void (Worker&)> fn) : Thread ("PB Mixer render"), job (std::move (fn)) {}
    ~Worker() override { cancel.store (true); stopThread (30000); }
    void run() override { job (*this); }
    std::atomic<bool> cancel { false };
private:
    std::function<void (Worker&)> job;
};

struct MixerProcessor::Rendered
{
    std::array<std::shared_ptr<const EditedSound>, numStages> stages;
    std::array<std::shared_ptr<AudioBuffer<float>>, 2> consumed;
    std::shared_ptr<const Sound> raw;
    std::array<PlaySamplePtr, numStages> plays;
};

namespace
{
    AudioParameterFloatAttributes fixed() { return AudioParameterFloatAttributes().withAutomatable (false); }

    String minus (const String& s) { return s.replace ("-", String::fromUTF8 ("\xe2\x88\x92")); }

    /** Parameter mit Namen aus dem Wörterbuch (I18N.md). name ist ein Schlüssel mit Platzhalter {0} für die Vorsilbe
        (prefix = Schlüssel, z.B. "stage.a" -> "A Start"); ohne Vorsilbe wie pb::Translated. */
    template <typename Base>
    struct KeyedParam : Base
    {
        template <typename... Args>
        KeyedParam (String prefixKey, Args&&... args) : Base (std::forward<Args> (args)...), prefix (std::move (prefixKey)) {}
        String getName (int maximumStringLength) const override
        {
            const auto text = prefix.isEmpty() ? pb::tr (this->name) : pb::tr (this->name, pb::tr (prefix));
            return text.substring (0, maximumStringLength);
        }
        String getLabel() const override { return pb::tr (this->label); }
        const String prefix;
    };

    std::unique_ptr<AudioParameterFloat> fixedFloat (const String& pid, const String& name, NormalisableRange<float> range, float def,
                                                     std::function<String (float, int)> toText, const String& unit = {}, const String& prefix = {})
    {
        return std::make_unique<KeyedParam<AudioParameterFloat>> (prefix, ParameterID { pid, 1 }, name, range, def,
                                                             fixed().withLabel (unit).withStringFromValueFunction (std::move (toText)));
    }
    std::unique_ptr<AudioParameterBool> fixedBool (const String& pid, const String& name, bool def, const String& prefix = {})
    {
        return std::make_unique<KeyedParam<AudioParameterBool>> (prefix, ParameterID { pid, 1 }, name, def,
                                                            AudioParameterBoolAttributes().withAutomatable (false)
                                                                .withStringFromValueFunction ([] (bool v, int) { return pb::tr (v ? "kit.on" : "kit.off"); }));
    }
    /** choices sind Schlüssel (Reihenfolge = gespeicherter Index, nie ändern). */
    std::unique_ptr<AudioParameterChoice> fixedChoice (const String& pid, const String& name, const StringArray& choices, int def, const String& prefix = {})
    {
        return std::make_unique<KeyedParam<AudioParameterChoice>> (prefix, ParameterID { pid, 1 }, name, choices, def,
            AudioParameterChoiceAttributes().withAutomatable (false)
                .withStringFromValueFunction ([choices] (int i, int maxLen)
                {
                    const auto text = pb::tr (choices[i]);
                    return maxLen > 0 ? text.substring (0, maxLen) : text;
                })
                .withValueFromStringFunction ([choices] (const String& text)
                {
                    const auto t = text.trim();
                    for (int i = 0; i < choices.size(); ++i)
                        if (t.equalsIgnoreCase (choices[i]) || t.equalsIgnoreCase (pb::i18n::lookup (choices[i], pb::Language::english))
                            || t.equalsIgnoreCase (pb::i18n::lookup (choices[i], pb::Language::german)))
                            return i;
                    return jlimit (0, choices.size() - 1, t.getIntValue());
                }));
    }

    String pctText (float v, int)  { return String (roundToInt (v * 100.0f)) + " %"; }
    String dbText (float v, int)   { return minus ((v > 0.05f ? "+" : "") + String (v, 1) + " dB"); }
    String msText (float v, int)   { return v >= 1000.0f ? String (v / 1000.0f, 2) + " s" : String (roundToInt (v)) + " ms"; }
    String secText (float v, int)  { return v < 0.0005f ? String ("auto") : (v < 10.0f ? String (v, 2) : String (v, 1)) + " s"; }
    String centText (float v, int) { const int c = roundToInt (v); return minus ((c > 0 ? "+" : "") + String (c) + " ct"); }
    String octText (float v, int)  { const int o = roundToInt (v); return minus ((o > 0 ? "+" : "") + String (o)); }
    String envText (float v, int)  { return v >= 1.0f ? String (v, 2) + " s" : String (roundToInt (v * 1000.0f)) + " ms"; }

    StringArray lfoBeatNames() { return { "1/32", "1/16", "1/8", "1/4", "1/2", "choice.lfoBeats.1", "choice.lfoBeats.2", "choice.lfoBeats.4" }; }
    float lfoBeatValue (int i) { const float v[] = { 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f }; return v[jlimit (0, 7, i)]; }

    const char* stagePrefix (int s) { return s == stageA ? "stage.a" : s == stageB ? "stage.b" : "stage.r"; }

    bool affectsRender (const String& pid)
    {
        // Stufen-Parameter (a..., b..., r..., bOn) brauchen neues Rechnen; Kanal-Parameter nicht
        // Stufen-IDs: a, b oder r gefolgt von einem Großbuchstaben (aStart, bOn, rRoot), dazu link...
        if (pid.startsWith ("link")) return true;
        return pid.length() > 1 && (pid[0] == 'a' || pid[0] == 'b' || pid[0] == 'r') && CharacterFunctions::isUpperCase (pid[1]);
    }
}

//==============================================================================
AudioProcessorValueTreeState::ParameterLayout MixerProcessor::createLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;

    // Namen sind Schlüssel (Source/Strings.cpp); IDs, Reihenfolge, Bereiche und Standardwerte bleiben wie bisher
    layout.add (std::make_unique<KeyedParam<AudioParameterFloat>> (String(), ParameterID { id::volume, 1 }, "param.volume",
                                                       NormalisableRange<float> (-60.0f, 12.0f, 0.1f, 2.0f), 0.0f,
                                                       AudioParameterFloatAttributes().withLabel ("dB").withStringFromValueFunction (dbText)));

    for (int s = 0; s < numStages; ++s)
    {
        const String n = stagePrefix (s);
        layout.add (fixedFloat (id::stage (s, id::start), "param.start", { 0.0f, 1.0f }, 0.0f, pctText, {}, n));
        layout.add (fixedFloat (id::stage (s, id::end), "param.end", { 0.0f, 1.0f }, 1.0f, pctText, {}, n));
        layout.add (fixedFloat (id::stage (s, id::loopStart), "param.loopStart", { 0.0f, 1.0f }, 0.0f, pctText, {}, n));
        layout.add (fixedFloat (id::stage (s, id::loopEnd), "param.loopEnd", { 0.0f, 1.0f }, 1.0f, pctText, {}, n));
        layout.add (fixedFloat (id::stage (s, id::octave), "param.octave", { -4.0f, 4.0f, 1.0f }, 0.0f, octText, {}, n));
        layout.add (fixedFloat (id::stage (s, id::cents), "param.cents", { -100.0f, 100.0f, 1.0f }, 0.0f, centText, "ct", n));
        layout.add (fixedChoice (id::stage (s, id::mode), "param.mode", playModeNames(), 0, n));
        NormalisableRange<float> lv (-60.0f, 12.0f, 0.1f);
        lv.setSkewForCentre (-12.0f);
        layout.add (fixedFloat (id::stage (s, id::level), "param.level", lv, 0.0f, dbText, "dB", n));
        layout.add (fixedBool (id::stage (s, id::invert), "param.invert", false, n));
        NormalisableRange<float> fr (0.0f, 5000.0f, 1.0f);
        fr.setSkewForCentre (200.0f);
        layout.add (fixedFloat (id::stage (s, id::fadeIn), "param.fadeIn", fr, 0.0f, msText, "ms", n));
        layout.add (fixedFloat (id::stage (s, id::fadeOut), "param.fadeOut", fr, 0.0f, msText, "ms", n));
        layout.add (fixedFloat (id::stage (s, id::crossfade), "param.crossfade", { 0.0f, 500.0f, 1.0f }, 10.0f, msText, "ms", n));
    }
    layout.add (fixedBool (id::bOn, "param.bOn", true));
    layout.add (fixedFloat (id::rRoot, "param.rRoot", { 0.0f, 127.0f, 1.0f }, 60.0f, [] (float v, int) { return noteName (roundToInt (v)); }));
    layout.add (fixedFloat (id::rFine, "param.rFine", { -100.0f, 100.0f, 1.0f }, 0.0f, centText, "ct"));
    NormalisableRange<float> len (0.0f, 60.0f, 0.01f);
    len.setSkewForCentre (4.0f);
    layout.add (fixedFloat (id::rLength, "param.rLength", len, 0.0f, secText, "s"));

    layout.add (fixedChoice (id::linkMode, "param.linkMode", Linker::modeNames(), 0));
    layout.add (fixedFloat (id::linkAmount, "param.linkAmount", { 0.0f, 1.0f }, 0.5f, pctText));
    layout.add (fixedFloat (id::linkWet, "param.linkWet", { 0.0f, 1.0f }, 1.0f, pctText));
    layout.add (fixedFloat (id::linkOffset, "param.linkOffset", { -50.0f, 50.0f, 0.01f }, 0.0f, [] (float v, int) { return minus (String (v, 2) + " ms"); }, "ms"));
    layout.add (fixedFloat (id::linkP1, "param.linkP1", { 0.0f, 1.0f }, 0.2f, pctText));
    layout.add (fixedFloat (id::linkP2, "param.linkP2", { 0.0f, 1.0f }, 0.1f, pctText));

    layout.add (fixedFloat (id::pan, "param.pan", { -100.0f, 100.0f, 1.0f }, 0.0f,
                            [] (float v, int) { const int p = roundToInt (v); return p == 0 ? pb::tr ("value.center") : (p < 0 ? "L " + String (-p) : "R " + String (p)); }));
    layout.add (fixedFloat (id::pitch, "param.pitch", { -1200.0f, 1200.0f, 1.0f }, 0.0f, centText, "ct"));
    layout.add (fixedFloat (id::bend, "param.bend", { 0.0f, 24.0f, 1.0f }, 2.0f, [] (float v, int) { return pb::tr ("value.semitones", roundToInt (v)); }));
    layout.add (fixedFloat (id::velSens, "param.velSens", { 0.0f, 1.0f }, 0.7f, pctText));
    layout.add (fixedBool (id::keyTrack, "param.keyTrack", true));
    layout.add (fixedFloat (id::polyphony, "param.polyphony", { 1.0f, 64.0f, 1.0f }, 32.0f, [] (float v, int) { return String (roundToInt (v)); }));
    layout.add (fixedChoice (id::quality, "param.quality", { "Sinc", "Eco" }, 0));

    NormalisableRange<float> et (0.0f, 20.0f, 0.001f);
    et.setSkewForCentre (0.5f);
    const auto tensText = [] (float v, int) { return minus ((v > 0.005f ? "+" : "") + String (roundToInt (v * 100.0f)) + " %"); };
    for (int n = 1; n <= 3; ++n)
    {
        const String pre = StringArray { "prefix.env1", "prefix.env2", "prefix.env3" }[n - 1];
        layout.add (fixedFloat (id::env (n, "Delay"), "param.envDelay", et, 0.0f, envText, "s", pre));
        layout.add (fixedFloat (id::env (n, "Attack"), "param.envAttack", et, 0.002f, envText, "s", pre));
        layout.add (fixedFloat (id::env (n, "Hold"), "param.envHold", et, 0.0f, envText, "s", pre));
        layout.add (fixedFloat (id::env (n, "Decay"), "param.envDecay", et, 0.3f, envText, "s", pre));
        layout.add (fixedFloat (id::env (n, "Sustain"), "param.envSustain", { 0.0f, 1.0f }, n == 1 ? 1.0f : 0.0f, pctText, {}, pre));
        layout.add (fixedFloat (id::env (n, "Release"), "param.envRelease", et, n == 1 ? 0.08f : 0.3f, envText, "s", pre));
        layout.add (fixedFloat (id::env (n, "TensA"), "param.envTensA", { -1.0f, 1.0f }, 0.0f, tensText, {}, pre));
        layout.add (fixedFloat (id::env (n, "TensD"), "param.envTensD", { -1.0f, 1.0f }, 0.0f, tensText, {}, pre));
        layout.add (fixedFloat (id::env (n, "TensR"), "param.envTensR", { -1.0f, 1.0f }, 0.0f, tensText, {}, pre));
        layout.add (fixedBool (id::env (n, "Sync"), "param.envSync", false, pre));
    }

    NormalisableRange<float> rate (0.01f, 40.0f, 0.01f);
    rate.setSkewForCentre (2.0f);
    for (int n = 1; n <= 3; ++n)
    {
        const String pre = StringArray { "prefix.lfo1", "prefix.lfo2", "prefix.lfo3" }[n - 1];
        layout.add (fixedChoice (id::lfo (n, "Shape"), "param.lfoShape", lfoShapeNames(), 0, pre));
        layout.add (fixedFloat (id::lfo (n, "Delay"), "param.lfoDelay", et, 0.0f, envText, "s", pre));
        layout.add (fixedFloat (id::lfo (n, "Attack"), "param.lfoAttack", et, 0.0f, envText, "s", pre));
        layout.add (fixedFloat (id::lfo (n, "Rate"), "param.lfoRate", rate, 2.0f, [] (float v, int) { return String (v, v < 10.0f ? 2 : 1) + " Hz"; }, "Hz", pre));
        layout.add (fixedChoice (id::lfo (n, "Beats"), "param.lfoBeats", lfoBeatNames(), 3, pre));
        layout.add (fixedBool (id::lfo (n, "Sync"), "param.lfoSync", false, pre));
        layout.add (fixedFloat (id::lfo (n, "Depth"), "param.lfoDepth", { 0.0f, 1.0f }, 1.0f, pctText, {}, pre));
    }

    layout.add (fixedChoice (id::filterType, "param.filterType", filterTypeNames(), 0));
    NormalisableRange<float> cut (20.0f, 20000.0f, 1.0f);
    cut.setSkewForCentre (1000.0f);
    layout.add (fixedFloat (id::cutoff, "param.cutoff", cut, 20000.0f,
                            [] (float v, int) { return v >= 1000.0f ? String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz" : String (roundToInt (v)) + " Hz"; }, "Hz"));
    layout.add (fixedFloat (id::resonance, "param.resonance", { 0.0f, 1.0f }, 0.0f, pctText));
    layout.add (fixedFloat (id::filterKey, "param.filterKey", { 0.0f, 1.0f }, 0.0f, pctText));
    layout.add (fixedFloat (id::drive, "param.drive", { 0.0f, 1.0f }, 0.0f, pctText));
    NormalisableRange<float> gl (0.0f, 2000.0f, 1.0f);
    gl.setSkewForCentre (200.0f);
    layout.add (fixedFloat (id::glide, "param.glide", gl, 0.0f, msText, "ms"));
    // neu (hinten angehängt): Stimmen mono/poly und Legato
    layout.add (fixedBool (id::mono, "param.mono", false));
    layout.add (fixedBool (id::legato, "param.legato", false));
    // neu: Declick (kurze Blenden an Start, Ende, Note-Off, Stimmenwechsel), 0 = aus
    layout.add (fixedFloat (id::declick, "param.declick", { 0.0f, 20.0f, 0.1f }, 3.0f,
                            [] (float v, int) { return v < 0.05f ? pb::tr ("kit.off") : String (v, 1) + " ms"; }, "ms"));
    // neu: Power-Taster der Kopfleiste (Host-Bypass), Ausgang stumm
    layout.add (fixedBool (id::bypass, "param.bypass", false));
    // neu: Gate – Note-Off bricht den Klang sofort ab (auch One-Shot); aus = wie bisher
    layout.add (fixedBool (id::gate, "param.gate", false));
    return layout;
}

MixerProcessor::MixerProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", AudioChannelSet::stereo(), true)),
      params (*this, nullptr, "PBMixerParams", createLayout())
{
    volumeParam = params.getRawParameterValue (id::volume);
    bypassParam = params.getRawParameterValue (id::bypass);
    for (auto& b : bakeRequested) b.store (false);
    for (int l = 1; l <= 3; ++l) storeLfoCurve (l, LfoShapes::fromShape (LfoShape::sine));   // eigene Form: Vorlage Sinus
    for (int i = 0; i < maxModSlots; ++i) { modSrc[(size_t) i].store (-1); modTgt[(size_t) i].store (-1); modAmt[(size_t) i].store (0.0f); }
    fx.addChangeListener (this);
    fx.onSlotRemoved = [this] (int slotId)
    {
        windows.erase (slotId);
        if (auto s = fx.find (slotId); s != nullptr && s->plugin != nullptr)
        {
            s->plugin->removeListener (this);
            listened.erase (std::remove (listened.begin(), listened.end(), s->plugin.get()), listened.end());
        }
    };
    for (auto* p : getParameters())
        if (auto* r = dynamic_cast<RangedAudioParameter*> (p))
            params.addParameterListener (r->paramID, this);
    if (SystemStats::getEnvironmentVariable ("PB_MIXER_DEMO", {}).isNotEmpty())
        loadDemo();
    startTimerHz (20);
}

MixerProcessor::~MixerProcessor()
{
    stopTimer();
    worker.reset();
    for (auto* p : listened) p->removeListener (this);
    listened.clear();
    windows.clear();
    fx.onSlotRemoved = nullptr;
    fx.removeChangeListener (this);
    for (auto* p : getParameters())
        if (auto* r = dynamic_cast<RangedAudioParameter*> (p))
            params.removeParameterListener (r->paramID, this);
    worker.reset();
}

const String MixerProcessor::getName() const
{
   #ifdef JucePlugin_Name
    return JucePlugin_Name;
   #else
    return "PB Mixer";
   #endif
}

bool MixerProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == AudioChannelSet::stereo() && layouts.getMainInputChannelSet() == AudioChannelSet::disabled();
}

//==============================================================================
StageSettings MixerProcessor::stageSettings (int s) const
{
    const auto p = [this, s] (const char* n) { return params.getRawParameterValue (id::stage (s, n))->load(); };
    StageSettings st;
    st.start = p (id::start);
    st.end = p (id::end);
    st.loopStart = p (id::loopStart);
    st.loopEnd = p (id::loopEnd);
    st.octave = roundToInt (p (id::octave));
    st.cents = p (id::cents);
    st.mode = (PlayMode) jlimit (0, 2, roundToInt (p (id::mode)));
    st.levelDb = p (id::level);
    st.invert = p (id::invert) > 0.5f;
    st.fadeInMs = p (id::fadeIn);
    st.fadeOutMs = p (id::fadeOut);
    st.crossfadeMs = p (id::crossfade);
    return st;
}

SamplerSettings MixerProcessor::samplerSettings() const
{
    const auto p = [this] (const char* n) { return params.getRawParameterValue (n)->load(); };
    SamplerSettings s;
    s.polyphony = roundToInt (p (id::polyphony));
    s.bendRange = p (id::bend);
    s.keyTrack = p (id::keyTrack) > 0.5f;
    s.velocitySens = p (id::velSens);
    s.pitchCents = p (id::pitch);
    s.eco = p (id::quality) > 0.5f;
    panGains (p (id::pan) / 100.0f, s.panL, s.panR);
    s.pan = p (id::pan) / 100.0f;
    s.glideMs = p (id::glide);
    s.mono = p (id::mono) > 0.5f;
    s.legato = p (id::legato) > 0.5f;
    s.gate = p (id::gate) > 0.5f;
    s.declickMs = p (id::declick);
    s.bpm = hostBpm.load();
    for (int n = 1; n <= 3; ++n)
    {
        const auto q = [this, n] (const char* name) { return params.getRawParameterValue (id::env (n, name))->load(); };
        auto& e = s.env[(size_t) n - 1];
        e.delay = q ("Delay"); e.attack = q ("Attack"); e.hold = q ("Hold"); e.decay = q ("Decay");
        e.sustain = q ("Sustain"); e.release = q ("Release");
        e.tensionA = q ("TensA"); e.tensionD = q ("TensD"); e.tensionR = q ("TensR");
        s.envSync[(size_t) n - 1] = q ("Sync") > 0.5f;
        const auto l = [this, n] (const char* name) { return params.getRawParameterValue (id::lfo (n, name))->load(); };
        auto& lf = s.lfo[(size_t) n - 1];
        lf.shape = (LfoShape) jlimit (0, 3, roundToInt (l ("Shape")));
        lf.delay = l ("Delay"); lf.attack = l ("Attack"); lf.rateHz = l ("Rate");
        lf.beats = lfoBeatValue (roundToInt (l ("Beats")));
        lf.sync = l ("Sync") > 0.5f;
        lf.depth = l ("Depth");
        lf.table = &lfoTables[(size_t) n - 1][(size_t) lfoTableIndex[(size_t) n - 1].load()];
    }
    s.filter.type = (FilterType) jlimit (0, 6, roundToInt (p (id::filterType)));
    s.filter.cutoff = p (id::cutoff);
    s.filter.resonance = p (id::resonance);
    s.filter.keyTrack = p (id::filterKey);
    s.filter.drive = p (id::drive);
    for (int i = 0; i < maxModSlots; ++i)
        s.mods[(size_t) i] = { modSrc[(size_t) i].load(), modTgt[(size_t) i].load(), modAmt[(size_t) i].load() };
    return s;
}

bool MixerProcessor::isBActive() const
{
    return sourceB != nullptr && params.getRawParameterValue (id::bOn)->load() > 0.5f;
}

//==============================================================================
void MixerProcessor::prepareToPlay (double sr, int bs)
{
    const bool rateChanged = std::abs (sr - sampleRate) > 0.5;
    sampleRate = sr;
    blockSize = bs;
    if (rendering.load()) fxPreparePending = true;   // Ketten gehören gerade dem Rechen-Thread
    else fx.prepare (sr, bs);
    sampler.prepare (sr, bs);
    volume.reset (sr, 0.02);
    volume.setCurrentAndTargetValue (Decibels::decibelsToGain (volumeParam->load(), -60.0f));
    if (rateChanged)
        MessageManager::callAsync ([safe = WeakReference<MixerProcessor> (this)] { if (auto* s = safe.get()) s->requestRender(); });
}

void MixerProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi)
{
    ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    buffer.clear();
    if (buffer.getNumChannels() < 2)
        return;

    bool stopped = false;
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            if (auto bpm = pos->getBpm())
                hostBpm.store (*bpm);
            const bool playing = pos->getIsPlaying();
            stopped = wasPlaying && ! playing;
            wasPlaying = playing;
        }
    keyboardState.processNextMidiBuffer (midi, 0, n, true);   // Bildschirm-Tastatur
    for (const auto meta : midi)
        if (meta.getMessage().isNoteOn())
            notesIn.fetch_add (1);
    auto settings = samplerSettings();
    if (listen.load() != stageR)
        settings.filter.type = FilterType::off;   // der Filter gehört zum Ergebnis; Solo A/B klingt ungefiltert
    if (stopped && settings.gate)
        sampler.allNotesOff (false);   // Gate: Transport-Stopp beendet alles sofort (Declick-Blende)
    sampler.render (buffer, 0, n, midi, settings);
    fx.process (buffer, currentLiveMask.load(), getPlayHead());   // ungebackene Ketten als Vorschau hinter den Stimmen

    volume.setTargetValue (Decibels::decibelsToGain (volumeParam->load(), -60.0f));
    if (volume.isSmoothing())
    {
        auto* l = buffer.getWritePointer (0);
        auto* r = buffer.getWritePointer (1);
        for (int i = 0; i < n; ++i) { const float g = volume.getNextValue(); l[i] *= g; r[i] *= g; }
    }
    else
        buffer.applyGain (volume.getTargetValue());
    if (bypassParam != nullptr && bypassParam->load() > 0.5f)
        buffer.clear();

    if (recording.load() && recordBuffer.getNumSamples() > 0)
    {
        const int cap = recordBuffer.getNumSamples();
        int pos = recordPos.load();
        for (int i = 0; i < n; ++i)
        {
            recordBuffer.setSample (0, pos, buffer.getSample (0, i));
            recordBuffer.setSample (1, pos, buffer.getSample (1, i));
            pos = (pos + 1) % cap;
        }
        recordPos.store (pos);
        recordFill.store (jmin (cap, recordFill.load() + n));
    }
    const float peak = jmax (buffer.getMagnitude (0, 0, n), buffer.getMagnitude (1, 0, n));
    if (peak > outputPeak.load()) outputPeak.store (peak);
    midi.clear();
}

//==============================================================================
// Rechnen: Stufen bearbeiten, verknüpfen, Ergebnis -> Sampler

void MixerProcessor::parameterChanged (const String& pid, float)
{
    paramVersion.fetch_add (1);   // Anzeigen (Hüllkurve, LFO, Filter) zeichnen beim nächsten Takt neu
    if (affectsRender (pid))
        MessageManager::callAsync ([safe = WeakReference<MixerProcessor> (this)] { if (auto* s = safe.get()) s->requestRender(); });
}

void MixerProcessor::requestRender()
{
    renderWanted = true;
    renderDue = Time::getMillisecondCounter() + 120;   // beim Drehen nicht jede Zwischenstellung rechnen
}

void MixerProcessor::timerCallback()
{
    sampler.collectGarbage();
    if (! rendering.load())
        fx.poll();

    // Plugin-Regler in einer gebackenen Kette gedreht: neu backen (entprellt)
    if (pluginChanged.exchange (false) && (isStageBaked (stageA) || isStageBaked (stageB) || isStageBaked (stageR)))
    {
        renderWanted = true;
        renderDue = Time::getMillisecondCounter() + 300;
    }

    const auto mask = liveMask();
    currentLiveMask.store (mask);
    int lat = 0;
    for (int c = 0; c < numStages; ++c)
        if ((mask & (1u << c)) != 0)
            lat += fx.latency (c);
    if (lat != latency)
    {
        latency = lat;
        setLatencySamples (latency);
    }

    if (renderWanted && Time::getMillisecondCounter() >= renderDue && ! rendering.load())
        startRender();
}

unsigned MixerProcessor::liveMask() const
{
    unsigned m = 0;
    switch (listen.load())
    {
        case stageA:   // nur A vorhören: nur die Kette von A, falls sie nicht gebacken ist
            if (isChainLive (stageA)) m |= 1u << stageA;
            break;
        case stageB:   // B allein: B ist ohne aktives B nicht gebacken, dann läuft seine Kette live
            if (fx.hasActive (stageB) && ! isStageBaked (stageB)) m |= 1u << stageB;
            break;
        default:
            if (isChainLive (stageA)) m |= 1u << stageA;
            if (isChainLive (stageR)) m |= 1u << stageR;
            break;
    }
    return m;
}

bool MixerProcessor::canListen (int s) const
{
    if (s == stageR) return true;
    return isPositiveAndBelow (s, (int) numStages) && hasSource (s);
}

void MixerProcessor::setListenStage (int s)
{
    s = jlimit (0, 2, s);
    if (! canListen (s)) s = stageR;
    if (listen.exchange (s) == s) return;
    applyListen();
}

void MixerProcessor::applyListen()
{
    auto s = listen.load();
    if (! canListen (s)) { s = stageR; listen.store (s); }
    sampler.setSample (plays[(size_t) s]);
    currentLiveMask.store (liveMask());
    sendChangeMessage();
}

bool MixerProcessor::isStageBaked (int s) const
{
    if (! fx.hasActive (s))
        return false;
    if ((s == stageA || s == stageB) && isBActive())
        return true;   // mit B werden A und B immer vor dem Verknüpfen gebacken
    return s != stageB && bakeRequested[(size_t) s].load();
}

bool MixerProcessor::isChainLive (int s) const
{
    if (s == stageB || ! fx.hasActive (s))
        return false;
    return ! isStageBaked (s);
}

void MixerProcessor::setBaked (int s, bool b)
{
    bakeRequested[(size_t) jlimit (0, 2, s)].store (b);
    requestRender();
    sendChangeMessage();
}

LinkSettings MixerProcessor::linkSettings() const
{
    const auto p = [this] (const char* n) { return params.getRawParameterValue (n)->load(); };
    LinkSettings l;
    l.mode = (LinkMode) jlimit (0, 8, roundToInt (p (id::linkMode)));
    l.amount = p (id::linkAmount);
    l.wet = p (id::linkWet);
    l.offsetB = roundToInt (p (id::linkOffset) * 0.001 * sampleRate);
    const float p1 = p (id::linkP1), p2 = p (id::linkP2);
    switch (l.mode)
    {
        case LinkMode::amplitude: l.param1 = p1 * 200.0f; break;                                // Glätten ms
        case LinkMode::phase:     l.param1 = 0.1f + p1 * 9.9f; break;                           // Tiefe ms
        case LinkMode::envelope:  l.param1 = 0.5f + p1 * 99.5f; l.param2 = 5.0f + p2 * 995.0f; break;   // Attack/Release ms
        case LinkMode::voice:     l.param1 = 8.0f + p1 * 56.0f; l.param2 = p2 * 0.95f; break;          // Bänder, Glätten
        case LinkMode::room:      l.param1 = p1 * 200.0f; l.param2 = 0.05f + p2 * 0.95f; break;        // Vorverzögerung ms, Länge
        case LinkMode::morph:     l.param1 = p1 * 0.95f; break;                                         // Glätten
        default:                  l.param1 = p1; l.param2 = p2; break;
    }
    return l;
}

double MixerProcessor::alignB()
{
    const auto a = consumedAB[0], b = consumedAB[1];
    if (a == nullptr || b == nullptr)
        return 0.0;
    const int lag = Linker::align (*a, *b, sampleRate);
    // lag = Versatz, um den B verschoben werden muss (negativ = früher)
    const double ms = lag * 1000.0 / sampleRate;
    if (auto* p = params.getParameter (id::linkOffset))
        p->setValueNotifyingHost (p->convertTo0to1 ((float) ms));
    return ms;
}

//==============================================================================
// Effektketten

bool MixerProcessor::loadEffect (int s, const File& file, String& error)
{
    auto p = catalog.load (file, PluginCatalog::Kind::effect, sampleRate, blockSize, error);
    if (p == nullptr)
        return false;
    if (fx.add (jlimit (0, 2, s), std::move (p), -1, error) == nullptr)
        return false;
    updateListeners();
    return true;
}

void MixerProcessor::openWindow (int slotId)
{
    if (auto it = windows.find (slotId); it != windows.end())
    {
        it->second->toFront (true);
        return;
    }
    auto slot = fx.find (slotId);
    if (slot == nullptr || slot->plugin == nullptr)
        return;
    WeakReference<MixerProcessor> safe (this);
    windows[slotId] = createPluginWindow (*slot->plugin, slot->getName(), [safe, slotId]
    {
        MessageManager::callAsync ([safe, slotId] { if (auto* s = safe.get()) s->closeWindow (slotId); });
    });
}

void MixerProcessor::changeListenerCallback (ChangeBroadcaster*)
{
    updateListeners();
    requestRender();   // Kette geändert: gebackene Stufen neu rechnen, Live-Maske neu bestimmen
    sendChangeMessage();
}

void MixerProcessor::updateListeners()
{
    for (int c = 0; c < numStages; ++c)
        for (auto& s : fx.chain (c))
            if (s->plugin != nullptr && std::find (listened.begin(), listened.end(), s->plugin.get()) == listened.end())
            {
                s->plugin->addListener (this);
                listened.push_back (s->plugin.get());
            }
}

void MixerProcessor::audioProcessorParameterChanged (AudioProcessor*, int, float)
{
    // kann vom Audio-Thread kommen: nur merken; der Timer backt neu, falls eine Kette gebacken ist
    pluginChanged.store (true);
}

void MixerProcessor::audioProcessorChanged (AudioProcessor* p, const AudioProcessorListener::ChangeDetails& d)
{
    if (d.programChanged || d.nonParameterStateChanged)
        audioProcessorParameterChanged (p, 0, 0.0f);
}

void MixerProcessor::startRender()
{
    renderWanted = false;
    worker.reset();
    if (sourceA == nullptr && sourceB == nullptr)
    {
        ++renderGeneration;   // späte Ergebnisse eines abgebrochenen Rechnens verwerfen
        editedStages = {};
        consumedAB = {};
        rawResult = nullptr;
        plays = {};
        rendering.store (false);
        phase.store ((int) RenderPhase::idle);
        applyListen();
        return;
    }

    const auto a = sourceA;
    const bool bActive = isBActive();
    const auto b = sourceB;   // auch ohne aktives B bearbeiten, damit man B allein vorhören kann
    const std::array<StageSettings, numStages> st { stageSettings (stageA), stageSettings (stageB), stageSettings (stageR) };
    const int root = roundToInt (params.getRawParameterValue (id::rRoot)->load());
    const double fine = params.getRawParameterValue (id::rFine)->load();
    const double length = params.getRawParameterValue (id::rLength)->load();
    const double sr = sampleRate;
    const auto link = linkSettings();
    const auto tools = resultTools;
    const bool bakeA = a != nullptr && isStageBaked (stageA), bakeB = b != nullptr && bActive && isStageBaked (stageB),
               bakeR = a != nullptr && isStageBaked (stageR);
    auto* chains = &fx;
    const auto generation = ++renderGeneration;

    // Fortschritt: Schritte mit groben Gewichten (Backen und spektrale Arten dauern am längsten)
    const bool spectral = link.mode == LinkMode::voice || link.mode == LinkMode::room || link.mode == LinkMode::morph || link.mode == LinkMode::ring;
    const float wEdit = 1.0f, wBake = 4.0f, wLink = bActive && b != nullptr ? (spectral ? 4.0f : 1.0f) : 0.3f, wPrep = 0.5f;
    const float total = wEdit + (bakeA ? wBake : 0.0f) + (b != nullptr ? wEdit : 0.0f) + (bakeB ? wBake : 0.0f)
                      + (a != nullptr ? wLink + wEdit + (bakeR ? wBake : 0.0f) : 0.0f) + wPrep;
    auto* ph = &phase;
    auto* base = &phaseBase;
    auto* span = &phaseSpan;
    auto* step = &stepProgress;
    auto done = std::make_shared<float> (0.0f);
    const auto enter = [ph, base, span, step, done, total] (RenderPhase p, float weight)
    {
        step->store (0.0f);
        base->store (*done / total);
        span->store (weight / total);
        ph->store ((int) p);
        *done += weight;
    };

    phase.store ((int) RenderPhase::editing);
    phaseBase.store (0.0f);
    phaseSpan.store (0.0f);
    stepProgress.store (0.0f);
    rendering.store (true);
    worker = std::make_unique<Worker> ([=, safe = WeakReference<MixerProcessor> (this)] (Worker& w)
    {
        const auto finish = [safe, generation, this] (std::shared_ptr<Rendered> result)
        {
            const auto apply = [safe, result, generation]
            {
                if (auto* self = safe.get())
                {
                    if (generation != self->renderGeneration)
                        return;   // ein neueres Rechnen läuft schon; dessen Ende meldet sich selbst
                    self->rendering.store (false);
                    self->phase.store ((int) RenderPhase::idle);
                    if (self->fxPreparePending)
                    {
                        self->fxPreparePending = false;
                        self->fx.prepare (self->sampleRate, self->blockSize);
                    }
                    if (result == nullptr)
                    {
                        self->sendChangeMessage();
                        return;
                    }
                    self->editedStages = result->stages;
                    self->consumedAB = result->consumed;
                    self->rawResult = result->raw;
                    self->plays = result->plays;
                    self->applyListen();
                }
            };
            if (syncApply) apply();
            else MessageManager::callAsync (apply);
        };

        bool exclusive = false;
        const auto through = [&] (int chain, AudioBuffer<float>& audio)
        {
            if (! exclusive) { chains->beginExclusive(); exclusive = true; }
            audio = chains->renderThrough (chain, audio, sr, 10.0, &w.cancel, step);
        };

        auto result = std::make_shared<Rendered>();
        std::shared_ptr<EditedSound> eA, eB;
        if (a != nullptr)
        {
            enter (RenderPhase::editing, wEdit);
            eA = std::make_shared<EditedSound> (SoundTools::edit (*a, st[stageA], sr));
            if (bakeA) { enter (RenderPhase::bakeA, wBake); through (stageA, eA->sound.audio); }
            result->stages[stageA] = eA;
        }
        if (b != nullptr)
        {
            enter (RenderPhase::editing, wEdit);
            eB = std::make_shared<EditedSound> (SoundTools::edit (*b, st[stageB], sr));
            if (bakeB) { enter (RenderPhase::bakeB, wBake); through (stageB, eB->sound.audio); }
            result->stages[stageB] = eB;
        }

        // Einzeln vorhören: A und B so, wie sie in die Verknüpfung gehen (bearbeitet, ggf. gebacken)
        if (eA != nullptr) result->plays[stageA] = PlaySample::from (*eA, root, fine);
        if (eB != nullptr) result->plays[stageB] = PlaySample::from (*eB, root, fine);

        if (eA == nullptr)   // nur B geladen: kein Ergebnis, aber B lässt sich hören
        {
            if (exclusive) chains->endExclusive();
            finish (w.cancel.load() ? nullptr : result);
            return;
        }

        const auto linkB = bActive ? eB : nullptr;
        // Länge des Ergebnisses: eingestellt, sonst die längere Quelle
        int L = length > 0.0005 ? (int) (length * sr) : eA->sound.length();
        if (length <= 0.0005 && linkB != nullptr)
            L = jmax (L, linkB->sound.length());

        enter (RenderPhase::linking, wLink);
        Sound raw;
        raw.sampleRate = sr;
        auto aC = std::make_shared<AudioBuffer<float>> (SoundTools::consume (*eA, L, st[stageA].crossfadeMs));
        if (linkB != nullptr)
        {
            auto bC = std::make_shared<AudioBuffer<float>> (SoundTools::consume (*linkB, L, st[stageB].crossfadeMs));
            raw.audio = Linker::link (*aC, *bC, sr, link, &w.cancel);
            result->consumed = { aC, bC };
        }
        else
            raw.audio = *aC;

        if (w.cancel.load())
        {
            if (exclusive) chains->endExclusive();
            finish (nullptr);
            return;
        }

        enter (RenderPhase::editing, wEdit);
        result->raw = std::make_shared<Sound> (raw);
        auto r = SoundTools::edit (raw, st[stageR], sr);
        for (auto t : tools)
            SoundTools::apply ((SoundTools::Tool) t, r.sound.audio);
        r.loopStart = jmin (r.loopStart, r.sound.length());
        r.loopEnd = jmin (r.loopEnd, r.sound.length());
        if (bakeR) { enter (RenderPhase::bakeR, wBake); through (stageR, r.sound.audio); }
        if (exclusive) chains->endExclusive();

        enter (RenderPhase::preparing, wPrep);
        result->plays[stageR] = PlaySample::from (r, root, fine);
        result->stages[stageR] = std::make_shared<EditedSound> (std::move (r));
        finish (result);
    });
    worker->startThread (Thread::Priority::normal);
}

std::shared_ptr<const EditedSound> MixerProcessor::edited (int s) const
{
    return isPositiveAndBelow (s, (int) numStages) ? editedStages[(size_t) s] : nullptr;
}

bool MixerProcessor::waitForIdle (int timeoutMs)
{
   #if JUCE_MODAL_LOOPS_PERMITTED
    const auto end = Time::getMillisecondCounter() + (uint32) timeoutMs;
    MessageManager::getInstance()->runDispatchLoopUntil (5);   // asynchrone Anforderungen (Parameter) zuerst ankommen lassen
    while (Time::getMillisecondCounter() < end)
    {
        if (renderWanted && ! rendering.load())
            startRender();
        if (! renderWanted && ! rendering.load())
        {
            timerCallback();   // Live-Maske und Latenz aktualisieren
            return true;
        }
        MessageManager::getInstance()->runDispatchLoopUntil (5);
    }
    return false;
   #else
    ignoreUnused (timeoutMs);
    return true;
   #endif
}

//==============================================================================
// Quellen

File MixerProcessor::defaultSoundsFolder()
{
    return BakeStore::documentsRoot().getChildFile ("Sounds");
}

File MixerProcessor::defaultExportFolder()
{
    return BakeStore::documentsRoot().getChildFile ("Export");
}

File MixerProcessor::copyIntoSounds (const File& f)
{
    const auto folder = soundsFolder();
    if (f.isAChildOf (folder))
        return f;
    folder.createDirectory();
    // kurzer Inhalts-Hash (FNV-1a über die Datei), damit gleiche Namen verschiedener Dateien sich nicht überschreiben
    uint64 h = 1469598103934665603ULL;
    {
        FileInputStream in (f);
        char buf[65536];
        while (in.openedOk() && ! in.isExhausted())
        {
            const int n = in.read (buf, (int) sizeof (buf));
            if (n <= 0) break;
            for (int i = 0; i < n; ++i) { h ^= (uint8) buf[i]; h *= 1099511628211ULL; }
        }
    }
    const auto hash = String::toHexString ((int64) h).paddedLeft ('0', 16).substring (0, 8);
    const auto dest = folder.getChildFile (hash + "_" + f.getFileName());
    if (! dest.existsAsFile())
        f.copyFileTo (dest);
    return dest.existsAsFile() ? dest : f;
}

void MixerProcessor::setSource (int s, std::shared_ptr<Sound> sound, const String& name, const File& stored)
{
    if (s == stageB) { sourceB = sound; nameB = name; fileB = stored; }
    else             { sourceA = sound; nameA = name; fileA = stored; }
    requestRender();
    sendChangeMessage();
}

bool MixerProcessor::loadSource (int s, const File& file, String& error)
{
    auto sound = SoundTools::load (file, error);
    if (sound == nullptr)
        return false;
    (s == stageB ? undoB : undoA).reset();
    setSource (s, sound, file.getFileNameWithoutExtension(), copyIntoSounds (file));
    if (s == stageB)
        if (auto* p = params.getParameter (id::bOn))
            p->setValueNotifyingHost (1.0f);
    return true;
}

void MixerProcessor::clearSource (int s)
{
    (s == stageB ? undoB : undoA).reset();
    setSource (s, nullptr, {}, {});
}

void MixerProcessor::applyTool (int s, SoundTools::Tool tool)
{
    if (s == stageR)
    {
        resultTools.push_back ((int) tool);
        requestRender();
        sendChangeMessage();
        return;
    }
    const auto current = source (s);
    if (current == nullptr)
        return;
    auto copy = std::make_shared<Sound> (*current);
    SoundTools::apply (tool, copy->audio);
    (s == stageB ? undoB : undoA) = std::make_shared<Sound> (*current);

    // bearbeitete Fassung als Datei sichern, damit das Projekt sie wieder findet
    const auto base = (s == stageB ? nameB : nameA);
    const auto folder = soundsFolder();
    folder.createDirectory();
    auto f = folder.getChildFile (File::createLegalFileName (base + " (bearbeitet) " + Uuid().toString().substring (0, 6)) + ".wav");
    String err;
    BakeStore::writeAudio (f, copy->audio, copy->length(), copy->sampleRate, err);
    setSource (s, copy, base, f);
}

bool MixerProcessor::canUndo (int s) const
{
    if (s == stageR) return ! resultTools.empty();
    return (s == stageB ? undoB : undoA) != nullptr;
}

void MixerProcessor::undo (int s)
{
    if (s == stageR)
    {
        if (! resultTools.empty()) resultTools.pop_back();
        requestRender();
        sendChangeMessage();
        return;
    }
    auto& u = (s == stageB ? undoB : undoA);
    if (u == nullptr)
        return;
    auto prev = u;
    u.reset();
    const auto base = (s == stageB ? nameB : nameA);
    auto f = soundsFolder().getChildFile (File::createLegalFileName (base + " (undo) " + Uuid().toString().substring (0, 6)) + ".wav");
    String err;
    BakeStore::writeAudio (f, prev->audio, prev->length(), prev->sampleRate, err);
    setSource (s, prev, base, f);
}

int MixerProcessor::detectRoot()
{
    const auto r = edited (stageR);
    if (r == nullptr)
        return -1;
    const int note = SoundTools::detectRootNote (r->sound);
    if (note >= 0)
        if (auto* p = params.getParameter (id::rRoot))
            p->setValueNotifyingHost (p->convertTo0to1 ((float) note));
    return note;
}

//==============================================================================
// Speichern / Laden

void MixerProcessor::getStateInformation (MemoryBlock& dest)
{
    {
        const ScopedLock sl (pendingLock);
        if (pendingState != nullptr)
        {
            copyXmlToBinary (*pendingState, dest);
            return;
        }
    }
    XmlElement root ("PBMIXER");
    root.setAttribute ("version", 2);
    if (editorWidth.load() > 0) root.setAttribute ("uiWidth", editorWidth.load());
    for (int s = 0; s < numStages; ++s)
        root.setAttribute ("bake" + String (s), bakeRequested[(size_t) s].load());
    root.addChildElement (fx.saveState().release());
    {
        auto* shapes = root.createNewChildElement ("LFOSHAPES");   // eigene LFO-Formen
        for (int l = 0; l < 3; ++l)
            shapes->setAttribute ("lfo" + String (l + 1), LfoShapes::toString (lfoCurves[(size_t) l]));
        auto* mods = root.createNewChildElement ("MODS");
        for (auto& [slot, m] : modulations())
        {
            auto* e = mods->createNewChildElement ("MOD");
            e->setAttribute ("source", m.source);
            e->setAttribute ("target", m.target);
            e->setAttribute ("amount", m.amount);
        }
    }
    {
        StringArray t;
        for (auto v : resultTools) t.add (String (v));
        root.setAttribute ("rTools", t.joinIntoString (","));
    }
    if (auto p = params.copyState().createXml())
        root.addChildElement (p.release());

    int64 total = (fileA.existsAsFile() ? fileA.getSize() : 0) + (fileB.existsAsFile() ? fileB.getSize() : 0);
    const bool embed = total > 0 && total < (int64) 50 * 1024 * 1024;
    for (int s : { (int) stageA, (int) stageB })
    {
        const auto& f = s == stageB ? fileB : fileA;
        if (source (s) == nullptr)
            continue;
        auto* e = root.createNewChildElement ("SOURCE");
        e->setAttribute ("stage", s == stageB ? "B" : "A");
        e->setAttribute ("name", sourceName (s));
        e->setAttribute ("file", f.getFullPathName());
        e->setAttribute ("fileName", f.getFileName());
        if (embed && f.existsAsFile())
        {
            MemoryBlock data;
            f.loadFileAsData (data);
            e->addTextElement (data.toBase64Encoding());
        }
    }
    copyXmlToBinary (root, dest);
}

void MixerProcessor::setStateInformation (const void* data, int size)
{
    auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName ("PBMIXER"))
        return;
    if (MessageManager::existsAndIsCurrentThread())
    {
        applyState (*xml);
        return;
    }
    {
        const ScopedLock sl (pendingLock);
        pendingState = std::move (xml);
    }
    MessageManager::callAsync ([safe = WeakReference<MixerProcessor> (this)]
    {
        if (auto* self = safe.get())
        {
            std::unique_ptr<XmlElement> x;
            {
                const ScopedLock sl (self->pendingLock);
                x = std::move (self->pendingState);
            }
            if (x != nullptr)
                self->applyState (*x);
        }
    });
}

void MixerProcessor::applyState (const XmlElement& xml)
{
    if (xml.getIntAttribute ("version") < 2)
        return;   // Version 1 (Instrumente) wird nicht übernommen
    worker.reset();
    rendering.store (false);
    windows.clear();
    for (auto* pl : listened) pl->removeListener (this);
    listened.clear();
    if (auto* p = xml.getChildByName (params.state.getType()))
        params.replaceState (ValueTree::fromXml (*p));
    editorWidth.store (xml.getIntAttribute ("uiWidth", 0));
    for (int s = 0; s < numStages; ++s)
        bakeRequested[(size_t) s].store (xml.getBoolAttribute ("bake" + String (s)));
    for (int l = 0; l < 3; ++l)
    {
        const auto* shapes = xml.getChildByName ("LFOSHAPES");
        const auto text = shapes != nullptr ? shapes->getStringAttribute ("lfo" + String (l + 1)) : String();
        storeLfoCurve (l + 1, text.isNotEmpty() ? LfoShapes::fromString (text) : LfoShapes::fromShape (LfoShape::sine));
    }
    for (int i = 0; i < maxModSlots; ++i) { modSrc[(size_t) i].store (-1); modTgt[(size_t) i].store (-1); modAmt[(size_t) i].store (0.0f); }
    if (auto* mods = xml.getChildByName ("MODS"))
        for (auto* e : mods->getChildWithTagNameIterator ("MOD"))
        {
            // Quellen sind seit dem Hörtest nur noch die drei LFOs (ältere Test-Projekte konnten Hüllkurven 2/3,
            // Velocity und Taste zuweisen - die wären unsichtbar und nicht mehr zu entfernen)
            const int src = e->getIntAttribute ("source");
            if (src < (int) ModSource::lfo1 || src > (int) ModSource::lfo3)
                continue;
            addModulation ((ModSource) src, (ModTarget) jlimit (0, (int) ModTarget::count - 1, e->getIntAttribute ("target")),
                           (float) e->getDoubleAttribute ("amount"));
        }
    resultTools.clear();
    for (auto& t : StringArray::fromTokens (xml.getStringAttribute ("rTools"), ",", ""))
        if (t.isNotEmpty()) resultTools.push_back (jlimit (0, 6, t.getIntValue()));
    if (auto* chains = xml.getChildByName ("FXCHAINS"))
        fx.restoreState (*chains, [this] (const PluginDescription& d, double sr, int bs, String& e) { return catalog.create (d, sr, bs, e); });
    updateListeners();

    sourceA = sourceB = nullptr;
    undoA = undoB = nullptr;
    nameA = nameB = {};
    fileA = fileB = File();
    for (auto* e : xml.getChildWithTagNameIterator ("SOURCE"))
    {
        const int s = e->getStringAttribute ("stage") == "B" ? stageB : stageA;
        File f (e->getStringAttribute ("file"));
        if (! f.existsAsFile())
            f = soundsFolder().getChildFile (e->getStringAttribute ("fileName"));
        if (! f.existsAsFile())
        {
            const auto text = e->getAllSubText().trim();
            if (text.isNotEmpty())
            {
                MemoryBlock data;
                data.fromBase64Encoding (text);
                soundsFolder().createDirectory();
                f.replaceWithData (data.getData(), data.getSize());   // aus dem Projekt wiederherstellen
                if (! f.existsAsFile())
                {
                    f = soundsFolder().getChildFile (e->getStringAttribute ("fileName"));
                    f.replaceWithData (data.getData(), data.getSize());
                }
            }
        }
        String err;
        if (auto sound = f.existsAsFile() ? SoundTools::load (f, err) : nullptr)
        {
            if (s == stageB) { sourceB = sound; nameB = e->getStringAttribute ("name"); fileB = f; }
            else             { sourceA = sound; nameA = e->getStringAttribute ("name"); fileA = f; }
        }
    }
    requestRender();
    sendChangeMessage();
}

//==============================================================================
// Export

AudioBuffer<float> MixerProcessor::renderOffline (PlaySamplePtr smp, const std::vector<std::pair<int, MidiMessage>>& events,
                                                  int minLength, double sr, const SamplerSettings& settings, int& length)
{
    Sampler s;
    s.prepare (sr, 512);
    s.setSample (smp);
    const int sampleLen = smp != nullptr ? (int) (smp->data.getLength() * sr / smp->sampleRate) : 0;
    const int maxLength = minLength + (int) (sr * (settings.amp.release + 0.5)) + sampleLen;
    AudioBuffer<float> out (2, jmax (1, maxLength));
    out.clear();
    MidiBuffer block;
    size_t next = 0;
    int pos = 0;
    while (pos < maxLength)
    {
        const int n = jmin (512, maxLength - pos);
        block.clear();
        while (next < events.size() && events[next].first < pos + n)
        {
            block.addEvent (events[next].second, jmax (pos, events[next].first));
            ++next;
        }
        s.render (out, pos, n, block, settings);
        pos += n;
        if (next >= events.size() && pos >= minLength && s.activeVoices() == 0)
            break;
    }
    length = pos;
    return out;
}

namespace
{
    File uniqueFile (const File& dir, const String& base, const String& ext)
    {
        dir.createDirectory();
        auto f = dir.getChildFile (File::createLegalFileName (base) + ext);
        for (int i = 2; f.exists(); ++i)
            f = dir.getChildFile (File::createLegalFileName (base + " " + String (i)) + ext);
        return f;
    }
}

File MixerProcessor::exportResult (String& error)
{
    const auto r = edited (stageR);
    if (r == nullptr)
    {
        error = pb::tr ("err.noResult");
        return {};
    }
    const auto f = uniqueFile (exportFolder(), pb::tr ("file.result") + " " + noteName (roundToInt (params.getRawParameterValue (id::rRoot)->load())) + " " + Time::getCurrentTime().formatted ("%Y-%m-%d %H%M"), ".wav");
    if (! BakeStore::writeAudio (f, r->sound.audio, r->sound.length(), r->sound.sampleRate, error))
        return {};
    return f;
}

File MixerProcessor::exportNote (int note, int velocity, double holdSeconds, String& error)
{
    const auto smp = plays[stageR];   // immer das Ergebnis, auch beim Vorhören von A oder B
    if (smp == nullptr)
    {
        error = pb::tr ("err.noResult");
        return {};
    }
    const double sr = sampleRate;
    const int hold = (int) (holdSeconds * sr);
    std::vector<std::pair<int, MidiMessage>> ev { { 0, MidiMessage::noteOn (1, note, (uint8) jlimit (1, 127, velocity)) },
                                                  { hold, MidiMessage::noteOff (1, note) } };
    auto settings = samplerSettings();
    settings.gain *= Decibels::decibelsToGain (volumeParam->load(), -60.0f);
    int length = 0;
    auto audio = renderOffline (smp, ev, hold, sr, settings, length);
    const auto f = uniqueFile (exportFolder(), "PB Mixer " + noteName (note) + " v" + String (velocity) + " " + Time::getCurrentTime().formatted ("%Y-%m-%d %H%M"), ".wav");
    if (! BakeStore::writeAudio (f, audio, length, sr, error))
        return {};
    return f;
}

//==============================================================================
// Modulation

int MixerProcessor::addModulation (ModSource src, ModTarget tgt, float amount)
{
    int freeSlot = -1;
    for (int i = 0; i < maxModSlots; ++i)
    {
        if (modSrc[(size_t) i].load() == (int) src && modTgt[(size_t) i].load() == (int) tgt)
        {
            modAmt[(size_t) i].store (jlimit (-1.0f, 1.0f, amount));
            sendChangeMessage();
            return i;
        }
        if (freeSlot < 0 && modSrc[(size_t) i].load() < 0)
            freeSlot = i;
    }
    if (freeSlot < 0)
        return -1;
    modAmt[(size_t) freeSlot].store (jlimit (-1.0f, 1.0f, amount));
    modTgt[(size_t) freeSlot].store ((int) tgt);
    modSrc[(size_t) freeSlot].store ((int) src);
    sendChangeMessage();
    return freeSlot;
}

void MixerProcessor::setModulationAmount (int slot, float amount)
{
    if (isPositiveAndBelow (slot, maxModSlots))
        modAmt[(size_t) slot].store (jlimit (-1.0f, 1.0f, amount));
}

void MixerProcessor::removeModulation (int slot)
{
    if (! isPositiveAndBelow (slot, maxModSlots))
        return;
    modSrc[(size_t) slot].store (-1);
    modTgt[(size_t) slot].store (-1);
    modAmt[(size_t) slot].store (0.0f);
    sendChangeMessage();
}

std::vector<std::pair<int, ModSlot>> MixerProcessor::modulations() const
{
    std::vector<std::pair<int, ModSlot>> v;
    for (int i = 0; i < maxModSlots; ++i)
        if (modSrc[(size_t) i].load() >= 0)
            v.push_back ({ i, { modSrc[(size_t) i].load(), modTgt[(size_t) i].load(), modAmt[(size_t) i].load() } });
    return v;
}

//==============================================================================
// Phrase aus MIDI-Datei, Mitschnitt

File MixerProcessor::renderMidiFile (const File& midiFile, String& error)
{
    const auto smp = plays[stageR];   // immer das Ergebnis, auch beim Vorhören von A oder B
    if (smp == nullptr)
    {
        error = pb::tr ("err.noResult");
        return {};
    }
    FileInputStream in (midiFile);
    MidiFile mf;
    if (! in.openedOk() || ! mf.readFrom (in))
    {
        error = pb::tr ("err.midiRead");
        return {};
    }
    mf.convertTimestampTicksToSeconds();
    const double sr = sampleRate;
    std::vector<std::pair<int, MidiMessage>> ev;
    int last = 0;
    for (int t = 0; t < mf.getNumTracks(); ++t)
        for (auto* e : *mf.getTrack (t))
        {
            const auto& m = e->message;
            if (m.isNoteOnOrOff() || m.isPitchWheel() || m.isSustainPedalOn() || m.isSustainPedalOff())
            {
                const int pos = roundToInt (m.getTimeStamp() * sr);
                ev.push_back ({ pos, m });
                last = jmax (last, pos);
            }
        }
    if (ev.empty())
    {
        error = pb::tr ("err.midiEmpty");
        return {};
    }
    std::stable_sort (ev.begin(), ev.end(), [] (auto& a, auto& b) { return a.first < b.first; });
    auto settings = samplerSettings();
    settings.gain *= Decibels::decibelsToGain (volumeParam->load(), -60.0f);
    int length = 0;
    auto audio = renderOffline (smp, ev, last, sr, settings, length);
    const auto f = uniqueFile (exportFolder(), "PB Mixer " + midiFile.getFileNameWithoutExtension(), ".wav");
    if (! BakeStore::writeAudio (f, audio, length, sr, error))
        return {};
    return f;
}

void MixerProcessor::setRecording (bool on)
{
    recording.store (false);
    if (! on)
        return;
    recordBuffer.setSize (2, (int) (sampleRate * 60.0), false, true, false);
    recordBuffer.clear();
    recordPos.store (0);
    recordFill.store (0);
    recording.store (true);
}

File MixerProcessor::saveRecording (String& error)
{
    recording.store (false);
    const int fill = recordFill.load();
    if (fill <= 0 || recordBuffer.getNumSamples() == 0)
    {
        error = pb::tr ("err.recordingEmpty");
        return {};
    }
    const int cap = recordBuffer.getNumSamples();
    const int startPos = fill < cap ? 0 : recordPos.load();
    AudioBuffer<float> out (2, fill);
    for (int i = 0; i < fill; ++i)
        for (int ch = 0; ch < 2; ++ch)
            out.setSample (ch, i, recordBuffer.getSample (ch, (startPos + i) % cap));
    const auto f = uniqueFile (exportFolder(), pb::tr ("file.recording") + " " + Time::getCurrentTime().formatted ("%Y-%m-%d %H%M"), ".wav");
    if (! BakeStore::writeAudio (f, out, fill, sampleRate, error))
        return {};
    return f;
}

//==============================================================================
// Demo für Bildschirmfotos (PB_MIXER_DEMO=1): zwei erzeugte Sounds, Ring, Filter, zwei Modulationen

void MixerProcessor::loadDemo()
{
    const double sr = 48000.0;
    auto bell = std::make_shared<Sound>();
    bell->sampleRate = sr;
    bell->audio.setSize (2, (int) (2.4 * sr));
    auto vox = std::make_shared<Sound>();
    vox->sampleRate = sr;
    vox->audio.setSize (2, (int) (2.0 * sr));
    Random rnd (5);
    for (int i = 0; i < bell->length(); ++i)
    {
        const double t = i / sr;
        double v = 0.0;
        for (int h = 1; h <= 6; ++h)
            v += std::sin (MathConstants<double>::twoPi * 369.99 * h * (1.0 + 0.002 * h) * t) * std::exp (-t * (1.5 + h * 0.8)) / h;
        bell->audio.setSample (0, i, (float) (0.5 * v));
        bell->audio.setSample (1, i, (float) (0.5 * v * 0.95));
    }
    for (int i = 0; i < vox->length(); ++i)
    {
        const double t = i / sr;
        const double f = 110.0 * (1.0 + 0.01 * std::sin (MathConstants<double>::twoPi * 5.0 * t));
        const double saw = 2.0 * std::fmod (f * t, 1.0) - 1.0;
        const double env = jmin (1.0, t * 8.0) * (0.7 + 0.3 * std::sin (t * 3.0));
        vox->audio.setSample (0, i, (float) (0.35 * saw * env + 0.02 * (rnd.nextFloat() - 0.5f)));
        vox->audio.setSample (1, i, (float) (0.35 * saw * env));
    }
    sourceA = bell; nameA = "Bell_FSharp";
    sourceB = vox; nameB = "Vox_Ahh";
    const auto set = [this] (const String& pid, float v) { if (auto* p = params.getParameter (pid)) p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    set (id::stage (stageB, id::mode), 1.0f);
    set (id::stage (stageB, id::loopStart), 0.35f);
    set (id::stage (stageB, id::loopEnd), 0.8f);
    set (id::stage (stageB, id::octave), -1.0f);
    set (id::stage (stageB, id::cents), 12.0f);
    set (id::stage (stageR, id::mode), 1.0f);
    set (id::stage (stageR, id::loopStart), 0.5f);
    set (id::stage (stageR, id::loopEnd), 0.9f);
    set (id::stage (stageR, id::fadeOut), 40.0f);
    set (id::linkMode, (float) (int) LinkMode::ring);
    set (id::linkAmount, 1.0f);
    set (id::linkWet, 0.8f);
    set (id::filterType, 2.0f);
    set (id::cutoff, 2400.0f);
    set (id::resonance, 0.35f);
    set (id::filterKey, 0.5f);
    set (id::envAttack, 0.12f);
    set (id::envDecay, 0.3f);
    set (id::envSustain, 0.55f);
    set (id::envRelease, 0.6f);
    set (id::lfo (1, "Depth"), 0.4f);
    setLfoCurve (1, { { 0.0f, -1.0f, 0.6f }, { 0.35f, 1.0f, 0.0f }, { 0.5f, 0.2f, -0.5f }, { 0.75f, 0.6f, 0.0f }, { 1.0f, -1.0f, 0.0f } });   // eigene Form
    set (id::lfo (2, "Rate"), 0.5f);
    set (id::lfo (2, "Shape"), 1.0f);
    set (id::rRoot, 66.0f);
    addModulation (ModSource::lfo1, ModTarget::cutoff, 0.25f);
    addModulation (ModSource::lfo1, ModTarget::pan, 0.3f);
    addModulation (ModSource::lfo2, ModTarget::volume, -0.2f);
    syncApply = true;
    startRender();
    if (worker != nullptr) worker->waitForThreadToExit (20000);
    syncApply = false;
    renderWanted = false;
    if (SystemStats::getEnvironmentVariable ("PB_MIXER_DEMO", {}) == "solo")
        setListenStage (stageA);   // Bildschirmfoto: Vorhören von Slot A
}

//==============================================================================
// Eigene LFO-Formen

void MixerProcessor::storeLfoCurve (int n, LfoCurve c)
{
    const auto l = (size_t) jlimit (0, 2, n - 1);
    lfoCurves[l] = LfoShapes::sanitize (std::move (c));
    // in den gerade nicht gelesenen Puffer schreiben, dann umschalten (der Audio-Thread liest nur über den Index)
    const int next = 1 - lfoTableIndex[l].load();
    lfoTables[l][(size_t) next] = LfoShapes::table (lfoCurves[l]);
    lfoTableIndex[l].store (next);
}

void MixerProcessor::setLfoCurve (int n, LfoCurve c)
{
    storeLfoCurve (n, std::move (c));
    if (auto* param = params.getParameter (id::lfo (jlimit (1, 3, n), "Shape")))   // gezeichnet = eigene Form
        param->setValueNotifyingHost (param->convertTo0to1 ((float) (int) LfoShape::custom));
    paramVersion.fetch_add (1);
}

LfoCurve MixerProcessor::lfoCurve (int n) const
{
    const int l = jlimit (1, 3, n);
    const auto shape = (LfoShape) jlimit (0, 3, roundToInt (params.getRawParameterValue (id::lfo (l, "Shape"))->load()));
    return shape == LfoShape::custom ? lfoCurves[(size_t) l - 1] : LfoShapes::fromShape (shape);
}
