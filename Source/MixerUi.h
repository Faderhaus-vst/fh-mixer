#pragma once

// FH Mixer: eigener Look (Handoff "2-themes", Abschnitt 3) und die analogen Bauteile, die nur der Mixer hat
// (Fader, Schiebe-, Kipp- und Drehschalter, Ziffernanzeige). Maße aus mockups/quelle/Mixer.dc.html.
// Basis sind die Bedienregeln und Drehregler der Profi-Linie (kit/FhPro.h); das Kit selbst bleibt unverändert.

#include "MixerProcessor.h"
#include "FhPro.h"

namespace mixui
{
    namespace pro = pb::pro;

    //==============================================================================
    /** Bereiche mit eigener Farbe. */
    enum class Area { slotA, slotB, result, mod, neutral };

    /** Farben des Mixers (Tabelle im Handoff) für Hell oder Dunkel. */
    struct Palette
    {
        bool dark = true;
        juce::Colour base, panel, head, screen;              // Grund, Panel, Panel-Kopf, Bildschirm (immer dunkel)
        juce::Colour slotA, slotB, result, mod;              // Bereichsfarben
        juce::Colour segBg, segOn, cap0, cap1;               // Segmentleiste, Fader-/Schalterkappe (Verlauf)
        juce::Colour rowBg;                                  // Zeilen der Ziel-Liste

        juce::Colour area (Area a) const;
        static const Palette& get (bool dark);
    };

    /** Linien auf Bildschirmen bleiben in beiden Modi hell (Bildschirm ist immer dunkel). */
    const juce::Colour screenResult (0xffff7a4d), screenMod (0xff4fe0b0), screenText (0xffe9ebee), screenMuted (0xff7d838c);

    /** Tokens der Profi-Linie mit den Abweichungen des Mixers (Text, Linien, Kapseln). */
    const pro::Tokens& tokens (bool dark);
    /** Look für einen Bereich (Akzent = Bereichsfarbe). */
    pro::Look lookFor (Area, bool dark, bool bypassed = false);

    bool isDark();

    /** Senkrechter Verlauf nach Lautstärke um die Mittellinie (Wellenformen). */
    juce::ColourGradient loudnessGradient (float top, float bottom);

    /** Bildschirm-Fläche (immer dunkel), Radius r. */
    void drawScreen (juce::Graphics&, juce::Rectangle<float>, float radius, const Palette&, const pro::Tokens&);

    /** Vertiefte Fläche (Segmentleiste, Schieber-Bahn). */
    void drawInset (juce::Graphics&, juce::Rectangle<float>, float radius, juce::Colour fill);

    /** Helle Kappe mit Schatten (Fader, Schiebeschalter). */
    void drawCap (juce::Graphics&, juce::Rectangle<float>, float radius, const Palette&, juce::Colour bottomStroke = {});

    //==============================================================================
    /** Panel mit Kopfleiste 26 (Farbquadrat = an/aus, Titel, rechts Unterzeile). Gibt seinen Look an die Kinder
        weiter (Bereichsfarbe für Regler). Kinder werden in Body-Koordinaten platziert (place). */
    class Panel : public juce::Component, public pro::LookHolder
    {
    public:
        Panel (const juce::String& titleKey, Area area, bool showSquare);

        void setSubKey (const juce::String& key)          { subKey = key; repaint(); }
        /** Zustand des Farbquadrats (an = gefüllt mit Schein). */
        std::function<bool()> isOn;
        /** Klick auf das Farbquadrat (z.B. B aktiv). */
        std::function<void()> onSquareClick;

        void updateLook (bool bypassed);
        void paint (juce::Graphics&) override;
        void mouseUp (const juce::MouseEvent&) override;

        /** Kind in Body-Koordinaten (wie im Mockup) einhängen. */
        void place (juce::Component& c, juce::Rectangle<int> bodyBounds);
        /** Body-Koordinaten wie im Mockup (Kopf 26) -> lokal; alles unter dem Kopf rückt um headExtra nach unten.
            Mit setDesignOrigin bleiben Kinder relativ zur alten Mockup-Lage platziert, auch wenn das Panel woanders liegt. */
        juce::Rectangle<int> toLocal (juce::Rectangle<int> body) const
        {
            return body.translated (-(hasDesignOrigin ? designX : getX()), -(hasDesignOrigin ? designY : getY()) + headExtra);
        }
        void setDesignOrigin (int x, int y)               { designX = x; designY = y; hasDesignOrigin = true; }
        /** place/placeAt nehmen ab jetzt panel-lokale Koordinaten (0,0 = linke obere Ecke des Panels). */
        void useLocalCoordinates()                        { setDesignOrigin (0, headExtra); }
        /** Platz für eine Taste im Kopf (lokales x), vertikal mittig mit headBtnY Luft. */
        juce::Rectangle<int> headSlot (int localX, int w) const { return { localX, headBtnY, w, headBtnH }; }

