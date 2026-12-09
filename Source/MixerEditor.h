#pragma once

#include "MixerProcessor.h"
#include "AluLookAndFeel.h"

/** Editor von FH Mixer nach dem Handoff "Faderhaus Themes" (FH Mixer, mockups/quelle/Mixer.dc.html):
    1360 x 880 Design-Pixel, frei skalierbar mit festem Seitenverhältnis, Hell/Dunkel nach Windows.

      Kopf        FH-Marke + MIXER, Reiter Main/Effects/Matrix/Global, Preset-Display, Listen A/B/Result,
                  MIDI-Lampe, A/B, Undo/Redo, LED-Pegel, Power (Bypass)
      Main        Slot A · Slot B · Link · Result (oben), Filter/Channel/Voices (rechts), Modulation (unten)
      Effects     Effektketten je Stufe, Backen
      Matrix      alle Modulationen (Quelle x Ziel)
      Global      Qualität, Export, Mitschnitt, Ordner
      Fuß         Status, Ergebnis als WAV ziehen, Note als WAV, MIDI -> WAV, Mitschnitt, Pegel

    Modulation per Drag & Drop: Quellen-Reiter am Griff auf einen Regler mit Ring ziehen.
    Menüs, Dialoge und der Plugin-Browser nutzen weiter den Alu-Look des Designsystems. */
class MixerEditor : public juce::AudioProcessorEditor,
                    public juce::DragAndDropContainer,
                    private juce::Timer,
                    private juce::ChangeListener
{
public:
    static constexpr int logicalW = 1360, logicalH = 880;
    static constexpr float minFactor = 0.6f, maxFactor = 2.0f;

    /** Startfaktor beim ersten Öffnen: höchstens 72 % der nutzbaren Höhe bzw. 78 % der Breite des Bildschirms,
        nie über 1,0 (1080p mit Taskleiste: ca. 0,85). */
    static float startFactor (juce::Rectangle<int> userArea);

    explicit MixerEditor (MixerProcessor&);
    ~MixerEditor() override;

    void paint (juce::Graphics&) override {}
    void resized() override;

    class Content;

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void dragOperationStarted (const juce::DragAndDropTarget::SourceDetails&) override;
    void dragOperationEnded (const juce::DragAndDropTarget::SourceDetails&) override;

    MixerProcessor& processor;
    bool sizeRestored = false;   // erst danach merkt sich resized() die Größe als Wahl des Nutzers
    std::unique_ptr<ds::AluLookAndFeel> lookAndFeel;
    std::unique_ptr<Content> content;
    juce::TooltipWindow tooltips { this, 500 };
};
