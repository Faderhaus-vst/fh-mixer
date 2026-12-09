#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "Sampler.h"
#include "SoundSource.h"
#include "FxChains.h"
#include "Linker.h"
#include "PluginCatalog.h"
#include "PbI18n.h"

/** Fenster eines gehosteten Plugins (im Editor-Teil umgesetzt, damit der Test ohne Oberfläche auskommt). */
std::unique_ptr<juce::DocumentWindow> createPluginWindow (juce::AudioPluginInstance&, const juce::String& title, std::function<void()> onClose);

namespace mixer
{
    enum StageId { stageA = 0, stageB = 1, stageR = 2, numStages = 3 };

    /** Parameter-IDs. Je Stufe mit Vorsilbe a, b, r (z.B. "aStart", "rMode"). */
    namespace id
    {
        inline juce::String stage (int s, const char* name) { return juce::String (s == stageA ? "a" : s == stageB ? "b" : "r") + name; }
        inline const char* start = "Start";
        inline const char* end = "End";
        inline const char* loopStart = "LoopStart";
        inline const char* loopEnd = "LoopEnd";
        inline const char* octave = "Oct";
        inline const char* cents = "Cent";
        inline const char* mode = "Mode";
        inline const char* level = "Level";
        inline const char* invert = "Invert";
        inline const char* fadeIn = "FadeIn";
        inline const char* fadeOut = "FadeOut";
        inline const char* crossfade = "Xfade";

        inline const char* bOn = "bOn";            // Slot B aktiv
        inline const char* rRoot = "rRoot";        // Grundton des Ergebnisses
        inline const char* rFine = "rFine";
        inline const char* rLength = "rLength";    // Länge des Ergebnisses in s, 0 = automatisch

        inline const char* linkMode = "linkMode";     // Verknüpfen
        inline const char* linkAmount = "linkAmount";
        inline const char* linkWet = "linkWet";
        inline const char* linkOffset = "linkOffset"; // ms, Versatz von B
        inline const char* linkP1 = "linkP1";         // Zusatzregler je Art (0..1)
        inline const char* linkP2 = "linkP2";

        inline const char* volume = "volume";      // automatisierbar
        inline const char* pan = "pan";
        inline const char* pitch = "pitch";
        inline const char* bend = "bend";
        inline const char* velSens = "velSens";
        inline const char* keyTrack = "keyTrack";
        inline const char* polyphony = "polyphony";
        inline const char* quality = "quality";
        inline const char* envDelay = "envDelay";
        inline const char* envAttack = "envAttack";
        inline const char* envHold = "envHold";
        inline const char* envDecay = "envDecay";
        inline const char* envSustain = "envSustain";
        inline const char* envRelease = "envRelease";
        inline const char* envTensA = "envTensA";
        inline const char* envTensD = "envTensD";
        inline const char* envTensR = "envTensR";

        /** Hüllkurve n (1..3): Hüllkurve 1 behält die alten IDs ("envAttack"), 2 und 3 heißen "env2Attack". */
        inline juce::String env (int n, const char* name) { return (n <= 1 ? juce::String ("env") : "env" + juce::String (n)) + name; }
        inline juce::String lfo (int n, const char* name) { return "lfo" + juce::String (n) + name; }
        inline const char* filterType = "filterType";
        inline const char* cutoff = "cutoff";
        inline const char* resonance = "resonance";
        inline const char* filterKey = "filterKey";
        inline const char* drive = "drive";
        inline const char* glide = "glide";      // Portamento
        inline const char* mono = "mono";        // eine Stimme
        inline const char* legato = "legato";    // mono: Hüllkurve nicht neu starten
        inline const char* declick = "declick";  // ms, kurze Blenden gegen Klicks (0 = aus)
        inline const char* bypass = "bypass";    // Power-Taster: Ausgang stumm (Host-Bypass)
        inline const char* gate = "gate";        // klingt nur, solange die Taste gehalten wird
    }

    /** Auswahl-Einträge als Wörterbuch-Schlüssel (Reihenfolge = gespeicherter Index, nie ändern). */
    inline juce::StringArray lfoShapeNames()   { return { "choice.lfoShape.sine", "choice.lfoShape.triangle", "choice.lfoShape.square",
                                                          "choice.lfoShape.custom" }; }
    inline juce::StringArray filterTypeNames() { return { "choice.filter.off", "choice.filter.lp12", "choice.filter.lp24", "choice.filter.hp12",
                                                          "choice.filter.hp24", "choice.filter.bandpass", "choice.filter.notch" }; }
}