        Area getArea() const                              { return area; }
        static constexpr int headH = 34, headExtra = headH - 26;   // Mockup hatte 26, Tasten brauchen mehr Luft
        /** Tasten im Kopf: 6 px Luft oben und unten (Trennlinie liegt auf headH - 1), vertikal mittig. */
        static constexpr int headBtnY = 6, headBtnH = headH - 1 - 2 * headBtnY;

    private:
        juce::Rectangle<float> squareBounds() const       { return { 10.0f, (headH - 1) * 0.5f - 4.5f, 9.0f, 9.0f }; }
        int designX = 0, designY = 0;
        bool hasDesignOrigin = false;
        juce::String titleKey, subKey;
        Area area;
        bool square;
    };

    //==============================================================================
    /** Modulationsziel: Quelle (Drag-Beschreibung "mod:<n>") hierher ziehen = Zuweisung; Rechtsklick = Stärke/Entfernen. */
    class ModDropTarget : public juce::DragAndDropTarget
    {
    public:
        ModDropTarget (MixerProcessor& p, int target, juce::Component& owner, const int& selectedSource)
            : processor (p), modTarget (target), owner (owner), selected (selectedSource) {}

        bool isInterestedInDragSource (const SourceDetails& d) override;
        void itemDragEnter (const SourceDetails&) override   { hover = true; owner.repaint(); }
        void itemDragExit (const SourceDetails&) override    { hover = false; owner.repaint(); }
        void itemDropped (const SourceDetails&) override;

        /** Stärke der gewählten Quelle auf diesem Ziel (sonst die stärkste). */
        float ringAmount() const;
        void paintDropHint (juce::Graphics&, juce::Rectangle<float>);
        void showMenu();
        std::function<void (int source)> onAssigned;

    protected:
        MixerProcessor& processor;
        int modTarget;
        juce::Component& owner;
        const int& selected;
        bool hover = false;
    };

    /** Drehregler 22-32 (Profi-Linie) in der Bereichsfarbe; optional Modulationsziel mit Stärke-Ring in Mint. */
    class Knob : public pro::Knob, public ModDropTarget
    {
    public:
        Knob (MixerProcessor&, const juce::String& paramId, int size, int modTarget, const int& selectedSource);
        Knob (MixerProcessor& p, const juce::String& paramId, int size);

        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;

        /** Mitte und senkrechte Mitte des Reglers (Mockup kn(): left = x, top = cy - (size + 12) / 2). */
        void placeAt (Panel&, int x, int cy);
    private:
        static const int noSelection;
        bool isTarget;
    };

    /** Drehregler ohne eigenen Parameter (Länge = Ende − Start). */
    class VirtualKnob : public juce::Component
    {
    public:
        VirtualKnob (int size, const juce::String& captionKey);
        std::function<float()> get01;
        std::function<void (float)> set01;
        std::function<void()> onBegin, onEnd;
        std::function<juce::String()> text;
        float default01 = 1.0f;

        juce::String caption() const                       { return pb::tr (captionKey); }
        juce::Point<int> preferredSize() const;
        void placeAt (Panel&, int x, int cy);
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override;
        void mouseEnter (const juce::MouseEvent&) override  { hovered = true; repaint(); }
        void mouseExit (const juce::MouseEvent&) override   { hovered = false; repaint(); }
    private:
        int size;
        juce::String captionKey;
        float start = 0.0f;
        bool dragging = false, hovered = false;
    };

    //==============================================================================
    /** Fader: Schiene 4 px vertieft, Füllung in Bereichsfarbe von unten bis zur Kappe, Kappe 24 × 14, Skala 10 Striche
        links/rechts. Senkrecht ziehen, Doppelklick = Standard. Beschriftung oben, Wert unten. */
    class Fader : public pro::Control, public ModDropTarget
    {
    public:
        Fader (MixerProcessor&, const juce::String& paramId, int travel, int modTarget = -1, const int* selectedSource = nullptr);

        juce::Point<int> preferredSize() const override;
        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void setShowCaption (bool b)                       { showCaption = b; repaint(); }
        /** Mockup FD(): left = Mitte, top = Oberkante der Beschriftung. */
        void placeAt (Panel&, int x, int top);

    protected:
        bool hitsHandle (juce::Point<float>) const override;

    private:
        float boxTop() const;
        static const int noSelection;
        int travel;
        bool isTarget, showCaption = true;
    };

    /** Schiebeschalter: Bahn 16 hoch, Daumen = ein Segment, Strich unten in Bereichsfarbe. Klick springt. */
    class SlideSwitch : public pro::Control
    {
    public:
        SlideSwitch (juce::AudioProcessorValueTreeState&, const juce::String& paramId, int width, juce::StringArray labelsOverride = {});
        juce::Point<int> preferredSize() const override    { return { width, 34 }; }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override {}
    private:
        int count() const;
        int indexAt (float x) const;
        int width;
        juce::StringArray labels;
        bool down = false;
    };