/** PB Mixer 2: Sound-Dateien in Slot A und B, Bearbeiten je Stufe, Ergebnis mit Grundton, Sampler-Kanal.
    Etappe 1: Quellen, Bearbeiten, Wiedergabe, Speichern/Laden. Verknüpfen und Effektketten folgen. */
class MixerProcessor : public juce::AudioProcessor,
                       public juce::ChangeBroadcaster,
                       private juce::Timer,
                       private juce::AudioProcessorValueTreeState::Listener,
                       private juce::ChangeListener,
                       private juce::AudioProcessorListener,
                       private pb::i18n::Listener
{
public:
    MixerProcessor();
    ~MixerProcessor() override;

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    //--- AudioProcessor ------------------------------------------------------------------
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                     { return true; }
    const juce::String getName() const override;
    bool acceptsMidi() const override                   { return true; }
    bool producesMidi() const override                  { return false; }
    bool isMidiEffect() const override                  { return false; }
    double getTailLengthSeconds() const override        { return 2.0; }
    int getNumPrograms() override                       { return 1; }
    int getCurrentProgram() override                    { return 0; }
    void setCurrentProgram (int) override               {}
    const juce::String getProgramName (int) override    { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //--- Quellen (Message-Thread) ------------------------------------------------------------
    /** Sound-Datei in Slot A oder B laden (wird in den Sounds-Ordner kopiert). */
    bool loadSource (int stage, const juce::File&, juce::String& error);
    void clearSource (int stage);
    mixer::SoundPtr source (int stage) const            { return stage == mixer::stageB ? sourceB : sourceA; }
    juce::String sourceName (int stage) const           { return stage == mixer::stageB ? nameB : nameA; }
    bool hasSource (int stage) const                    { return source (stage) != nullptr; }
    bool isBActive() const;

    /** Werkzeug einmalig auf eine Quelle anwenden (mit einem Schritt Rückgängig). */
    void applyTool (int stage, mixer::SoundTools::Tool);
    bool canUndo (int stage) const;
    void undo (int stage);

    /** Grundton des Ergebnisses erkennen und setzen. -1 wenn nicht tonal. */
    int detectRoot();

    /** Bearbeitete Stufen (für die Anzeige): A, B und Ergebnis, nach dem letzten Rechnen. */
    std::shared_ptr<const mixer::EditedSound> edited (int stage) const;
    /** Das Ergebnis als spielbares Sample (Export, Grundton). Was gerade klingt, kann beim Vorhören A oder B sein. */
    mixer::PlaySamplePtr playSample() const             { return plays[mixer::stageR]; }
    /** Ergebnis der Verknüpfung vor dem Bearbeiten der Ergebnis-Stufe (für die Griffe in der Anzeige). */
    std::shared_ptr<const mixer::Sound> resultRaw() const { return rawResult; }
    bool isRendering() const                            { return rendering.load() || renderWanted; }

    /** Vorhören: welche Stufe die Tastatur spielt (A, B oder Ergebnis = normal). Wird nicht gespeichert. */
    void setListenStage (int stage);
    int listenStage() const                             { return listen.load(); }
    bool canListen (int stage) const;
    /** Liegt für die gehörte Stufe ein spielbares Sample bereit? */
    bool isPlayable() const                             { return sampler.sample() != nullptr; }

    /** Fortschritt des Rechnens für die Anzeige. */
    enum class RenderPhase { idle, waiting, editing, bakeA, bakeB, linking, bakeR, preparing };
    RenderPhase renderPhase() const                     { return isRendering() && ! rendering.load() ? RenderPhase::waiting : (RenderPhase) phase.load(); }
    float renderProgress() const                        { return rendering.load() ? juce::jlimit (0.0f, 1.0f, phaseBase.load() + phaseSpan.load() * stepProgress.load()) : 0.0f; }
    /** Zählt eingehende Noten (MIDI und Bildschirm-Tastatur), für die MIDI-Anzeige. */
    juce::uint32 noteCount() const                      { return notesIn.load(); }
    /** Zählt jede Parameteränderung (Regler, Host, Laden); die Oberfläche zeichnet ihre Anzeigen neu, wenn er sich ändert. */
    juce::uint32 parameterVersion() const               { return paramVersion.load(); }

    mixer::StageSettings stageSettings (int stage) const;
    mixer::LinkSettings linkSettings() const;

    //--- Effektketten je Stufe (A = 0, B = 1, Ergebnis = 2) -------------------------------------
    bool loadEffect (int stage, const juce::File&, juce::String& error);
    void removeEffect (int slotId)                      { fx.remove (slotId); }
    void openWindow (int slotId);
    void closeWindow (int slotId)                       { windows.erase (slotId); }
    bool isWindowOpen (int slotId) const                { return windows.count (slotId) > 0; }

    /** Backen: die Kette wird offline ins Sample gerechnet (danach kostet sie keine CPU). Ist B aktiv, werden
        A und B immer gebacken. Ohne Backen hört man die Kette live hinter den Stimmen (Vorschau). */
    void setBaked (int stage, bool);
    bool isBakeRequested (int stage) const              { return bakeRequested[(size_t) juce::jlimit (0, 2, stage)].load(); }
    bool isStageBaked (int stage) const;
    bool isChainLive (int stage) const;

    /** Versatz von B so setzen, dass A und B übereinanderliegen (Kreuzkorrelation). Liefert den Versatz in ms. */
    double alignB();

    mixer::FxChains fx;
    PluginCatalog catalog;
    mixer::SamplerSettings samplerSettings() const;

    //--- Modulation (Quelle -> Ziel, für Drag & Drop in der Oberfläche) ----------------------------
    /** Zuweisung anlegen oder (gleiches Paar) ändern; liefert den Platz oder -1, wenn alle 16 belegt sind. */
    int addModulation (mixer::ModSource, mixer::ModTarget, float amount);
    void setModulationAmount (int slot, float amount);
    void removeModulation (int slot);
    std::vector<std::pair<int, mixer::ModSlot>> modulations() const;

    /** LFO-Form zum Anzeigen/Bearbeiten (n = 1..3): die eigene Form, oder die Vorlage der gewählten festen Form. */
    mixer::LfoCurve lfoCurve (int n) const;
    /** Gezeichnete Form übernehmen; schaltet den LFO auf „Eigene“ (wird im Zustand gespeichert). */
    void setLfoCurve (int n, mixer::LfoCurve);
    float modValue (mixer::ModSource s) const { return sampler.lastModValue (s); }
    /** Klingende Stimmen (Preset-Display "C5 · 3/32"). */
    int activeVoices() const                            { return sampler.activeVoices(); }

    //--- Export ---------------------------------------------------------------------------------
    juce::File exportResult (juce::String& error);
    juce::File exportNote (int note, int velocity, double holdSeconds, juce::String& error);
    juce::File renderMidiFile (const juce::File& midiFile, juce::String& error);
    void setRecording (bool);
    bool isRecording() const                            { return recording.load(); }
    double recordedSeconds() const                      { return recordFill.load() / juce::jmax (1.0, sampleRate); }
    juce::File saveRecording (juce::String& error);

    /** Bildschirm-Tastatur der Oberfläche. */
    juce::MidiKeyboardState keyboardState;
    double hostTempo() const                            { return hostBpm.load(); }

    //--- Ordner -----------------------------------------------------------------------------------
    static juce::File defaultSoundsFolder();
    static juce::File defaultExportFolder();
    void setFoldersForTest (const juce::File& sounds, const juce::File& exports) { testSounds = sounds; testExport = exports; }
    juce::File soundsFolder() const                     { return testSounds != juce::File() ? testSounds : defaultSoundsFolder(); }
    juce::File exportFolder() const                     { return testExport != juce::File() ? testExport : defaultExportFolder(); }

    /** Für Tests: auf das Ende des Rechnens warten (Message-Thread). */
    bool waitForIdle (int timeoutMs);

    juce::AudioProcessorValueTreeState params;
    std::atomic<float> outputPeak { 0.0f };

    juce::AudioProcessorParameter* getBypassParameter() const override { return params.getParameter (mixer::id::bypass); }

    /** Sitzungsdaten der Oberfläche (A/B, Undo/Redo, Presets): überleben das Schließen des Editors. */
    std::shared_ptr<void> uiSession, uiPresets;

    static juce::AudioBuffer<float> renderOffline (mixer::PlaySamplePtr, const std::vector<std::pair<int, juce::MidiMessage>>& events,
                                                   int minLength, double sampleRate, const mixer::SamplerSettings&, int& length);

private:
    class Worker;
    struct Rendered;

    void timerCallback() override;
    /** Sprache gewechselt: Parameternamen und Auswahltexte beim Host neu abholen lassen. */
    void languageChanged() override { updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withParameterInfoChanged (true)); }
    void parameterChanged (const juce::String&, float) override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override;
    void audioProcessorChanged (juce::AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails&) override;
    void updateListeners();
    unsigned liveMask() const;
    void requestRender();
    void startRender();
    void applyState (const juce::XmlElement&);
    juce::File copyIntoSounds (const juce::File&);
    void setSource (int stage, std::shared_ptr<mixer::Sound>, const juce::String& name, const juce::File& stored);

    mixer::Sampler sampler;
    mixer::SoundPtr sourceA, sourceB;
    std::shared_ptr<mixer::Sound> undoA, undoB;
    juce::String nameA, nameB;
    juce::File fileA, fileB;                          // Kopie im Sounds-Ordner

    std::array<std::shared_ptr<const mixer::EditedSound>, mixer::numStages> editedStages;
    std::array<std::atomic<bool>, mixer::numStages> bakeRequested {};
    std::vector<int> resultTools;   // Werkzeuge auf dem Ergebnis, bei jedem Rechnen der Reihe nach
    std::atomic<unsigned> currentLiveMask { 0 };
    std::shared_ptr<const mixer::Sound> rawResult;
    std::array<std::shared_ptr<juce::AudioBuffer<float>>, 2> consumedAB;   // A und B nach Kette, für Ausrichten
    std::map<int, std::unique_ptr<juce::DocumentWindow>> windows;
    std::vector<juce::AudioProcessor*> listened;
    int latency = 0;
    std::array<std::atomic<int>, mixer::maxModSlots> modSrc {}, modTgt {};
    std::array<std::atomic<float>, mixer::maxModSlots> modAmt {};
    std::atomic<double> hostBpm { 120.0 };
    std::atomic<bool> recording { false };
    juce::AudioBuffer<float> recordBuffer;
    std::atomic<int> recordPos { 0 }, recordFill { 0 };
    bool fxPreparePending = false;
    bool syncApply = false;   // nur Demo/Bildschirmfotos: Ergebnis direkt übernehmen
    void loadDemo();
    std::atomic<bool> pluginChanged { false };
    std::unique_ptr<Worker> worker;
    std::atomic<bool> rendering { false };
    std::array<mixer::PlaySamplePtr, mixer::numStages> plays;   // A, B und Ergebnis spielbar (Vorhören)
    std::atomic<int> listen { mixer::stageR };
    void applyListen();
    std::atomic<int> phase { 0 };
    std::atomic<float> phaseBase { 0.0f }, phaseSpan { 0.0f }, stepProgress { 0.0f };
    std::atomic<juce::uint32> notesIn { 0 }, paramVersion { 0 };
    void storeLfoCurve (int n, mixer::LfoCurve);
    std::array<mixer::LfoCurve, 3> lfoCurves;
    std::array<std::array<mixer::LfoTable, 2>, 3> lfoTables {};   // Doppelpuffer je LFO, der Audio-Thread liest über den Index
    std::array<std::atomic<int>, 3> lfoTableIndex {};
    bool renderWanted = false;
    juce::uint32 renderDue = 0;
    juce::uint64 renderGeneration = 0;

    juce::File testSounds, testExport;
    double sampleRate = 48000.0;
    int blockSize = 512;
    juce::SmoothedValue<float> volume { 1.0f };
    std::atomic<float>* volumeParam = nullptr;
    std::atomic<float>* bypassParam = nullptr;
    bool wasPlaying = false;   // Transport (Audio-Thread)
public:
    /** Vom Nutzer gewählte Fensterbreite (logisch, 0 = noch nie geändert); wird mit dem Projekt gespeichert. */
    std::atomic<int> editorWidth { 0 };
private:

    std::unique_ptr<juce::XmlElement> pendingState;
    juce::CriticalSection pendingLock;

    JUCE_DECLARE_WEAK_REFERENCEABLE (MixerProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerProcessor)
};