    /** Kippschalter (Gehäuse 20 × 24, Hebel oben = an), Lämpchen 6 px darunter, Beschriftung. */
    class Lever : public pro::Control
    {
    public:
        Lever (juce::AudioProcessorValueTreeState&, const juce::String& paramId, const juce::String& captionKey);
        juce::Point<int> preferredSize() const override    { return { 64, 62 }; }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override  {}
        void mouseDrag (const juce::MouseEvent&) override  {}
        void mouseUp (const juce::MouseEvent&) override;
        void mouseDoubleClick (const juce::MouseEvent&) override {}
        std::function<void()> onToggled;
    };

    /** Ziffernanzeige: Bildschirm 70 × 28, Zahl 17/700 leuchtend in Bereichsfarbe, ◂ ▸ schalten, Mausrad, Ziehen. */
    class DigitDisplay : public pro::Control
    {
    public:
        DigitDisplay (juce::AudioProcessorValueTreeState&, const juce::String& paramId, int width, const juce::String& captionKey);
        juce::Point<int> preferredSize() const override    { return { juce::jmax (width, 90), 46 }; }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        void step (int delta);
    private:
        juce::Rectangle<float> box() const;
        int width;
    };

    /** Drehschalter: Regler 28 mit Raststellungen im Abstand von 45°, Beschriftungen auf r = 37, aktive in text. */
    class RotarySwitch : public pro::Control
    {
    public:
        RotarySwitch (juce::AudioProcessorValueTreeState&, const juce::String& paramId, juce::StringArray shortLabels);
        juce::Point<int> preferredSize() const override    { return { 120, 96 }; }
        void paint (juce::Graphics&) override;
        void mouseDown (const juce::MouseEvent&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override;
        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        /** Mitte des Reglers in Body-Koordinaten. */
        void placeCentre (Panel&, int cx, int cy);
    private:
        juce::Point<float> centre() const                  { return { (float) getWidth() * 0.5f, (float) getHeight() * 0.5f }; }
        juce::Point<float> labelPos (int i) const;
        void select (int i);
        juce::StringArray labels;
        float startY = 0.0f;
        int startIndex = 0;
        bool turning = false;
    };

    //==============================================================================
    /** Leucht-Schild (KEY TRACK, SYNC): Kapsel 22, Punkt 6 px, an = Result-Farbe. Bool-Parameter. */
    class Tag : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
    {
    public:
        Tag (juce::AudioProcessorValueTreeState&, const juce::String& paramId, const juce::String& textKey);
        void setParameter (const juce::String& paramId);
        int preferredWidth() const;
        void paint (juce::Graphics&) override;
        void mouseUp (const juce::MouseEvent&) override;
    private:
        void timerCallback() override                       { const bool on = ref.plain() > 0.5f; if (on != shown) { shown = on; repaint(); } }
        juce::AudioProcessorValueTreeState& state;
        pro::ParamRef ref;
        juce::String textKey;
        bool shown = false;
    };

    /** Kleine Taste im Panelkopf (TOOLS, BAKE, INVERT B, ALIGN) oder Auswahl-Taste (Verknüpfungsart): Radius 5,
        an = Rand und Füllung in Bereichsfarbe. */
    class HeadButton : public juce::Button
    {
    public:
        explicit HeadButton (const juce::String& textKey, float fontPx = 10.5f, bool caps = true);
        void setTextKey (const juce::String& key)          { textKey = key; repaint(); }
        /** Feste Hervorhebung (BAKE am Ergebnis) unabhängig vom Zustand. */
        void setAccented (bool a)                          { accented = a; repaint(); }
        void paintButton (juce::Graphics&, bool over, bool down) override;
        juce::String textKey;
    private:
        float fontPx;
        bool caps, accented = false;
    };

    /** Taste in einer vertieften Segmentleiste (Kopfzeile: Listen, A/B, Undo/Redo). */
    class SegButton : public juce::Button
    {
    public:
        explicit SegButton (const juce::String& text, juce::Colour stripe = {});
        void paintButton (juce::Graphics&, bool over, bool down) override;
        juce::Colour stripe;
        juce::String symbol;   // Undo/Redo: "undo" / "redo"
    };

    /** Zeichnet eine Segmentleiste hinter Tasten (Hintergrund, Innenschatten). */
    void drawSegmentWell (juce::Graphics&, juce::Rectangle<float>, const Palette&);

    /** Zahlen für Zeiten in Sekunden: unter 1 s als ms (0.0 ms, 300 ms), sonst s. */
    juce::String timeText (float seconds);
}
