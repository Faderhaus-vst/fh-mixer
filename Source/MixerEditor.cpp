#include "MixerEditor.h"
#include "MixerUi.h"
#include "PluginBrowser.h"
#include "PbI18n.h"
#include "PbPresets.h"
#include "DesignSystem.h"
#include <juce_audio_utils/juce_audio_utils.h>

using namespace juce;
using namespace mixer;
using namespace mixui;

namespace
{
    using pb::tr;
    constexpr int bodyY = 18;   // Mockup: Inhalt beginnt 30 px über der Kopflinie (top:-30px); Koordinaten wie dort

    /** Keine Komponente nimmt beim Klicken den Tastaturfokus: Tastendrücke gehen an den Host (FL: Tastatur als
        MIDI-Keyboard). Ausnahme: der Plugin-Dialog (Suche), solange er offen ist. */
    void noKeyboardFocus (Component& c)
    {
        if (dynamic_cast<PluginBrowser*> (&c) != nullptr)
            return;
        c.setWantsKeyboardFocus (false);
        c.setMouseClickGrabsKeyboardFocus (false);
        for (auto* child : c.getChildren())
            noKeyboardFocus (*child);
    }

    String localNumber (double v, int decimals)
    {
        const auto s = String (v, decimals);
        return pb::i18n::current() == pb::Language::german ? s.replaceCharacter ('.', ',') : s;
    }
    String secondsText (double s) { return localNumber (s, 2) + " s"; }

    void setParam (MixerProcessor& p, const String& pid, float plain)
    {
        if (auto* param = p.params.getParameter (pid))
        {
            param->beginChangeGesture();
            param->setValueNotifyingHost (param->convertTo0to1 (plain));
            param->endChangeGesture();
        }
    }
    float rawParam (const MixerProcessor& p, const String& pid) { return p.params.getRawParameterValue (pid)->load(); }

    void forEachPanel (Component& c, const std::function<void (Panel&)>& f)
    {
        if (auto* panel = dynamic_cast<Panel*> (&c)) f (*panel);
        for (auto* child : c.getChildren()) forEachPanel (*child, f);
    }

    const pro::Look& lookOf (const Component& c) { return pro::lookOf (c); }
    const Palette& palOf (const Component& c)    { return Palette::get (lookOf (c).dark); }

    void caption (Graphics& g, const String& text, Rectangle<float> r, Colour c, Justification j = Justification::centredLeft, float px = 10.0f)
    {
        g.setFont (pro::font (px, pro::Weight::bold, 0.14f));
        g.setColour (c);
        g.drawText (pro::upper (text), r, j, false);
    }

    void dashedLine (Graphics& g, float x, float y0, float y1, Colour c)
    {
        g.setColour (c);
        for (float y = y0; y < y1; y += 6.0f)
            g.drawLine (x, y, x, jmin (y1, y + 3.0f), 1.0f);
    }

    /** Kurze Namen der Quellen für die Reiter. */
    String sourceTabName (int s)
    {
        static const char* keys[] = { "modtab.env1", "modtab.env2", "modtab.env3", "modtab.lfo1", "modtab.lfo2", "modtab.lfo3", "modtab.velocity", "modtab.key" };
        return tr (keys[jlimit (0, 7, s)]);
    }
    bool isEnvSource (int s) { return s >= (int) ModSource::env1 && s <= (int) ModSource::env3; }
    bool isLfoSource (int s) { return s >= (int) ModSource::lfo1 && s <= (int) ModSource::lfo3; }

    /** Gemeinsamer Zustand der Seiten. */
    struct UiState
    {
        int selectedSource = (int) ModSource::env1;
        std::function<void (int)> selectSource;
        std::function<void (const String&)> message;
        std::function<void (int)> showBrowser, showTools;
        std::function<void()> refreshAll;
    };

    /** Beschriftung als eigene Komponente (Text über eine Funktion, damit Sprache und Zustand stimmen). */
    class CaptionLabel : public Component
    {
    public:
        CaptionLabel (std::function<String()> t, bool faintColour = false, float px = 10.0f, bool upperCase = true)
            : text (std::move (t)), faint (faintColour), size (px), caps (upperCase) { setInterceptsMouseClicks (false, false); }
        void paint (Graphics& g) override
        {
            const auto& T = lookOf (*this).tokens();
            const auto s = text();
            g.setColour (faint ? T.faint : T.muted);
            if (caps) { g.setFont (pro::font (size, pro::Weight::bold, 0.14f)); g.drawText (pro::upper (s), getLocalBounds(), just, false); }
            else      { g.setFont (pro::font (size, pro::Weight::semiBold)); g.drawFittedText (s, getLocalBounds(), just, 4); }
        }
        Justification just = Justification::centredLeft;
    private:
        std::function<String()> text;
        bool faint;
        float size;
        bool caps;
    };
}

//==============================================================================
/** Wellenform einer Stufe auf dem Bildschirm: nach Lautstärke eingefärbt, Griffe S/E (Ausschnitt), Loop-Bereich
    mit Griffen L unten. Datei per Drag & Drop oder Klick (A/B). Beim Ergebnis arbeiten die Griffe auf dem
    Ergebnis der Verknüpfung. */
class WaveView : public Component, public FileDragAndDropTarget, public SettableTooltipClient
{
public:
    WaveView (MixerProcessor& p, int stageIndex) : processor (p), stage (stageIndex)
    {
        if (stage != stageR)
            pb::setTooltipKey (*this, "tip.wave");
    }

    void paint (Graphics& g) override
    {
        const auto& L = lookOf (*this);
        const auto& T = L.tokens();
        const auto sc = L.accent.dark;   // Bildschirm ist immer dunkel: helle Bereichsfarbe
        const auto r = getLocalBounds().toFloat();
        const float w = r.getWidth(), h = r.getHeight(), mid = h * 0.5f;
        drawScreen (g, r, 6.0f, palOf (*this), T);
        Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion (getLocalBounds().reduced (1));

        const auto snd = sound();
        refreshPeaks (snd);
        if (snd == nullptr || peaks.empty())
        {
            g.setColour (screenMuted);
            g.setFont (pro::font (10.5f, pro::Weight::bold, 0.06f));
            g.drawFittedText (tr (stage == stageR ? "wave.resultEmpty" : "wave.empty"), getLocalBounds().reduced (10, 4), Justification::centred, 2);
        }
        else
        {
            g.setColour (Colours::white.withAlpha (0.08f));
            g.fillRect (0.0f, mid, w, 1.0f);
            const auto st = processor.stageSettings (stage);
            const float sx = xOf (st.start), ex = xOf (st.end);
            float l0 = 0, l1 = 0;
            if (st.mode != PlayMode::oneShot)
            {
                l0 = xOf (st.start + st.loopStart * (st.end - st.start));
                l1 = xOf (st.start + st.loopEnd * (st.end - st.start));
                g.setColour (sc.withAlpha (0.14f));
                g.fillRect (Rectangle<float> (l0, 0.0f, l1 - l0, h));
            }
            Path up, wave;
            const int n = (int) peaks.size();
            for (int x = 0; x < n; ++x)
            {
                const float a = jmin (1.0f, peaks[(size_t) x]) * (mid - 4.0f);
                if (x == 0) wave.startNewSubPath ((float) x, mid - a); else wave.lineTo ((float) x, mid - a);
            }
            for (int x = n - 1; x >= 0; --x)
                wave.lineTo ((float) x, mid + jmin (1.0f, peaks[(size_t) x]) * (mid - 4.0f));
            wave.closeSubPath();
            g.setGradientFill (loudnessGradient (0.0f, h));
            g.setOpacity (0.55f);
            g.fillPath (wave);
            g.setOpacity (1.0f);
            g.strokePath (wave, PathStrokeType (1.0f));

            g.setColour (Colours::black.withAlpha (0.55f));
            g.fillRect (Rectangle<float> (0.0f, 0.0f, sx, h));
            g.fillRect (Rectangle<float> (ex, 0.0f, w - ex, h));
            if (st.mode != PlayMode::oneShot)
                for (float lx : { l0, l1 })
                {
                    dashedLine (g, lx, 0.0f, h, sc.withAlpha (0.8f));
                    drawTab (g, lx - 7.0f, h - 14.0f, "L", sc, 4.0f);
                }
            g.setColour (sc);
            g.fillRect (sx - 0.75f, 0.0f, 1.5f, h);
            g.fillRect (ex - 0.75f, 0.0f, 1.5f, h);
            drawTab (g, jmax (0.0f, sx - 0.75f), 0.0f, "S", sc, 0.0f);
            drawTab (g, jmin (w - 14.0f, ex - 13.25f), 0.0f, "E", sc, 0.0f);

            String name = stage == stageR ? tr ("wave.made") : processor.sourceName (stage);
            if (stage != stageR && st.mode != PlayMode::oneShot) name << String::fromUTF8 (" \xc2\xb7 ") << tr ("wave.loop");
            g.setColour (screenText.withAlpha (0.85f));
            g.setFont (pro::font (10.0f, pro::Weight::bold, 0.06f));
            g.drawText (name, Rectangle<float> (20.0f, 1.0f, w - 40.0f, 14.0f), Justification::centredLeft, true);
            if (stage == stageR)
                if (auto smp = processor.playSample())
                {
                    g.setColour (screenMuted);
                    g.drawText (tr ("wave.root", noteName (smp->rootNote)), Rectangle<float> (8.0f, 1.0f, w - 30.0f, 14.0f), Justification::centredRight, false);
                }
        }
        if (processor.listenStage() == stage && stage != stageR)   // Solo: diese Stufe spielt allein auf der Tastatur
        {
            g.setColour (sc);
            g.drawRoundedRectangle (r.reduced (1.0f), 6.0f, 1.5f);
            g.setFont (pro::font (9.0f, pro::Weight::bold, 0.12f));
            g.drawText ("SOLO", Rectangle<float> (8.0f, h - 15.0f, w - 16.0f, 13.0f), Justification::centredRight, false);
        }
        if (dropHover)
        {
            g.setColour (sc);
            g.drawRoundedRectangle (r.reduced (1.0f), 6.0f, 2.0f);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        dragging = hit (e.position);
        if (dragging != Handle::none) gesture (true);
        else if (sound() == nullptr && stage != stageR) chooseFile();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (dragging == Handle::none) return;
        const auto st = processor.stageSettings (stage);
        const double v = jlimit (0.0, 1.0, (double) (e.position.x / (float) jmax (1, getWidth())));
        const auto set = [this] (const char* name, double value)
        {
            if (auto* param = processor.params.getParameter (id::stage (stage, name)))
                param->setValueNotifyingHost (param->convertTo0to1 ((float) value));
        };
        const double span = jmax (1.0e-6, st.end - st.start);
        switch (dragging)
        {
            case Handle::start:     set (id::start, jmin (v, st.end - 0.002)); break;
            case Handle::end:       set (id::end, jmax (v, st.start + 0.002)); break;
            case Handle::loopStart: set (id::loopStart, jlimit (0.0, st.loopEnd - 0.002, (v - st.start) / span)); break;
            case Handle::loopEnd:   set (id::loopEnd, jlimit (st.loopStart + 0.002, 1.0, (v - st.start) / span)); break;
            case Handle::none: break;
        }
        repaint();
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (dragging != Handle::none) gesture (false);
        else if (e.getNumberOfClicks() == 2 && stage != stageR) chooseFile();
        dragging = Handle::none;
    }

    bool isInterestedInFileDrag (const StringArray& files) override
    {
        if (stage == stageR) return false;
        for (auto& f : files) if (SoundTools::canLoad (File (f))) return true;
        return false;
    }
    void fileDragEnter (const StringArray&, int, int) override { dropHover = true; repaint(); }
    void fileDragExit (const StringArray&) override { dropHover = false; repaint(); }
    void filesDropped (const StringArray& files, int, int) override
    {
        dropHover = false;
        for (auto& f : files)
            if (SoundTools::canLoad (File (f))) { load (File (f)); return; }
    }

private:
    enum class Handle { none, start, end, loopStart, loopEnd };

    void gesture (bool begin)
    {
        const char* name = dragging == Handle::start ? id::start : dragging == Handle::end ? id::end
                         : dragging == Handle::loopStart ? id::loopStart : id::loopEnd;
        if (auto* param = processor.params.getParameter (id::stage (stage, name)))
        {
            if (begin) param->beginChangeGesture(); else param->endChangeGesture();
        }
    }

    static void drawTab (Graphics& g, float x, float y, const String& t, Colour c, float radius)
    {
        const auto b = Rectangle<float> (x, y, 14.0f, 14.0f);
        g.setColour (c);
        if (radius > 0.0f) g.fillRoundedRectangle (b, radius); else g.fillRect (b);
        g.setColour (Colour (0xff111111));
        g.setFont (pro::font (9.0f, pro::Weight::bold));
        g.drawText (t, b, Justification::centred, false);
    }

    std::shared_ptr<const Sound> sound() const { return stage == stageR ? processor.resultRaw() : processor.source (stage); }
    float xOf (double v) const { return (float) (v * getWidth()); }

    Handle hit (Point<float> p) const
    {
        if (sound() == nullptr) return Handle::none;
        const auto st = processor.stageSettings (stage);
        const auto near = [p] (float x) { return std::abs (p.x - x) < 7.0f; };
        if (st.mode != PlayMode::oneShot && p.y > (float) getHeight() - 20.0f)
        {
            const double span = st.end - st.start;
            if (near (xOf (st.start + st.loopStart * span))) return Handle::loopStart;
            if (near (xOf (st.start + st.loopEnd * span))) return Handle::loopEnd;
        }
        if (near (xOf (st.start))) return Handle::start;
        if (near (xOf (st.end))) return Handle::end;
        return Handle::none;
    }

    void refreshPeaks (const std::shared_ptr<const Sound>& snd)
    {
        if (snd.get() == cachedFor && (int) peaks.size() == getWidth()) return;
        cachedFor = snd.get();
        peaks.clear();
        if (snd == nullptr || snd->empty()) return;
        const int cols = jmax (1, getWidth()), n = snd->length();
        peaks.resize ((size_t) cols);
        float top = 1.0e-6f;
        for (int x = 0; x < cols; ++x)
        {
            const int i0 = (int) ((int64) x * n / cols), i1 = jmax (i0 + 1, (int) ((int64) (x + 1) * n / cols));
            float mx = 0.0f;
            for (int i = i0; i < jmin (n, i1); ++i)
                mx = jmax (mx, std::abs (snd->audio.getSample (0, i)), std::abs (snd->audio.getSample (1, i)));
            peaks[(size_t) x] = mx;
            top = jmax (top, mx);
        }
        // leise Dateien nicht winzig zeichnen: höchstens bis 0 dBFS anheben
        const float k = jlimit (1.0f, 4.0f, 0.95f / top);
        for (auto& v : peaks) v *= k;
    }

    void chooseFile()
    {
        chooser = std::make_unique<FileChooser> (tr (stage == stageA ? "wave.chooseA" : "wave.chooseB"), File(), SoundTools::fileFilter());
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
        {
            if (fc.getResult() != File()) load (fc.getResult());
        });
    }

    void load (const File& f)
    {
        String err;
        if (! processor.loadSource (stage, f, err))
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "FH Mixer", err, "OK", this);
    }

    MixerProcessor& processor;
    const int stage;
    Handle dragging = Handle::none;
    bool dropHover = false;
    const Sound* cachedFor = nullptr;
    std::vector<float> peaks;
    std::unique_ptr<FileChooser> chooser;
};

//==============================================================================
/** Effektkette einer Stufe: Zeilen (Bypass, Fenster, Entfernen, Ziehen = umsortieren), "+ Effekt". */
class ChainView : public Component, public SettableTooltipClient
{
public:
    ChainView (MixerProcessor& p, int stageIndex) : processor (p), stage (stageIndex) {}
    std::function<void()> onAdd;

    void refresh() { slots = processor.fx.chain (stage); repaint(); }

    void paint (Graphics& g) override
    {
        const auto& L = lookOf (*this);
        const auto& T = L.tokens();
        const auto& P = palOf (*this);
        const auto acc = L.acc();
        for (int i = 0; i <= (int) slots.size(); ++i)
        {
            const auto row = rowBounds (i).toFloat();
            if (row.getBottom() > (float) getHeight()) break;
            if (i == (int) slots.size())
            {
                const bool hv = hoverRow == i;
                Path p; p.addRoundedRectangle (row, 5.0f);
                Path dashed;
                const float dashes[] = { 4.0f, 3.0f };
                PathStrokeType (1.0f).createDashedStroke (dashed, p, dashes, 2);
                g.setColour (hv ? acc : T.line2);
                g.fillPath (dashed);
                g.setColour (hv ? T.text : T.muted);
                g.setFont (pro::font (12.0f, pro::Weight::semiBold));
                g.drawText (tr ("chain.add"), row, Justification::centred, false);
                break;
            }
            const auto& s = slots[(size_t) i];
            g.setColour (P.rowBg);
            g.fillRoundedRectangle (row, 5.0f);
            g.setColour (hoverRow == i ? T.line2 : T.line);
            g.drawRoundedRectangle (row.reduced (0.5f), 5.0f, 1.0f);
            if (i == dropIndex && dragIndex >= 0)
            {
                g.setColour (acc);
                g.fillRect (row.withHeight (2.0f).translated (0.0f, -3.0f));
            }
            auto text = row.reduced (10.0f, 0.0f);
            g.setFont (pro::font (11.0f, pro::Weight::bold, 0.0f, true));
            g.setColour (T.faint);
            g.drawText (String (i + 1), text.removeFromLeft (18.0f), Justification::centredLeft, false);
            const auto icons = text.removeFromRight (72.0f);
            const bool off = s->bypassed.load();
            for (int k = 0; k < 3; ++k)
            {
                const auto ir = icons.withWidth (24.0f).translated ((float) k * 24.0f, 0.0f).reduced (5.0f);
                Colour c = T.faint;
                if (k == 0 && ! off && ! s->isMissing()) c = acc;
                if (hoverRow == i && hoverIcon == k) c = k == 0 ? c.brighter (0.3f) : T.text;
                ds::drawIcon (g, k == 0 ? ds::Icon::power : k == 1 ? ds::Icon::window : ds::Icon::close, ir, c);
            }
            g.setFont (pro::font (12.0f, pro::Weight::bold));
            g.setColour (off ? T.faint : T.text);
            g.drawText (s->isMissing() ? tr ("chain.missing", s->getName()) : s->getName(), text, Justification::centredLeft, true);
        }
    }

    void mouseMove (const MouseEvent& e) override { updateHover (e.getPosition()); }
    void mouseExit (const MouseEvent&) override { hoverRow = -1; repaint(); }
    void mouseDown (const MouseEvent& e) override { updateHover (e.getPosition()); pressRow = hoverRow; pressIcon = hoverIcon; dragIndex = -1; }
    void mouseDrag (const MouseEvent& e) override
    {
        if (pressRow < 0 || pressRow >= (int) slots.size() || pressIcon >= 0) return;
        if (e.getDistanceFromDragStart() > 4)
        {
            dragIndex = pressRow;
            dropIndex = jlimit (0, (int) slots.size(), (e.y - 4 + rowH / 2) / rowH);
            repaint();
        }
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (dragIndex >= 0)
        {
            int target = dropIndex;
            if (target > dragIndex) --target;
            if (target != dragIndex) processor.fx.move (slots[(size_t) dragIndex]->id, stage, target);
            dragIndex = dropIndex = -1;
            refresh();
            return;
        }
        updateHover (e.getPosition());
        if (hoverRow != pressRow || hoverIcon != pressIcon || pressRow < 0) return;
        if (pressRow == (int) slots.size()) { if (onAdd) onAdd(); return; }
        const auto s = slots[(size_t) pressRow];
        if (pressIcon == 0) processor.fx.setBypassed (s->id, ! s->bypassed.load());
        else if (pressIcon == 1 || e.getNumberOfClicks() == 2) processor.openWindow (s->id);
        else if (pressIcon == 2) processor.removeEffect (s->id);
        refresh();
    }

private:
    static constexpr int rowH = 32;
    Rectangle<int> rowBounds (int i) const { return { 0, i * rowH, getWidth(), rowH - 4 }; }
    void updateHover (Point<int> p)
    {
        int row = -1, icon = -1;
        for (int i = 0; i <= (int) slots.size(); ++i)
            if (rowBounds (i).contains (p))
            {
                row = i;
                if (i < (int) slots.size())
                {
                    const int x0 = rowBounds (i).getRight() - 10 - 72;
                    if (p.x >= x0) icon = jlimit (0, 2, (p.x - x0) / 24);
                }
            }
        if (row != hoverRow || icon != hoverIcon)
        {
            hoverRow = row; hoverIcon = icon;
            static const char* tips[] = { "kit.bypass", "chain.window", "menu.remove" };
            setTooltip (icon >= 0 ? tr (tips[icon]) : row >= 0 && row < (int) slots.size() ? tr ("chain.reorder") : String());
            repaint();
        }
    }
    MixerProcessor& processor;
    const int stage;
    std::vector<std::shared_ptr<FxSlot>> slots;
    int hoverRow = -1, hoverIcon = -1, pressRow = -1, pressIcon = -1, dragIndex = -1, dropIndex = -1;
};

//==============================================================================
/** Filterkurve (Betrag) auf einem kleinen Bildschirm. */
class FilterCurve : public Component
{
public:
    explicit FilterCurve (MixerProcessor& p) : processor (p) { setInterceptsMouseClicks (false, false); }
    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        drawScreen (g, r, 6.0f, palOf (*this), lookOf (*this).tokens());
        const auto s = processor.samplerSettings().filter;
        if (s.type == FilterType::off)
        {
            g.setColour (screenMuted);
            g.setFont (pro::font (10.0f, pro::Weight::bold, 0.12f));
            g.drawText (pro::upper (tr ("choice.filter.off")), r, Justification::centred, false);
            return;
        }
        const double fc = s.cutoff, Q = 1.0 / jmax (0.02, 2.0 - 1.98 * s.resonance);
        Path p, fill;
        const auto inner = r.reduced (2.0f);
        for (int x = 0; x <= (int) inner.getWidth(); ++x)
        {
            const double f = 20.0 * std::pow (1000.0, x / inner.getWidth());
            const double w = f / fc, den = std::sqrt ((1 - w * w) * (1 - w * w) + (w / Q) * (w / Q));
            double h = 1.0;
            switch (s.type)
            {
                case FilterType::lp12: h = 1.0 / den; break;
                case FilterType::lp24: h = 1.0 / (den * den); break;
                case FilterType::hp12: h = w * w / den; break;
                case FilterType::hp24: h = (w * w / den) * (w * w / den); break;
                case FilterType::bandpass: h = (w / Q) / den; break;
                case FilterType::notch: h = std::abs (1 - w * w) / den; break;
                default: break;
            }
            const float db = (float) jlimit (-36.0, 12.0, 20.0 * std::log10 (jmax (1.0e-6, h)));
            const float y = jlimit (inner.getY(), inner.getBottom(), inner.getY() + inner.getHeight() * (0.36f - db * 0.9f / 62.0f));
            const float px = inner.getX() + (float) x;
            if (x == 0) { p.startNewSubPath (px, y); fill.startNewSubPath (px, inner.getBottom()); }
            else p.lineTo (px, y);
            fill.lineTo (px, y);
        }
        fill.lineTo (inner.getRight(), inner.getBottom());
        fill.closeSubPath();
        g.setColour (screenResult.withAlpha (0.16f));
        g.fillPath (fill);
        g.setColour (screenResult);
        g.strokePath (p, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
    }
private:
    MixerProcessor& processor;
};

//==============================================================================
/** Hüllkurven-Editor auf dem Bildschirm: Punkte für Attack, Decay/Sustain und Release ziehbar. */
class EnvelopeView : public Component, public SettableTooltipClient
{
public:
    explicit EnvelopeView (MixerProcessor& p) : processor (p) { pb::setTooltipKey (*this, "tip.envView"); }
    void setEnvelope (int n) { env = n; repaint(); }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        drawScreen (g, r, 6.0f, palOf (*this), lookOf (*this).tokens());
        g.setColour (Colours::white.withAlpha (0.05f));
        for (int i = 1; i < 8; ++i)
            g.fillRect (r.getX() + 76.0f * (float) i * r.getWidth() / 612.0f, r.getY() + 2.0f, 1.0f, r.getHeight() - 4.0f);
        caption (g, env == 1 ? tr ("env.title1") : tr ("env.titleN", env), { 8.0f, 4.0f, r.getWidth() - 16.0f, 14.0f }, Colour (0xffc9cdd3));
        if (rawParam (processor, id::env (env, "Sync")) > 0.5f)
            caption (g, tr ("env.syncBeats"), { 8.0f, 4.0f, r.getWidth() - 16.0f, 14.0f }, screenMod, Justification::centredRight);

        const auto e = params();
        computeLayout (e);
        const float top = topY(), bottom = bottomY();
        const auto yOf = [&] (float level) { return bottom - level * (bottom - top); };
        Path p;
        p.startNewSubPath (xDelay0, bottom);
        p.lineTo (xDelay1, bottom);
        const int steps = 24;
        for (int i = 1; i <= steps; ++i) { const float x = (float) i / steps; p.lineTo (xDelay1 + (xA - xDelay1) * x, yOf (Envelope::shape (x, e.tensionA))); }
        p.lineTo (xH, yOf (1.0f));
        for (int i = 1; i <= steps; ++i) { const float x = (float) i / steps; p.lineTo (xH + (xD - xH) * x, yOf (1.0f - (1.0f - e.sustain) * Envelope::shape (x, e.tensionD))); }
        p.lineTo (xS, yOf (e.sustain));
        for (int i = 1; i <= steps; ++i) { const float x = (float) i / steps; p.lineTo (xS + (xR - xS) * x, yOf (e.sustain * (1.0f - Envelope::shape (x, e.tensionR)))); }
        Path fill (p);
        fill.lineTo (xR, bottom);
        fill.closeSubPath();
        g.setColour (screenMod.withAlpha (0.14f));
        g.fillPath (fill);
        g.setColour (screenMod);
        g.strokePath (p, PathStrokeType (2.2f, PathStrokeType::curved, PathStrokeType::rounded));
        for (auto pt : { Point<float> (xA, yOf (1.0f)), Point<float> (xH, yOf (1.0f)), Point<float> (xD, yOf (e.sustain)),
                         Point<float> (xS, yOf (e.sustain)), Point<float> (xR, bottom) })
        {
            const auto c = Rectangle<float> (10.0f, 10.0f).withCentre (pt);
            g.setColour (palOf (*this).screen);
            g.fillEllipse (c);
            g.setColour (screenMod);
            g.drawEllipse (c, 2.0f);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        const auto ep = params();
        computeLayout (ep);
        frozenScale = scale;
        const float top = topY(), bottom = bottomY();
        const auto yOf = [&] (float level) { return bottom - level * (bottom - top); };
        const auto d = [&] (float x, float y) { return e.position.getDistanceFrom ({ x, y }); };
        drag = d (xA, yOf (1.0f)) < 10.0f ? 1 : d (xD, yOf (ep.sustain)) < 10.0f ? 2 : d (xR, bottom) < 10.0f ? 3 : 0;
        startEnv = ep;
        for (auto* n : names()) gesture (n, true);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (drag == 0) return;
        const float dx = (float) e.getDistanceFromDragStartX() / frozenScale;
        const float top = topY(), bottom = bottomY();
        const auto set = [this] (const char* name, float v)
        {
            if (auto* param = processor.params.getParameter (id::env (env, name)))
                param->setValueNotifyingHost (param->convertTo0to1 (v));
        };
        if (drag == 1) set ("Attack", jmax (0.0f, startEnv.attack + dx));
        if (drag == 2)
        {
            set ("Decay", jmax (0.0f, startEnv.decay + dx));
            set ("Sustain", jlimit (0.0f, 1.0f, (bottom - e.position.y) / (bottom - top)));
        }
        if (drag == 3) set ("Release", jmax (0.0f, startEnv.release + dx));
        repaint();
    }
    void mouseUp (const MouseEvent&) override
    {
        for (auto* n : names()) gesture (n, false);
        drag = 0;
    }

private:
    static std::vector<const char*> names() { return { "Attack", "Decay", "Sustain", "Release" }; }
    void gesture (const char* n, bool begin)
    {
        if (drag == 0) return;
        if (auto* param = processor.params.getParameter (id::env (env, n)))
        {
            if (begin) param->beginChangeGesture(); else param->endChangeGesture();
        }
    }
    float topY() const    { return 24.0f; }
    float bottomY() const { return (float) getHeight() - 12.0f; }
    EnvParams params() const
    {
        const auto q = [this] (const char* n) { return rawParam (processor, id::env (env, n)); };
        EnvParams e;
        e.delay = q ("Delay"); e.attack = q ("Attack"); e.hold = q ("Hold"); e.decay = q ("Decay"); e.sustain = q ("Sustain");
        e.release = q ("Release"); e.tensionA = q ("TensA"); e.tensionD = q ("TensD"); e.tensionR = q ("TensR");
        return e;
    }
    void computeLayout (const EnvParams& e)
    {
        const float w = (float) getWidth() - 22.0f;
        const float total = jmax (0.5f, e.delay + e.attack + e.hold + e.decay + e.release);
        const float sustainW = w * 0.3f;
        scale = (w - sustainW) / total;
        xDelay0 = 8.0f;
        xDelay1 = xDelay0 + e.delay * scale;
        xA = xDelay1 + e.attack * scale;
        xH = xA + e.hold * scale;
        xD = xH + e.decay * scale;
        xS = xD + sustainW;
        xR = xS + e.release * scale;
    }
    MixerProcessor& processor;
    int env = 1, drag = 0;
    float scale = 1.0f, frozenScale = 1.0f, xDelay0 = 0, xDelay1 = 0, xA = 0, xH = 0, xD = 0, xS = 0, xR = 0;
    EnvParams startEnv;
};

//==============================================================================
/** LFO-Editor auf dem Bildschirm: Punkte ziehen, Doppelklick fügt hinzu oder löscht, Rechtsklick löscht, der kleine
    Griff in der Mitte eines Abschnitts biegt ihn. Bearbeiten einer festen Form übernimmt sie als eigene Form. */
class LfoView : public Component, public SettableTooltipClient
{
public:
    explicit LfoView (MixerProcessor& p) : processor (p) { pb::setTooltipKey (*this, "tip.lfoEdit"); }
    void setLfo (int n) { lfo = n; repaint(); }

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        drawScreen (g, r, 6.0f, palOf (*this), lookOf (*this).tokens());
        const auto area = curveArea();
        g.setColour (Colours::white.withAlpha (0.09f));
        g.fillRect (r.getX() + 2.0f, area.getCentreY(), r.getWidth() - 4.0f, 1.0f);
        g.setColour (Colours::white.withAlpha (0.05f));
        for (int i = 1; i < 8; ++i)
            g.fillRect (area.getX() + area.getWidth() * (float) i / 8.0f, r.getY() + 2.0f, 1.0f, r.getHeight() - 4.0f);
        caption (g, tr ("lfo.title", lfo), { 8.0f, 4.0f, r.getWidth() - 16.0f, 14.0f }, Colour (0xffc9cdd3));

        const auto c = processor.lfoCurve (lfo);
        Path p;
        for (int x = 0; x <= (int) area.getWidth(); ++x)
        {
            const float y = yOf (LfoShapes::evaluate (c, (float) x / area.getWidth()));
            if (x == 0) p.startNewSubPath (area.getX(), y); else p.lineTo (area.getX() + (float) x, y);
        }
        Path fill (p);
        fill.lineTo (area.getRight(), area.getCentreY());
        fill.lineTo (area.getX(), area.getCentreY());
        fill.closeSubPath();
        g.setColour (screenMod.withAlpha (0.12f));
        g.fillPath (fill);
        g.setColour (screenMod);
        g.strokePath (p, PathStrokeType (2.2f, PathStrokeType::curved, PathStrokeType::rounded));
        for (size_t i = 0; i < c.size(); ++i)
        {
            const auto b = Rectangle<float> (10.0f, 10.0f).withCentre (pointPos (c[i]));
            g.setColour (palOf (*this).screen);
            g.fillEllipse (b);
            g.setColour (screenMod);
            g.drawEllipse (b, 2.0f);
            if (i + 1 < c.size() && c[i + 1].x - c[i].x > 0.03f)
            {
                g.setColour (screenText.withAlpha (hoverTension == (int) i ? 0.95f : 0.5f));
                g.drawEllipse (Rectangle<float> (7.0f, 7.0f).withCentre (tensionPos (c, i)), 1.3f);
            }
        }
    }

    void mouseMove (const MouseEvent& e) override
    {
        const auto c = processor.lfoCurve (lfo);
        const int ht = hitTension (c, e.position);
        if (ht != hoverTension) { hoverTension = ht; repaint(); }
        setMouseCursor (hitPoint (c, e.position) >= 0 || ht >= 0 ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor);
    }

    void mouseDown (const MouseEvent& e) override
    {
        curve = processor.lfoCurve (lfo);
        dragPoint = hitPoint (curve, e.position);
        dragTension = dragPoint < 0 ? hitTension (curve, e.position) : -1;
        if (e.mods.isPopupMenu() && dragPoint > 0 && dragPoint < (int) curve.size() - 1)
        {
            curve.erase (curve.begin() + dragPoint);
            processor.setLfoCurve (lfo, curve);
            dragPoint = -1;
            repaint();
            return;
        }
        if (dragTension >= 0) startTension = curve[(size_t) dragTension].tension;
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        curve = processor.lfoCurve (lfo);
        const int hit = hitPoint (curve, e.position);
        if (hit > 0 && hit < (int) curve.size() - 1)
            curve.erase (curve.begin() + hit);
        else if (hit < 0 && (int) curve.size() < LfoShapes::maxPoints)
            curve.push_back ({ xOf (e.position.x), valueOf (e.position.y), 0.0f });
        processor.setLfoCurve (lfo, curve);
        repaint();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (dragPoint >= 0)
        {
            auto& pt = curve[(size_t) dragPoint];
            const bool endPoint = dragPoint == 0 || dragPoint == (int) curve.size() - 1;
            if (! endPoint)
                pt.x = jlimit (curve[(size_t) dragPoint - 1].x, curve[(size_t) dragPoint + 1].x, xOf (e.position.x));
            pt.y = valueOf (e.position.y);
            processor.setLfoCurve (lfo, curve);
        }
        else if (dragTension >= 0)
        {
            const auto& a = curve[(size_t) dragTension];
            const auto& b = curve[(size_t) dragTension + 1];
            const float dir = b.y >= a.y ? 1.0f : -1.0f;
            curve[(size_t) dragTension].tension = jlimit (-1.0f, 1.0f, startTension - dir * (float) e.getDistanceFromDragStartY() / 60.0f);
            processor.setLfoCurve (lfo, curve);
        }
        repaint();
    }

    void mouseUp (const MouseEvent&) override { dragPoint = dragTension = -1; }

private:
    Rectangle<float> curveArea() const { return getLocalBounds().toFloat().reduced (14.0f, 12.0f).withTrimmedTop (12.0f); }
    float yOf (float v) const   { const auto a = curveArea(); return a.getCentreY() - v * a.getHeight() * 0.5f; }
    float valueOf (float y) const { const auto a = curveArea(); return jlimit (-1.0f, 1.0f, (a.getCentreY() - y) / (a.getHeight() * 0.5f)); }
    float xOf (float px) const  { const auto a = curveArea(); return jlimit (0.0f, 1.0f, (px - a.getX()) / a.getWidth()); }
    Point<float> pointPos (const LfoPoint& p) const { const auto a = curveArea(); return { a.getX() + p.x * a.getWidth(), yOf (p.y) }; }
    Point<float> tensionPos (const LfoCurve& c, size_t i) const
    {
        const float x = (c[i].x + c[i + 1].x) * 0.5f;
        return { curveArea().getX() + x * curveArea().getWidth(), yOf (LfoShapes::evaluate (c, x)) };
    }
    int hitPoint (const LfoCurve& c, Point<float> pos) const
    {
        int best = -1;
        float bestD = 8.0f;
        for (size_t i = 0; i < c.size(); ++i)
            if (const float d = pos.getDistanceFrom (pointPos (c[i])); d < bestD) { bestD = d; best = (int) i; }
        return best;
    }
    int hitTension (const LfoCurve& c, Point<float> pos) const
    {
        for (size_t i = 0; i + 1 < c.size(); ++i)
            if (c[i + 1].x - c[i].x > 0.03f && pos.getDistanceFrom (tensionPos (c, i)) < 7.0f)
                return (int) i;
        return -1;
    }

    MixerProcessor& processor;
    int lfo = 1, dragPoint = -1, dragTension = -1, hoverTension = -1;
    float startTension = 0.0f;
    LfoCurve curve;
};

//==============================================================================
/** Velocity und Taste haben keine Form: Bildschirm mit der Zuordnung und einem kurzen Text. */
class SourceInfoView : public Component
{
public:
    void setSource (int s) { source = s; repaint(); }
    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        drawScreen (g, r, 6.0f, palOf (*this), lookOf (*this).tokens());
        caption (g, tr (source == (int) ModSource::velocity ? "mod.velocity" : "mod.key"), { 8.0f, 4.0f, r.getWidth() - 16.0f, 14.0f }, Colour (0xffc9cdd3));
        const auto a = r.reduced (40.0f, 40.0f).withTrimmedBottom (20.0f);
        Path p;
        if (source == (int) ModSource::velocity)
        {
            p.startNewSubPath (a.getX(), a.getBottom());
            p.lineTo (a.getRight(), a.getY());
        }
        else
        {
            p.startNewSubPath (a.getX(), a.getBottom());
            p.lineTo (a.getRight(), a.getY());
            g.setColour (Colours::white.withAlpha (0.09f));
            g.fillRect (a.getX(), a.getCentreY(), a.getWidth(), 1.0f);
            g.fillRect (a.getCentreX(), a.getY(), 1.0f, a.getHeight());
        }
        g.setColour (screenMod);
        g.strokePath (p, PathStrokeType (2.2f, PathStrokeType::curved, PathStrokeType::rounded));
        g.setColour (screenMuted);
        g.setFont (pro::font (12.0f, pro::Weight::semiBold));
        g.drawFittedText (tr (source == (int) ModSource::velocity ? "info.velocity" : "info.key"),
                          r.reduced (16.0f, 8.0f).removeFromBottom (24.0f).toNearestInt(), Justification::centred, 2);
    }
private:
    int source = (int) ModSource::velocity;
};

//==============================================================================
/** Quellen-Reiter mit Zieh-Griff: Klick wählt, Ziehen startet Drag & Drop auf einen Regler. */
class SourceTab : public Component, public SettableTooltipClient
{
public:
    explicit SourceTab (int s) : source (s)
    {
        pb::setTooltipKey (*this, "tip.lfoDrag");
        setMouseCursor (MouseCursor::DraggingHandCursor);
    }
    std::function<void (int)> onSelect;
    bool selected = false;

    void paint (Graphics& g) override
    {
        const auto& L = lookOf (*this);
        const auto& T = L.tokens();
        const auto r = getLocalBounds().toFloat();
        if (selected)
        {
            Path p;
            p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight() + 4.0f, 5.0f, 5.0f, true, true, false, false);
            g.setColour (palOf (*this).screen);
            g.fillPath (p);
            g.setColour (L.acc());
            g.fillRect (r.withHeight (2.0f).reduced (2.0f, 0.0f));
        }
        else if (isMouseOver())
        {
            g.setColour (T.ctrl);
            g.fillRoundedRectangle (r, 5.0f);
        }
        const auto f = pro::font (11.0f, pro::Weight::bold);
        const auto name = sourceTabName (source);
        const float tw = pro::textWidth (f, name), gw = 8.0f, total = tw + gw + 5.0f;
        const float x0 = r.getCentreX() - total * 0.5f;
        g.setFont (pro::font (10.0f, pro::Weight::bold));
        g.setColour (selected ? L.acc() : T.faint);
        g.drawText (String::fromUTF8 ("\xe2\xa0\xbf"), Rectangle<float> (x0, 0.0f, gw + 2.0f, r.getHeight()), Justification::centred, false);
        g.setFont (f);
        g.setColour (selected ? screenText : T.muted);
        g.drawText (name, Rectangle<float> (x0 + gw + 5.0f, 0.0f, tw + 2.0f, r.getHeight()), Justification::centredLeft, false);
    }
    void mouseEnter (const MouseEvent&) override { repaint(); }
    void mouseExit (const MouseEvent&) override { repaint(); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() > 5)
            if (auto* c = DragAndDropContainer::findParentDragContainerFor (this))
                if (! c->isDragAndDropActive())
                    c->startDragging ("mod:" + String (source), this);
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (e.getDistanceFromDragStart() <= 5 && onSelect) onSelect (source);
    }
    const int source;
};

//==============================================================================
/** Ziele der gewählten Quelle: Zeilen 374 x 26 mit bipolarem Stärke-Balken (waagerecht ziehen) und Wert;
    Rechtsklick oder x entfernt. Hüllkurve 1 steuert immer die Lautstärke (feste erste Zeile). */
class TargetsView : public Component, public SettableTooltipClient
{
public:
    explicit TargetsView (MixerProcessor& p) : processor (p) { pb::setTooltipKey (*this, "hint.lfoTargets"); }
    void setSource (int s) { source = s; repaint(); }
    void paint (Graphics& g) override
    {
        const auto& L = lookOf (*this);
        const auto& T = L.tokens();
        const auto& P = palOf (*this);
        rows.clear();
        const auto names = modTargetNames();
        int i = 0;
        const auto drawRow = [&] (const String& name, float amount, bool fixed, int slot)
        {
            const auto row = Rectangle<int> (0, i * 30, getWidth(), 26);
            if (row.getBottom() > getHeight()) return;
            if (! fixed) rows.push_back ({ slot, row });
            const auto rf = row.toFloat();
            g.setColour (P.rowBg);
            g.fillRoundedRectangle (rf, 5.0f);
            g.setColour (T.line);
            g.drawRoundedRectangle (rf.reduced (0.5f), 5.0f, 1.0f);
            g.setColour (L.acc());
            g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre ({ 13.5f, rf.getCentreY() }));
            g.setColour (T.text);
            g.setFont (pro::font (12.0f, pro::Weight::bold));
            g.drawText (name, rf.withTrimmedLeft (26.0f).withWidth (180.0f), Justification::centredLeft, true);
            const auto bar = Rectangle<float> (rf.getRight() - 70.0f - 110.0f, rf.getCentreY() - 2.0f, 110.0f, 4.0f);
            g.setColour (T.track);
            g.fillRoundedRectangle (bar, 2.0f);
            const float c = bar.getCentreX(), x = c + jlimit (-1.0f, 1.0f, amount) * bar.getWidth() * 0.5f;
            g.setColour (L.acc());
            g.fillRoundedRectangle (Rectangle<float> (jmin (c, x), bar.getY(), std::abs (x - c), bar.getHeight()), 2.0f);
            g.setColour (T.muted);
            g.setFont (pro::font (11.5f, pro::Weight::bold, 0.0f, true));
            const int pct = roundToInt (amount * 100.0f);
            g.drawText (pro::fmt::realMinus ((pct > 0 ? "+" : "") + String (pct) + " %"), rf.withTrimmedRight (24.0f).withTrimmedLeft (rf.getWidth() - 80.0f),
                        Justification::centredRight, false);
            if (! fixed)
                ds::drawIcon (g, ds::Icon::close, Rectangle<float> (rf.getRight() - 20.0f, rf.getCentreY() - 6.0f, 12.0f, 12.0f), T.faint);
            ++i;
        };
        if (source == (int) ModSource::env1)
            drawRow (tr ("mod.volume") + String::fromUTF8 (" \xc2\xb7 ") + tr ("mod.ampFixed"), 1.0f, true, -1);
        for (auto& [slot, mod] : processor.modulations())
            if (mod.source == source)
                drawRow (tr (names[mod.target]), mod.amount, false, slot);
        if (i == 0)
        {
            g.setColour (T.faint);
            g.setFont (pro::font (12.0f, pro::Weight::semiBold));
            g.drawFittedText (tr ("mod.noTargets"), getLocalBounds().reduced (10, 6).withHeight (60), Justification::centredLeft, 3);
        }
    }
    void mouseDown (const MouseEvent& e) override
    {
        dragSlot = -1;
        for (auto& [slot, row] : rows)
            if (row.contains (e.getPosition()))
            {
                if (e.mods.isPopupMenu() || e.x > row.getRight() - 24) { processor.removeModulation (slot); repaint(); return; }
                dragSlot = slot;
                for (auto& [s2, mod] : processor.modulations()) if (s2 == slot) startAmount = mod.amount;
            }
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (dragSlot < 0) return;
        processor.setModulationAmount (dragSlot, jlimit (-1.0f, 1.0f, startAmount + (float) e.getDistanceFromDragStartX() / 110.0f));
        repaint();
    }
private:
    MixerProcessor& processor;
    int source = 1, dragSlot = -1;
    float startAmount = 0.0f;
    std::vector<std::pair<int, Rectangle<int>>> rows;
};

//==============================================================================
/** Tastatur, 3 Oktaven: Grundton in Result-Farbe (mit Namen), gespielte Noten in Mint. */
class MixerKeyboard : public MidiKeyboardComponent
{
public:
    explicit MixerKeyboard (MixerProcessor& p) : MidiKeyboardComponent (p.keyboardState, horizontalKeyboard), processor (p)
    {
        setScrollButtonsVisible (false);
        setAvailableRange (48, 83);
        setOctaveForMiddleC (5);   // wie FL Studio: C5 = 60
        setColour (whiteNoteColourId, Colours::transparentBlack);
        setColour (shadowColourId, Colours::transparentBlack);
        setColour (keySeparatorLineColourId, Colours::transparentBlack);
    }
    int rootNote() const
    {
        if (auto smp = processor.playSample()) return smp->rootNote;
        return roundToInt (rawParam (processor, id::rRoot));
    }
    void drawWhiteNote (int note, Graphics& g, Rectangle<float> area, bool isDown, bool isOver, Colour, Colour) override
    {
        const bool root = rootNote() == note;
        const auto r = area.withTrimmedRight (1.0f);
        const auto mint = lookFor (Area::mod, isDark()).acc();
        const auto res = lookFor (Area::result, isDark()).acc();
        Path p;
        p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), 3.0f, 3.0f, false, false, true, true);
        g.setColour (isDown ? mint : root ? res.withAlpha (0.85f) : Colour (0xfff2f3f5).darker (isOver ? 0.06f : 0.0f));
        g.fillPath (p);
        g.setColour (Colours::black.withAlpha (0.3f));
        g.strokePath (p, PathStrokeType (1.0f));
        if (root)
        {
            g.setColour (Colour (0xff111111));
            g.setFont (pro::font (9.0f, pro::Weight::bold));
            g.drawText (noteName (note), r.withTrimmedTop (r.getHeight() - 16.0f), Justification::centred, false);
        }
    }
    void drawBlackNote (int note, Graphics& g, Rectangle<float> area, bool isDown, bool isOver, Colour) override
    {
        const bool root = rootNote() == note;
        g.setColour (isDown ? lookFor (Area::mod, isDark()).acc() : root ? lookFor (Area::result, isDark()).acc()
                                                                  : Colour (0xff1a1c20).brighter (isOver ? 0.2f : 0.0f));
        g.fillRoundedRectangle (area, 2.0f);
    }
private:
    MixerProcessor& processor;
};

/** Liegt über der Tastatur, solange nichts Spielbares bereitliegt: sagt, warum die Tasten stumm sind. */
class KeyboardNotice : public Component
{
public:
    explicit KeyboardNotice (MixerProcessor& p) : processor (p) { setInterceptsMouseClicks (false, false); }
    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        drawScreen (g, r, 6.0f, palOf (*this), lookOf (*this).tokens());
        g.setColour (screenText);
        g.setFont (pro::font (10.5f, pro::Weight::bold, 0.04f));
        g.drawFittedText (text(), getLocalBounds().reduced (12, 4), Justification::centred, 3);
    }
    String text() const
    {
        if (processor.isRendering()) return tr ("kb.rendering");
        if (! processor.hasSource (stageA) && ! processor.hasSource (stageB)) return tr ("kb.empty");
        if (processor.listenStage() == stageR && ! processor.hasSource (stageA)) return tr ("kb.noA");
        return tr ("kb.notPlayable");
    }
private:
    MixerProcessor& processor;
};

//==============================================================================
/** Modulationsmatrix: Zeilen = Quellen, Spalten = Ziele. Zelle waagerecht ziehen = Stärke (legt die Zuweisung an),
    Doppelklick oder Rechtsklick entfernt. */
class MatrixView : public Component
{
public:
    explicit MatrixView (MixerProcessor& p) : processor (p) {}

    void paint (Graphics& g) override
    {
        const auto& L = lookOf (*this);
        const auto& T = L.tokens();
        const auto& P = palOf (*this);
        const auto sources = modSourceNames();
        const auto targets = modTargetNames();
        for (int t = 0; t < (int) ModTarget::count; ++t)
            caption (g, tr (targets[t]), cell (0, t).toFloat().withY (0.0f).withHeight ((float) headH), T.muted, Justification::centred);
        for (int s = 0; s < (int) ModSource::count; ++s)
        {
            const auto rowR = Rectangle<float> (0.0f, (float) (headH + s * rowH), (float) getWidth(), (float) rowH - 6.0f);
            g.setColour (P.rowBg);
            g.fillRoundedRectangle (rowR.withWidth ((float) nameW - 8.0f), 5.0f);
            g.setColour (T.line);
            g.drawRoundedRectangle (rowR.withWidth ((float) nameW - 8.0f).reduced (0.5f), 5.0f, 1.0f);
            g.setColour (L.acc());
            g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre ({ 14.0f, rowR.getCentreY() }));
            g.setColour (T.text);
            g.setFont (pro::font (12.5f, pro::Weight::bold));
            g.drawText (tr (sources[s]), rowR.withX (28.0f).withWidth ((float) nameW - 40.0f), Justification::centredLeft, true);
            for (int t = 0; t < (int) ModTarget::count; ++t)
            {
                const auto c = cell (s, t).toFloat();
                const bool fixed = s == (int) ModSource::env1 && t == (int) ModTarget::volume;
                const int slot = slotOf (s, t);
                float amount = 0.0f;
                for (auto& [sl, mod] : processor.modulations()) if (sl == slot) amount = mod.amount;
                g.setColour (slot >= 0 || fixed ? L.acc().withAlpha (L.dark ? 0.10f : 0.08f) : T.ctrl.withMultipliedAlpha (0.6f));
                g.fillRoundedRectangle (c, 5.0f);
                g.setColour (slot >= 0 || fixed ? L.acc().withAlpha (0.6f) : T.line);
                g.drawRoundedRectangle (c.reduced (0.5f), 5.0f, 1.0f);
                if (fixed)
                {
                    caption (g, tr ("mod.ampFixed"), c, T.muted, Justification::centred);
                    continue;
                }
                const auto bar = c.reduced (14.0f, 0.0f).withSizeKeepingCentre (c.getWidth() - 28.0f, 4.0f).translated (0.0f, 6.0f);
                g.setColour (T.track);
                g.fillRoundedRectangle (bar, 2.0f);
                if (slot >= 0)
                {
                    const float cx = bar.getCentreX(), x = cx + amount * bar.getWidth() * 0.5f;
                    g.setColour (L.acc());
                    g.fillRoundedRectangle (Rectangle<float> (jmin (cx, x), bar.getY(), std::abs (x - cx), 4.0f), 2.0f);
                    const int pct = roundToInt (amount * 100.0f);
                    g.setColour (T.text);
                    g.setFont (pro::font (12.0f, pro::Weight::bold, 0.0f, true));
                    g.drawText (pro::fmt::realMinus ((pct > 0 ? "+" : "") + String (pct) + " %"), c.withTrimmedBottom (14.0f), Justification::centred, false);
                }
                else
                {
                    g.setColour (T.faint);
                    g.setFont (pro::font (16.0f, pro::Weight::semiBold));
                    g.drawText ("+", c.withTrimmedBottom (14.0f), Justification::centred, false);
                }
            }
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        drag = hitCell (e.getPosition());
        if (drag.x < 0) return;
        if (e.mods.isPopupMenu()) { remove (drag); drag = { -1, -1 }; return; }
        int slot = slotOf (drag.x, drag.y);
        if (slot < 0) slot = processor.addModulation ((ModSource) drag.x, (ModTarget) drag.y, 0.5f);
        start = 0.5f;
        for (auto& [sl, mod] : processor.modulations()) if (sl == slot) start = mod.amount;
        dragSlot = slot;
        repaint();
    }
    void mouseDrag (const MouseEvent& e) override
    {
        if (dragSlot < 0) return;
        processor.setModulationAmount (dragSlot, jlimit (-1.0f, 1.0f, start + (float) e.getDistanceFromDragStartX() / 120.0f));
        repaint();
    }
    void mouseUp (const MouseEvent&) override { dragSlot = -1; }
    void mouseDoubleClick (const MouseEvent& e) override { remove (hitCell (e.getPosition())); }

private:
    static constexpr int headH = 26, rowH = 52, nameW = 200;
    Rectangle<int> cell (int s, int t) const
    {
        const float cw = (float) (getWidth() - nameW) / (float) ModTarget::count;
        return Rectangle<float> ((float) nameW + cw * (float) t, (float) (headH + s * rowH), cw - 8.0f, (float) rowH - 6.0f).toNearestInt();
    }
    Point<int> hitCell (Point<int> p) const
    {
        for (int s = 0; s < (int) ModSource::count; ++s)
            for (int t = 0; t < (int) ModTarget::count; ++t)
                if (cell (s, t).contains (p) && ! (s == (int) ModSource::env1 && t == (int) ModTarget::volume))
                    return { s, t };
        return { -1, -1 };
    }
    int slotOf (int s, int t) const
    {
        for (auto& [slot, mod] : processor.modulations())
            if (mod.source == s && mod.target == t) return slot;
        return -1;
    }
    void remove (Point<int> c)
    {
        if (c.x < 0) return;
        if (const int slot = slotOf (c.x, c.y); slot >= 0) processor.removeModulation (slot);
        repaint();
    }
    MixerProcessor& processor;
    Point<int> drag { -1, -1 };
    int dragSlot = -1;
    float start = 0.0f;
};

//==============================================================================
/** Ergebnis als WAV zum Ziehen in die DAW (wird beim Ziehen frisch geschrieben); Klick zeigt die Datei. */
class DragPill : public Component, public SettableTooltipClient
{
public:
    explicit DragPill (MixerProcessor& p) : processor (p) { pb::setTooltipKey (*this, "tip.chip"); }
    std::function<void (const File&)> onFile;
    int preferredWidth() const { return roundToInt (pro::textWidth (pro::font (12.0f, pro::Weight::bold), text())) + 24; }
    String text() const { return String::fromUTF8 ("\xe2\xa4\x93 ") + tr ("foot.drag"); }
    void paint (Graphics& g) override
    {
        const auto L = lookFor (Area::result, isDark());
        const auto r = getLocalBounds().toFloat().reduced (0.5f);
        g.setColour (L.acc().withAlpha ((L.dark ? 0.18f : 0.12f) + (hover ? 0.08f : 0.0f)));
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        g.setColour (L.acc());
        g.drawRoundedRectangle (r, r.getHeight() * 0.5f, 1.0f);
        pro::drawText (g, text(), r, pro::font (12.0f, pro::Weight::bold), L.tokens().text);
    }
    void mouseEnter (const MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const MouseEvent&) override { hover = false; repaint(); }
    void mouseDrag (const MouseEvent& e) override
    {
        if (dragging || e.getDistanceFromDragStart() < 5) return;
        String err;
        const auto f = processor.exportResult (err);
        if (! f.existsAsFile()) return;
        file = f;
        dragging = true;
        DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this, [this] { dragging = false; });
    }
    void mouseUp (const MouseEvent& e) override
    {
        if (! dragging && e.getDistanceFromDragStart() < 5)
        {
            String err;
            file = processor.exportResult (err);
            if (file.existsAsFile()) { file.revealToUser(); if (onFile) onFile (file); }
        }
    }
private:
    MixerProcessor& processor;
    File file;
    bool hover = false, dragging = false;
};

/** Text-Knopf der Fußleiste (optional mit rotem Punkt). */
class FootButton : public Button
{
public:
    FootButton (std::function<String()> t, bool redDot = false) : Button ({}), text (std::move (t)), dot (redDot) {}
    int preferredWidth() const { return roundToInt (pro::textWidth (pro::font (12.0f, pro::Weight::semiBold), text())) + (dot ? 27 : 14); }
    void paintButton (Graphics& g, bool over, bool down) override
    {
        const auto& T = tokens (isDark());
        auto r = getLocalBounds().toFloat();
        if (over || down)
        {
            g.setColour (T.ctrl);
            g.fillRoundedRectangle (r, 5.0f);
        }
        r.removeFromLeft (7.0f);
        if (dot)
        {
            g.setColour (Colour (0xffff453a).withAlpha (active ? 1.0f : 0.9f));
            g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre ({ r.getX() + 3.5f, r.getCentreY() }));
            r.removeFromLeft (13.0f);
        }
        g.setColour (active ? T.text : T.muted);
        g.setFont (pro::font (12.0f, pro::Weight::semiBold));
        g.drawText (text(), r, Justification::centredLeft, false);
    }
    bool active = false;
private:
    std::function<String()> text;
    bool dot;
};

//==============================================================================
/** Reiter der Kopfleiste in voller Höhe; aktiv mit Strich unten in Result-Farbe und leichtem Schein. */
class TabButton : public Button
{
public:
    explicit TabButton (const String& key) : Button (key), textKey (key) {}
    int preferredWidth() const { return roundToInt (pro::textWidth (pro::font (11.5f, pro::Weight::bold, 0.16f), pro::upper (tr (textKey)))) + 28; }
    void paintButton (Graphics& g, bool over, bool) override
    {
        const bool dark = isDark();
        const auto& T = tokens (dark);
        const auto r = getLocalBounds().toFloat();
        const bool on = getToggleState();
        if (on)
        {
            g.setColour (dark ? Colours::white.withAlpha (0.05f) : Colours::black.withAlpha (0.04f));
            g.fillRect (r);
            const auto res = lookFor (Area::result, dark).acc();
            g.setGradientFill (ColourGradient (res.withAlpha (0.0f), 0.0f, r.getBottom() - 12.0f, res.withAlpha (0.22f), 0.0f, r.getBottom(), false));
            g.fillRect (r.withTop (r.getBottom() - 12.0f));
            g.setColour (res);
            g.fillRect (r.withTop (r.getBottom() - 2.0f));
        }
        else if (over)
        {
            g.setColour (dark ? Colours::white.withAlpha (0.03f) : Colours::black.withAlpha (0.03f));
            g.fillRect (r);
        }
        pro::drawText (g, pro::upper (tr (textKey)), r, pro::font (11.5f, pro::Weight::bold, 0.16f), on ? T.text : T.muted);
    }
    String textKey;
};

/** Power-Taster rund 32 mit Ring in Result-Farbe = Bypass (aus: Ring und Symbol gedämpft). */
class PowerButton : public Button
{
public:
    PowerButton() : Button ("power") {}
    void paintButton (Graphics& g, bool over, bool) override
    {
        const bool dark = isDark();
        const auto res = lookFor (Area::result, dark).acc();
        const bool on = ! getToggleState();   // Zustand = Bypass
        const auto r = getLocalBounds().toFloat().reduced (5.0f);   // Schein bleibt innerhalb der Grenzen
        if (on)
        {
            Path p; p.addEllipse (r.expanded (2.0f));
            DropShadow (res.withAlpha (0.35f), 4, {}).drawForPath (g, p);
            g.setColour (res.withAlpha (0.5f));
            g.drawEllipse (r.expanded (1.0f), 2.0f);
        }
        g.setGradientFill (ColourGradient (dark ? Colour (0xff3a3f47) : Colours::white, r.getX() + r.getWidth() * 0.4f, r.getY() + r.getHeight() * 0.35f,
                                           dark ? Colour (0xff16181c) : Colour (0xffd9dce0), r.getRight(), r.getBottom(), true));
        g.fillEllipse (r);
        g.setColour (dark ? Colours::black : Colour (0xff9aa0a8));
        g.drawEllipse (r, 1.0f);
        if (over) { g.setColour (Colours::white.withAlpha (0.06f)); g.fillEllipse (r); }
        const auto c = r.getCentre();
        Path icon;
        icon.startNewSubPath (c.x, c.y - 6.0f);
        icon.lineTo (c.x, c.y - 0.5f);
        icon.addCentredArc (c.x, c.y + 0.5f, 5.0f, 5.0f, 0.0f, degreesToRadians (40.0f), degreesToRadians (320.0f), true);
        g.setColour (on ? res : tokens (dark).faint);
        g.strokePath (icon, PathStrokeType (1.8f, PathStrokeType::curved, PathStrokeType::rounded));
    }
};

/** Preset-Display im Bildschirm-Look: Nummer und Art, Name in Mint mit Schein, rechts Grundton und Stimmen, ◂ ▸. */
class PresetDisplay : public Component, public SettableTooltipClient
{
public:
    PresetDisplay (MixerProcessor& p, pb::PresetManager& m, pro::Session& s) : processor (p), manager (m), session (s)
    {
        pb::setTooltipKey (*this, "tip.preset");
    }
    std::function<void()> onMenu;

    void paint (Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat().reduced (1.0f);   // Rand bleibt bei jedem Faktor im Clip
        const bool dark = isDark();
        g.setColour (Palette::get (dark).screen);
        g.fillRoundedRectangle (r, 6.0f);
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (getLocalBounds());
            g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.7f), 0.0f, 0.0f, Colours::transparentBlack, 0.0f, 7.0f, false));
            g.fillRect (r.withHeight (7.0f));
        }
        g.setColour (dark ? Colours::black : Colour (0xff9aa0a8));
        g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);

        g.setFont (pro::font (12.0f, pro::Weight::bold));
        g.setColour (screenMuted);
        g.drawText (String::fromUTF8 ("\xe2\x97\x82"), Rectangle<float> (4.0f, 0.0f, 16.0f, r.getHeight()), Justification::centred, false);
        g.drawText (String::fromUTF8 ("\xe2\x96\xb8"), Rectangle<float> (r.getRight() - 20.0f, 0.0f, 16.0f, r.getHeight()), Justification::centred, false);

        const auto entries = manager.getEntries();
        int index = 0;
        String kind = tr ("lcd.factory");
        bool isDefault = true;
        for (int i = 0; i < (int) entries.size(); ++i)
            if (pb::PresetManager::displayName (entries[(size_t) i]) == manager.getCurrentDisplayName()
                && entries[(size_t) i].isUser() == manager.currentIsUser())
            {
                index = i;
                kind = entries[(size_t) i].isUser() ? tr ("lcd.user") : tr ("lcd.factory");
                isDefault = entries[(size_t) i].isDefault();
            }
        const auto info = (processor.playSample() != nullptr ? noteName (processor.playSample()->rootNote) : noteName (roundToInt (rawParam (processor, id::rRoot))))
                        + String::fromUTF8 (" \xc2\xb7 ") + String (processor.activeVoices()) + "/" + String (roundToInt (rawParam (processor, id::polyphony)));
        const auto infoF = pro::font (10.5f, pro::Weight::bold, 0.08f, true);
        const float infoW = pro::textWidth (infoF, info) + 4.0f;
        g.setFont (infoF);
        g.setColour (Colour (0xffa3a9b2));
        g.drawText (info, Rectangle<float> (r.getRight() - 24.0f - infoW, 0.0f, infoW, r.getHeight()), Justification::centredRight, false);

        const auto textArea = Rectangle<float> (26.0f, 4.0f, r.getWidth() - 56.0f - infoW, r.getHeight() - 8.0f);
        g.setFont (pro::font (8.5f, pro::Weight::bold, 0.16f));
        g.setColour (screenMuted);
        g.drawText (tr ("lcd.preset", String (index + 1).paddedLeft ('0', 3), pro::upper (kind)), textArea.withHeight (11.0f), Justification::centredLeft, false);
        auto name = pro::upper (isDefault ? tr ("lcd.default") : manager.getCurrentDisplayName());
        if (manager.isModified()) name << " *";
        const auto big = textArea.withTrimmedTop (11.0f);
        const auto f = pro::font (14.0f, pro::Weight::bold, 0.14f);
        g.setFont (f);
        g.setColour (screenMod.withAlpha (0.25f));
        for (auto d : { Point<float> (-1.0f, 0.0f), Point<float> (1.0f, 0.0f), Point<float> (0.0f, 1.0f) })
            g.drawText (name, big.translated (d.x, d.y), Justification::centredLeft, true);
        g.setColour (screenMod);
        g.drawText (name, big, Justification::centredLeft, true);
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (! getLocalBounds().contains (e.getPosition())) return;
        if (e.x < 24)                    session.perform ([this] { manager.step (-1); });
        else if (e.x > getWidth() - 24)  session.perform ([this] { manager.step (1); });
        else if (onMenu)                 onMenu();
        repaint();
    }

private:
    MixerProcessor& processor;
    pb::PresetManager& manager;
    pro::Session& session;
};

//==============================================================================
/** Reiter Main: Signalweg oben, rechte Spalte, Modulation unten. Panels in Body-Koordinaten, ihr Inhalt panel-lokal
    in einem festen Raster: 14-18 px zwischen Reglerreihen, Schiebeschalter mit Abstand zum Rand. */
class MainPage : public Component
{
public:
    static constexpr int Y1 = 40, HR = 396, XA = 16, XB = 300, XL = 584, XR = 818, WA = 276, WL = 226, WR = 290, XC = 1116, WC = 228;
    static constexpr int YM = Y1 + HR + 8, HM = 824 - YM, WM = XC - 8 - XA;                      // Modulation
    static constexpr int YF = Y1, HF = 250, YCh = YF + HF + 8, HCh = 240, YV = YCh + HCh + 8, HV = 824 - YV;   // rechte Spalte
    // Reglerreihen der Slots (lokal): Welle 42..146, Reihe 1 ab 166, Reihe 2 ab 256, Schiene 346..380
    static constexpr int waveY = 42, waveH = 104, row1 = 166, row2 = 256, railY = 346;
    static constexpr int linkCol1 = WL / 4 + 6, linkCol2 = WL - WL / 4 - 6;
    static constexpr int modTabY = 42, modCtlY = 258, modRightX = 664, modRightW = WM - modRightX - 12;

    MainPage (MixerProcessor& p, UiState& u)
        : processor (p), ui (u), filterCurve (p), envView (p), lfoView (p), targets (p), keyboard (p), notice (p)
    {
        setInterceptsMouseClicks (false, true);
        const auto params = [&p] () -> AudioProcessorValueTreeState& { return p.params; };
        const int xs[] = { XA, XB, XR }, ws[] = { WA, WA, WR };
        const char* titles[] = { "title.slotA", "title.slotB", "title.result" };
        const Area areas[] = { Area::slotA, Area::slotB, Area::result };
        for (int s = 0; s < numStages; ++s)
        {
            auto& st = stages[(size_t) s];
            st.panel = std::make_unique<Panel> (titles[s], areas[s], true);
            auto& panel = *st.panel;
            addAndMakeVisible (panel);
            panel.setBounds (xs[s], Y1, ws[s], HR);
            panel.useLocalCoordinates();
            const int x = 0, w = ws[s];
            if (s == stageA) panel.isOn = [this] { return processor.hasSource (stageA); };
            if (s == stageB)
            {
                panel.isOn = [this] { return processor.isBActive(); };
                panel.onSquareClick = [this] { setParam (processor, id::bOn, rawParam (processor, id::bOn) > 0.5f ? 0.0f : 1.0f); };
            }
            if (s == stageR) panel.isOn = [this] { return processor.edited (stageR) != nullptr; };

            st.wave = std::make_unique<WaveView> (p, s);
            panel.place (*st.wave, { 8, waveY, w - 16, waveH });
            st.tools = std::make_unique<HeadButton> ("btn.tools");
            st.tools->onClick = [this, s] { if (ui.showTools) ui.showTools (s); };
            panel.addAndMakeVisible (*st.tools);
            st.bake = std::make_unique<HeadButton> ("btn.bake");
            st.bake->onClick = [this, s] { processor.setBaked (s, ! processor.isBakeRequested (s)); if (ui.refreshAll) ui.refreshAll(); };
            panel.addAndMakeVisible (*st.bake);
            if (s == stageR) st.bake->setAccented (true);

            const auto knob = [&] (const String& pid, const String& key, int kx, int cy)
            {
                auto k = std::make_unique<Knob> (p, pid, 28);
                if (key.isNotEmpty()) k->setCaptionKey (key);
                k->placeAt (panel, kx, cy);
                st.knobs.push_back (std::move (k));
            };
            st.length = std::make_unique<VirtualKnob> (28, "knob.length");
            st.length->get01 = [this, s] { const auto set = processor.stageSettings (s); return (float) jlimit (0.0, 1.0, set.end - set.start); };
            st.length->set01 = [this, s] (float v)
            {
                const auto set = processor.stageSettings (s);
                if (auto* param = processor.params.getParameter (id::stage (s, id::end)))
                    param->setValueNotifyingHost ((float) jlimit (set.start + 0.002, 1.0, set.start + (double) jmax (0.002f, v)));
            };
            st.length->onBegin = [this, s] { if (auto* q = processor.params.getParameter (id::stage (s, id::end))) q->beginChangeGesture(); };
            st.length->onEnd = [this, s] { if (auto* q = processor.params.getParameter (id::stage (s, id::end))) q->endChangeGesture(); };
            st.length->text = [this, s]
            {
                const auto set = processor.stageSettings (s);
                double secs = set.end - set.start;
                if (auto snd = (s == stageR ? processor.resultRaw() : processor.source (s))) secs *= snd->seconds();
                else return pro::fmt::percent ((float) secs * 100.0f);
                return secondsText (secs);
            };
            if (s != stageR)
            {
                const float st3 = (float) w * 2.0f / 3.0f / 2.0f, x0 = (float) x + (float) w / 3.0f;
                st.octave = std::make_unique<DigitDisplay> (p.params, id::stage (s, id::octave), 70, "knob.octave");
                st.octave->setFormatter ([] (float v) { const int o = roundToInt (v); return pro::fmt::realMinus ((o > 0 ? "+" : "") + String (o)); });
                const auto pref = st.octave->preferredSize();
                panel.place (*st.octave, { 12, row1 - 6, pref.x, pref.y });   // Bildschirm mittig zum Reglerring
                knob (id::stage (s, id::cents), "knob.cent", roundToInt (x0 + st3 * 0.5f), row1 + 20);
                knob (id::stage (s, id::level), "knob.level", roundToInt (x0 + st3 * 1.5f), row1 + 20);
                const float st2 = (float) w / 3.0f;
                knob (id::stage (s, id::start), "knob.start", roundToInt ((float) x + st2 * 0.5f), row2 + 20);
                st.length->placeAt (panel, roundToInt ((float) x + st2 * 1.5f), row2 + 20);
                knob (id::stage (s, id::crossfade), "knob.xfade", roundToInt ((float) x + st2 * 2.5f), row2 + 20);
            }
            else
            {
                const float st4 = (float) (w - 80) / 3.0f;   // vier Regler zwischen 40 und w - 40
                knob (id::rRoot, "knob.root", 40, row1 + 20);
                knob (id::rFine, "knob.fine", 40 + roundToInt (st4), row1 + 20);
                knob (id::stage (s, id::start), "knob.start", 40 + roundToInt (st4 * 2.0f), row1 + 20);
                st.length->placeAt (panel, w - 40, row1 + 20);
                const float x0 = (float) x + (float) w / 8.0f, st3 = (float) w * 0.75f / 3.0f;
                knob (id::stage (s, id::fadeIn), "knob.fadeIn", roundToInt (x0 + st3 * 0.5f), row2 + 20);
                knob (id::stage (s, id::fadeOut), "knob.fadeOut", roundToInt (x0 + st3 * 1.5f), row2 + 20);
                knob (id::stage (s, id::crossfade), "knob.xfade", roundToInt (x0 + st3 * 2.5f), row2 + 20);
            }
            st.mode = std::make_unique<SlideSwitch> (p.params, id::stage (s, id::mode), w - 24);
            panel.place (*st.mode, { 12, railY, w - 24, 34 });
        }
        ignoreUnused (params);

        // Link
        linkPanel = std::make_unique<Panel> ("panel.link", Area::result, false);
        addAndMakeVisible (*linkPanel);
        linkPanel->setBounds (XL, Y1, WL, HR);
        linkPanel->useLocalCoordinates();
        const auto modes = Linker::modeNames();
        for (int i = 0; i < modes.size(); ++i)
        {
            auto* b = linkModes.add (new HeadButton (modes[i], 10.5f, false));
            b->onClick = [this, i] { setParam (processor, id::linkMode, (float) i); };
            const int bw = (WL - 16 - 12) / 3;
            linkPanel->place (*b, { 8 + (i % 3) * (bw + 6), 42 + (i / 3) * 30, bw, 24 });
        }
        amount = std::make_unique<Knob> (p, id::linkAmount, 32);
        amount->setCaptionKey ("knob.amount");
        amount->placeAt (*linkPanel, linkCol1, 144 + 22);
        wet = std::make_unique<Knob> (p, id::linkWet, 32);
        wet->setCaptionKey ("knob.mix");
        wet->placeAt (*linkPanel, linkCol2, 144 + 22);
        offset = std::make_unique<Knob> (p, id::linkOffset, 24);
        offset->setCaptionKey ("knob.offset");
        offset->setFormatter ([] (float v) { return pro::fmt::realMinus (localNumber (v, 1) + " ms"); });
        offset->placeAt (*linkPanel, linkCol1, 234 + 18);
        bLevel = std::make_unique<Knob> (p, id::stage (stageB, id::level), 24);
        bLevel->setCaptionKey ("knob.levelB");
        bLevel->placeAt (*linkPanel, linkCol2, 234 + 18);
        p1 = std::make_unique<Knob> (p, id::linkP1, 24);
        p1->placeAt (*linkPanel, linkCol1, 314 + 18);
        p2 = std::make_unique<Knob> (p, id::linkP2, 24);
        p2->placeAt (*linkPanel, linkCol2, 314 + 18);
        linkNoParams = std::make_unique<CaptionLabel> ([this] { return tr ("link.noParams"); }, true, 11.0f, false);
        linkNoParams->just = Justification::centred;
        linkPanel->place (*linkNoParams, { 8, 314, WL - 16, 64 });
        invertB = std::make_unique<HeadButton> ("btn.invertB");
        invertB->setClickingTogglesState (true);
        invertAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (p.params, id::stage (stageB, id::invert), *invertB);
        linkPanel->addAndMakeVisible (*invertB);
        align = std::make_unique<HeadButton> ("btn.align");
        pb::setTooltipKey (*align, "tip.align");
        align->onClick = [this] { processor.alignB(); };
        linkPanel->addAndMakeVisible (*align);

        // Filter
        filterPanel = std::make_unique<Panel> ("title.filter", Area::result, true);
        filterPanel->setSubKey ("sub.resultOnly");
        filterPanel->isOn = [this] { return roundToInt (rawParam (processor, id::filterType)) != 0; };
        addAndMakeVisible (*filterPanel);
        filterPanel->setBounds (XC, YF, WC, HF);
        filterPanel->useLocalCoordinates();
        StringArray shortNames;
        for (int i = 0; i < 7; ++i) shortNames.add (tr ("filter.short." + String (i)));
        filterType = std::make_unique<RotarySwitch> (p.params, id::filterType, shortNames);
        filterType->setTooltipKey ("tip.filterResult");
        filterType->placeCentre (*filterPanel, 66, 94);
        filterPanel->place (filterCurve, { 130, 56, WC - 142, 70 });
        const char* fIds[] = { id::cutoff, id::resonance, id::filterKey, id::drive };
        const char* fKeys[] = { "knob.cutoff", "knob.reso", "knob.keyTrk", "knob.drive" };
        const int fTargets[] = { (int) ModTarget::cutoff, (int) ModTarget::resonance, -1, (int) ModTarget::drive };
        for (int i = 0; i < 4; ++i)
        {
            auto k = std::make_unique<Knob> (p, fIds[i], 26, fTargets[i], ui.selectedSource);
            k->setCaptionKey (fKeys[i]);
            k->placeAt (*filterPanel, 32 + roundToInt ((float) (WC - 64) / 3.0f * (float) i), 170 + 19);
            modKnobs.push_back (k.get());
            filterKnobs.push_back (std::move (k));
        }

        // Channel
        channelPanel = std::make_unique<Panel> ("title.channel", Area::result, false);
        addAndMakeVisible (*channelPanel);
        channelPanel->setBounds (XC, YCh, WC, HCh);
        channelPanel->useLocalCoordinates();
        keyTrack = std::make_unique<Tag> (p.params, id::keyTrack, "btn.keyTrack");
        channelPanel->addAndMakeVisible (*keyTrack);
        keyTrack->setBounds (channelPanel->headSlot (WC - 8 - keyTrack->preferredWidth(), keyTrack->preferredWidth()));
        volume = std::make_unique<Fader> (p, id::volume, 96, (int) ModTarget::volume, &ui.selectedSource);
        volume->setCaptionKey ("knob.volume");
        volume->placeAt (*channelPanel, 42, 46);
        const auto chan = [&] (std::unique_ptr<Knob>& k, const char* pid, const char* key, int target, int kx, int cy)
        {
            k = target >= 0 ? std::make_unique<Knob> (p, pid, 28, target, ui.selectedSource) : std::make_unique<Knob> (p, pid, 28);
            k->setCaptionKey (key);
            k->placeAt (*channelPanel, kx, cy);
            if (target >= 0) modKnobs.push_back (k.get());
        };
        chan (pan, id::pan, "knob.pan", (int) ModTarget::pan, 120, 54 + 20);
        chan (pitch, id::pitch, "knob.pitch", (int) ModTarget::pitch, 188, 54 + 20);
        chan (bend, id::bend, "knob.bend", -1, 120, 146 + 20);
        chan (velocity, id::velSens, "knob.velocity", -1, 188, 146 + 20);
        bend->setFormatter ([] (float v) { return String::fromUTF8 ("\xc2\xb1") + String (roundToInt (v)) + " st"; });

        // Voices
        voicesPanel = std::make_unique<Panel> ("title.voices", Area::result, false);
        addAndMakeVisible (*voicesPanel);
        voicesPanel->setBounds (XC, YV, WC, HV);
        voicesPanel->useLocalCoordinates();
        mono = std::make_unique<Lever> (p.params, id::mono, "btn.mono");
        mono->setTooltipKey ("tip.mono");
        mono->onToggled = [this] { if (! isOn (id::mono) && isOn (id::legato)) setParam (processor, id::legato, 0.0f); };
        voicesPanel->place (*mono, { 36 - 26, 48, 52, 62 });
        legato = std::make_unique<Lever> (p.params, id::legato, "btn.legato");
        legato->setTooltipKey ("tip.legato");
        legato->onToggled = [this] { if (isOn (id::legato) && ! isOn (id::mono)) setParam (processor, id::mono, 1.0f); };
        voicesPanel->place (*legato, { 114 - 26, 48, 52, 62 });
        gate = std::make_unique<Lever> (p.params, id::gate, "btn.gate");
        gate->setTooltipKey ("tip.gate");
        voicesPanel->place (*gate, { 192 - 26, 48, 52, 62 });
        qualityCaption = std::make_unique<CaptionLabel> ([] { return tr ("knob.quality"); }, false, 9.5f);
        qualityCaption->just = Justification::centred;
        voicesPanel->place (*qualityCaption, { 12, 128, 96, 14 });
        quality = std::make_unique<SlideSwitch> (p.params, id::quality, 96);
        voicesPanel->place (*quality, { 12, 148, 96, 34 });
        voices = std::make_unique<DigitDisplay> (p.params, id::polyphony, 70, "knob.voices");
        voices->setFormatter ([] (float v) { return String (roundToInt (v)); });
        voicesPanel->place (*voices, { 126, 128, 90, 46 });
        glide = std::make_unique<Knob> (p, id::glide, 30);
        glide->setCaptionKey ("knob.glide");
        glide->setTooltipKey ("tip.porta");
        glide->placeAt (*voicesPanel, 60, 198 + 21);
        declick = std::make_unique<Knob> (p, id::declick, 30);
        declick->setCaptionKey ("knob.declick");
        declick->setTooltipKey ("tip.declick");
        declick->placeAt (*voicesPanel, 171, 198 + 21);

        // Modulation
        modPanel = std::make_unique<Panel> ("panel.modulation", Area::mod, false);
        modPanel->setSubKey ("hint.modDrag");
        addAndMakeVisible (*modPanel);
        modPanel->setBounds (XA, YM, WM, HM);
        modPanel->useLocalCoordinates();
        for (int i = 0; i < (int) ModSource::count; ++i)
        {
            auto* t = sourceTabs.add (new SourceTab (i));
            t->onSelect = [this] (int src) { if (ui.selectSource) ui.selectSource (src); };
            modPanel->place (*t, { 12 + i * 80, modTabY, 76, 20 });
        }
        modPanel->place (envView, { 12, 70, 640, 176 });
        modPanel->place (lfoView, { 12, 70, 640, 176 });
        modPanel->place (infoView, { 12, 70, 640, 176 });
        beats = std::make_unique<HeadButton> ("", 11.0f, false);
        beats->onClick = [this] { beatsMenu(); };
        modPanel->addAndMakeVisible (*beats);
        sync = std::make_unique<Tag> (p.params, id::env (1, "Sync"), "btn.sync");
        modPanel->addAndMakeVisible (*sync);
        const char* envNames[] = { "Delay", "Attack", "Hold", "Decay", "Sustain", "Release" };
        const char* envKeys[] = { "knob.delay", "knob.attack", "knob.hold", "knob.decay", "knob.sustain", "knob.release" };
        const char* tensNames[] = { "TensA", "TensD", "TensR" };
        const char* tensKeys[] = { "knob.curveA", "knob.curveD", "knob.curveR" };
        for (int n = 1; n <= 3; ++n)
        {
            auto& set = envSets[(size_t) n - 1];
            for (int i = 0; i < 6; ++i)
            {
                auto f = std::make_unique<Fader> (p, id::env (n, envNames[i]), 64);
                f->setCaptionKey (envKeys[i]);
                if (i != 4) f->setFormatter ([] (float v) { return timeText (v); });
                f->placeAt (*modPanel, 46 + i * 58, modCtlY);
                set.faders.push_back (std::move (f));
            }
            for (int i = 0; i < 3; ++i)
            {
                auto k = std::make_unique<Knob> (p, id::env (n, tensNames[i]), 28);
                k->setCaptionKey (tensKeys[i]);
                k->setFormatter ([] (float v) { const int pc = roundToInt (v * 100.0f); return pro::fmt::realMinus ((pc > 0 ? "+" : "") + String (pc) + " %"); });
                k->placeAt (*modPanel, 424 + i * 84, modCtlY + 52);
                set.curves.push_back (std::move (k));
            }
        }
        for (int n = 1; n <= 3; ++n)
        {
            auto& set = lfoSets[(size_t) n - 1];
            set.shapeCaption = std::make_unique<CaptionLabel> ([] { return tr ("knob.shape"); }, false, 9.5f);
            modPanel->place (*set.shapeCaption, { 24, modCtlY, 260, 14 });
            set.shape = std::make_unique<SlideSwitch> (p.params, id::lfo (n, "Shape"), 260);
            modPanel->place (*set.shape, { 24, modCtlY + 20, 260, 34 });
            set.delay = std::make_unique<Fader> (p, id::lfo (n, "Delay"), 64);
            set.delay->setCaptionKey ("knob.delay");
            set.delay->setFormatter ([] (float v) { return timeText (v); });
            set.delay->placeAt (*modPanel, 340, modCtlY);
            set.attack = std::make_unique<Fader> (p, id::lfo (n, "Attack"), 64);
            set.attack->setCaptionKey ("knob.attack");
            set.attack->setFormatter ([] (float v) { return timeText (v); });
            set.attack->placeAt (*modPanel, 398, modCtlY);
            set.rate = std::make_unique<Knob> (p, id::lfo (n, "Rate"), 28);
            set.rate->setCaptionKey ("knob.rate");
            set.rate->placeAt (*modPanel, 488, modCtlY + 52);
            set.depth = std::make_unique<Knob> (p, id::lfo (n, "Depth"), 28);
            set.depth->setCaptionKey ("knob.depth");
            set.depth->placeAt (*modPanel, 580, modCtlY + 52);
        }
        targetsCaption = std::make_unique<CaptionLabel> ([this] { return tr ("caption.targets", tr (modSourceNames()[ui.selectedSource])); });
        modPanel->place (*targetsCaption, { modRightX, 70, modRightW, 16 });
        modPanel->place (targets, { modRightX, 94, modRightW, 152 });
        keysCaption = std::make_unique<CaptionLabel> ([this] { return tr ("keys.root", noteName (keyboard.rootNote())); }, true);
        modPanel->place (*keysCaption, { modRightX, modCtlY, modRightW, 16 });
        modPanel->place (keyboard, { modRightX, modCtlY + 22, modRightW, 62 });
        keyboard.setKeyWidth ((float) modRightW / 21.0f);
        modPanel->addChildComponent (notice);
        notice.setBounds (keyboard.getBounds());
        layoutHeads();
    }

    void paint (Graphics& g) override
    {
        // kleine Pfeile zwischen den Panels (Signalweg)
        g.setColour (lookFor (Area::neutral, isDark()).tokens().faint);
        const float cy = (float) (Y1 + waveY + waveH / 2);
        for (int x : { XB - 4, XL - 4, XR - 4 })
        {
            Path a;
            a.addTriangle ((float) x - 3.0f, cy - 5.0f, (float) x - 3.0f, cy + 5.0f, (float) x + 3.0f, cy);
            g.fillPath (a);
        }
    }

    /** Kopf-Tasten rechts im Panelkopf, Breite nach Text (Deutsch ist länger). */
    void layoutHeads()
    {
        const auto widthOf = [] (const HeadButton& b, int minW) { return jmax (minW, roundToInt (pro::textWidth (pro::font (10.5f, pro::Weight::bold, 0.08f), pro::upper (tr (b.textKey)))) + 14); };
        const int ws[] = { WA, WA, WR };
        for (int s = 0; s < numStages; ++s)
        {
            auto& st = stages[(size_t) s];
            const int bw = widthOf (*st.bake, 48), tw = widthOf (*st.tools, 48);
            const int right = ws[s] - 8;
            st.bake->setBounds (st.panel->headSlot (right - bw, bw));
            st.tools->setBounds (st.panel->headSlot (right - bw - 4 - tw, tw));
        }
        int aw = widthOf (*align, 50), iw = widthOf (*invertB, 66);
        const int avail = WL - 8 - 56 - 4;
        if (aw + iw > avail) { const float k = (float) avail / (float) (aw + iw); aw = roundToInt ((float) aw * k); iw = avail - aw; }
        align->setBounds (linkPanel->headSlot (WL - 8 - aw, aw));
        invertB->setBounds (linkPanel->headSlot (WL - 8 - aw - 4 - iw, iw));

        // Modulation: Beats-Kapsel und SYNC auf der Reiterleiste (gleiche Höhe und Mitte), rechtsbündig mit der Zielliste
        constexpr int tabY = modTabY, tabH = 20, rightEdge = modRightX + modRightW;
        const int sw = sync->preferredWidth();
        sync->setBounds (modPanel->toLocal ({ rightEdge - sw, tabY, sw, tabH }));
        beats->setBounds (modPanel->toLocal ({ rightEdge - sw - 6 - 52, tabY, 52, tabH }));
    }

    void selectSource (int s)
    {
        for (auto* t : sourceTabs) { t->selected = t->source == s; t->repaint(); }
        const bool env = isEnvSource (s), lfo = isLfoSource (s);
        const int en = s - (int) ModSource::env1 + 1, ln = s - (int) ModSource::lfo1 + 1;
        envView.setVisible (env);
        lfoView.setVisible (lfo);
        infoView.setVisible (! env && ! lfo);
        if (env) envView.setEnvelope (en);
        if (lfo) lfoView.setLfo (ln);
        infoView.setSource (s);
        for (int n = 1; n <= 3; ++n)
        {
            for (auto& f : envSets[(size_t) n - 1].faders) f->setVisible (env && n == en);
            for (auto& k : envSets[(size_t) n - 1].curves) k->setVisible (env && n == en);
            auto& l = lfoSets[(size_t) n - 1];
            for (Component* c : { (Component*) l.shapeCaption.get(), (Component*) l.shape.get(), (Component*) l.delay.get(), (Component*) l.attack.get(),
                                  (Component*) l.rate.get(), (Component*) l.depth.get() })
                c->setVisible (lfo && n == ln);
        }
        beats->setVisible (lfo);
        sync->setVisible (env || lfo);
        if (env) sync->setParameter (id::env (en, "Sync"));
        if (lfo) sync->setParameter (id::lfo (ln, "Sync"));
        targets.setSource (s);
        refresh();
    }

    void refresh()
    {
        for (int s = 0; s < numStages; ++s)
        {
            auto& st = stages[(size_t) s];
            const bool autoBaked = s != stageR && processor.isBActive() && processor.isStageBaked (s);
            st.bake->setToggleState (processor.isStageBaked (s), dontSendNotification);
            st.bake->setTextKey (autoBaked || processor.isStageBaked (s) ? "btn.baked" : "btn.bake");
            st.bake->setEnabled (s == stageB ? false : ! autoBaked);
            st.bake->setTooltip (tr (autoBaked ? "tip.bakeAuto" : "tip.bake"));
            st.bake->setAlpha (st.bake->isEnabled() || processor.isStageBaked (s) ? 1.0f : 0.5f);
            st.length->repaint();
            st.wave->repaint();
            st.panel->repaint();
        }
        layoutHeads();
        const bool hasB = processor.isBActive();
        const int mode = roundToInt (rawParam (processor, id::linkMode));
        for (int i = 0; i < linkModes.size(); ++i)
            linkModes[i]->setToggleState (i == mode, dontSendNotification);
        for (Component* c : linkPanel->getChildren())
        {
            c->setEnabled (hasB);
            c->setAlpha (hasB ? 1.0f : 0.45f);
        }
        const auto pn = Linker::paramNames ((LinkMode) mode);
        p1->setCaptionKey (pn[0].isNotEmpty() ? pn[0] : String ("knob.unused"));
        p2->setCaptionKey (pn[1].isNotEmpty() ? pn[1] : String ("knob.unused"));
        for (auto [k, on] : std::initializer_list<std::pair<Knob*, bool>> { { p1.get(), pn[0].isNotEmpty() }, { p2.get(), pn[1].isNotEmpty() } })
        {
            k->setActive (true);   // setActive merkt sich den Zustand: erst zurücksetzen, dann richtig setzen
            k->setActive (hasB && on);
            k->setAlpha (hasB ? 1.0f : 0.45f);
            k->setVisible (on);    // ungenutzt bei dieser Art: ausblenden, Platz bleibt im Raster
        }
        linkNoParams->setVisible (pn[0].isEmpty() && pn[1].isEmpty());
        notice.setVisible (! processor.isPlayable());
        notice.repaint();
        if (isLfoSource (ui.selectedSource))
        {
            const int ln = ui.selectedSource - (int) ModSource::lfo1 + 1;
            pro::ParamRef beatsRef (processor.params, id::lfo (ln, "Beats"));
            beats->setTextKey (String::fromUTF8 ("\xe2\x80\xb9 ") + beatsRef.text() + String::fromUTF8 (" \xe2\x80\xba"));
            const bool synced = rawParam (processor, id::lfo (ln, "Sync")) > 0.5f;
            lfoSets[(size_t) ln - 1].rate->setActive (! synced);
            beats->setAlpha (synced ? 1.0f : 0.6f);
        }
        for (auto* k : modKnobs) k->repaint();
        volume->repaint();
        targets.repaint();
        repaintScreens();
        keysCaption->repaint();
        targetsCaption->repaint();
    }

    void repaintScreens()
    {
        filterCurve.repaint();
        envView.repaint();
        lfoView.repaint();
        filterPanel->repaint();
        for (auto& st : stages) st.wave->repaint();
    }

    void languageChanged()
    {
        for (int i = 0; i < 7; ++i) ignoreUnused (i);
        layoutHeads();
        refresh();
    }

private:
    struct Stage
    {
        std::unique_ptr<Panel> panel;
        std::unique_ptr<WaveView> wave;
        std::unique_ptr<HeadButton> tools, bake;
        std::unique_ptr<DigitDisplay> octave;
        std::vector<std::unique_ptr<Knob>> knobs;
        std::unique_ptr<VirtualKnob> length;
        std::unique_ptr<SlideSwitch> mode;
    };
    struct EnvSet { std::vector<std::unique_ptr<Fader>> faders; std::vector<std::unique_ptr<Knob>> curves; };
    struct LfoSet
    {
        std::unique_ptr<CaptionLabel> shapeCaption;
        std::unique_ptr<SlideSwitch> shape;
        std::unique_ptr<Fader> delay, attack;
        std::unique_ptr<Knob> rate, depth;
    };

    bool isOn (const char* pid) const { return rawParam (processor, pid) > 0.5f; }

    void beatsMenu()
    {
        if (! isLfoSource (ui.selectedSource)) return;
        const int ln = ui.selectedSource - (int) ModSource::lfo1 + 1;
        pro::ParamRef ref (processor.params, id::lfo (ln, "Beats"));
        PopupMenu menu;
        const auto names = ref.choices();
        const int cur = roundToInt (ref.plain());
        for (int i = 0; i < names.size(); ++i)
            menu.addItem (i + 1, names[i], true, i == cur);
        SafePointer<MainPage> safe (this);
        menu.showMenuAsync (PopupMenu::Options().withTargetComponent (beats.get()), [this, safe, ln] (int r)
        {
            if (safe == nullptr || r <= 0) return;
            setParam (processor, id::lfo (ln, "Beats"), (float) (r - 1));
            if (rawParam (processor, id::lfo (ln, "Sync")) < 0.5f) setParam (processor, id::lfo (ln, "Sync"), 1.0f);
            refresh();
        });
    }

    MixerProcessor& processor;
    UiState& ui;
    std::array<Stage, numStages> stages;
    std::unique_ptr<Panel> linkPanel, filterPanel, channelPanel, voicesPanel, modPanel;
    OwnedArray<HeadButton> linkModes;
    std::unique_ptr<Knob> amount, wet, offset, bLevel, p1, p2;
    std::unique_ptr<CaptionLabel> linkNoParams;
    std::unique_ptr<HeadButton> invertB, align, beats;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> invertAttachment;
    std::unique_ptr<RotarySwitch> filterType;
    FilterCurve filterCurve;
    std::vector<std::unique_ptr<Knob>> filterKnobs;
    std::vector<Knob*> modKnobs;
    std::unique_ptr<Tag> keyTrack, sync;
    std::unique_ptr<Fader> volume;
    std::unique_ptr<Knob> pan, pitch, bend, velocity, glide, declick;
    std::unique_ptr<Lever> mono, legato, gate;
    std::unique_ptr<CaptionLabel> qualityCaption, targetsCaption, keysCaption;
    std::unique_ptr<SlideSwitch> quality;
    std::unique_ptr<DigitDisplay> voices;
    OwnedArray<SourceTab> sourceTabs;
    EnvelopeView envView;
    LfoView lfoView;
    SourceInfoView infoView;
    std::array<EnvSet, 3> envSets;
    std::array<LfoSet, 3> lfoSets;
    TargetsView targets;
public:
    MixerKeyboard keyboard;
private:
    KeyboardNotice notice;
};

//==============================================================================
/** Reiter Effects: Effektkette je Stufe mit Wellenform, Backen und Werkzeugen. */
class EffectsPage : public Component
{
public:
    static constexpr int effW = (1360 - 32 - 20) / 3;
    EffectsPage (MixerProcessor& p, UiState& u) : processor (p), ui (u)
    {
        setInterceptsMouseClicks (false, true);
        const char* titles[] = { "title.slotA", "title.slotB", "title.result" };
        const Area areas[] = { Area::slotA, Area::slotB, Area::result };
        for (int s = 0; s < numStages; ++s)
        {
            auto& c = cols[(size_t) s];
            const int x = 16 + s * (effW + 10), w = effW;
            c.panel = std::make_unique<Panel> (titles[s], areas[s], true);
            addAndMakeVisible (*c.panel);
            c.panel->setBounds (x, 40, w, 784);
            if (s == stageA) c.panel->isOn = [this] { return processor.hasSource (stageA); };
            if (s == stageB) c.panel->isOn = [this] { return processor.isBActive(); };
            if (s == stageR) c.panel->isOn = [this] { return processor.edited (stageR) != nullptr; };
            c.wave = std::make_unique<WaveView> (p, s);
            c.panel->place (*c.wave, { x + 8, 74, w - 16, 104 });
            c.chainCaption = std::make_unique<CaptionLabel> ([] { return tr ("chain.title"); });
            c.panel->place (*c.chainCaption, { x + 12, 196, w - 24, 16 });
            c.chain = std::make_unique<ChainView> (p, s);
            c.chain->onAdd = [this, s] { if (ui.showBrowser) ui.showBrowser (s); };
            c.panel->place (*c.chain, { x + 12, 218, w - 24, 500 });
            c.state = std::make_unique<CaptionLabel> ([this, s] { return stateText (s); }, true, 12.0f, false);
            c.panel->place (*c.state, { x + 12, 732, w - 24, 72 });
            c.state->just = Justification::topLeft;
            c.tools = std::make_unique<HeadButton> ("btn.tools");
            c.tools->onClick = [this, s] { if (ui.showTools) ui.showTools (s); };
            c.panel->addAndMakeVisible (*c.tools);
            c.bake = std::make_unique<HeadButton> ("btn.bake");
            c.bake->onClick = [this, s] { processor.setBaked (s, ! processor.isBakeRequested (s)); if (ui.refreshAll) ui.refreshAll(); };
            c.panel->addAndMakeVisible (*c.bake);
        }
    }

    void refresh()
    {
        for (int s = 0; s < numStages; ++s)
        {
            auto& c = cols[(size_t) s];
            c.chain->refresh();
            const bool autoBaked = s != stageR && processor.isBActive() && processor.isStageBaked (s);
            c.bake->setToggleState (processor.isStageBaked (s), dontSendNotification);
            c.bake->setTextKey (autoBaked || processor.isStageBaked (s) ? "btn.baked" : "btn.bake");
            c.bake->setEnabled (s == stageB ? false : ! autoBaked);
            c.bake->setTooltip (tr (autoBaked ? "tip.bakeAuto" : "tip.bake"));
            c.bake->setAlpha (c.bake->isEnabled() || processor.isStageBaked (s) ? 1.0f : 0.5f);
            const auto widthOf = [] (const HeadButton& b) { return jmax (48, roundToInt (pro::textWidth (pro::font (10.5f, pro::Weight::bold, 0.08f), pro::upper (tr (b.textKey)))) + 14); };
            const int w = effW, bw = widthOf (*c.bake), tw = widthOf (*c.tools);
            c.bake->setBounds (c.panel->headSlot (w - 8 - bw, bw));
            c.tools->setBounds (c.panel->headSlot (w - 8 - bw - 4 - tw, tw));
            c.state->repaint();
            c.wave->repaint();
            c.panel->repaint();
        }
    }

private:
    String stateText (int s) const
    {
        if (processor.isStageBaked (s)) return tr (s != stageR && processor.isBActive() ? "chain.autoBaked" : "chain.baked");
        if (processor.isChainLive (s)) return tr ("chain.live");
        return tr ("chain.hint");
    }
    struct Column
    {
        std::unique_ptr<Panel> panel;
        std::unique_ptr<WaveView> wave;
        std::unique_ptr<CaptionLabel> chainCaption, state;
        std::unique_ptr<ChainView> chain;
        std::unique_ptr<HeadButton> tools, bake;
    };
    MixerProcessor& processor;
    UiState& ui;
    std::array<Column, numStages> cols;
};

//==============================================================================
/** Reiter Matrix: alle Modulationen als Raster. */
class MatrixPage : public Component
{
public:
    MatrixPage (MixerProcessor& p) : matrix (p)
    {
        setInterceptsMouseClicks (false, true);
        panel = std::make_unique<Panel> ("panel.matrix", Area::mod, false);
        panel->setSubKey ("matrix.sub");
        addAndMakeVisible (*panel);
        panel->setBounds (16, 40, 1328, 784);
        panel->place (matrix, { 32, 80, 1296, 26 + 8 * 52 });
        hint = std::make_unique<CaptionLabel> ([] { return tr ("matrix.hint"); }, true, 12.0f, false);
        panel->place (*hint, { 32, 560, 1296, 80 });
        hint->just = Justification::topLeft;
    }
    void refresh() { matrix.repaint(); }
private:
    std::unique_ptr<Panel> panel;
    MatrixView matrix;
    std::unique_ptr<CaptionLabel> hint;
};

//==============================================================================
/** Reiter Global: Export, Mitschnitt, Klang (Qualität, Stimmen), Ordner und Verknüpfungsart. */
class GlobalPage : public Component
{
public:
    GlobalPage (MixerProcessor& p, UiState& u) : processor (p), ui (u), drag (p)
    {
        setInterceptsMouseClicks (false, true);
        exportPanel = std::make_unique<Panel> ("title.export", Area::result, false);
        exportPanel->setSubKey ("hint.export");
        addAndMakeVisible (*exportPanel);
        exportPanel->setBounds (16, 40, 659, 360);
        exportPanel->place (drag, { 32, 84, drag.preferredWidth() + 20, 30 });
        const auto button = [&] (std::unique_ptr<HeadButton>& b, const char* key, Rectangle<int> r, Panel& panel)
        {
            b = std::make_unique<HeadButton> (key, 12.0f, false);
            panel.place (*b, r);
        };
        button (exportResult, "foot.exportResult", { 32, 132, 180, 28 }, *exportPanel);
        button (exportNote, "foot.note", { 222, 132, 180, 28 }, *exportPanel);
        button (exportMidi, "foot.midi", { 412, 132, 180, 28 }, *exportPanel);
        button (exportFolder, "btn.exportFolder", { 32, 172, 180, 28 }, *exportPanel);
        exportHint = std::make_unique<CaptionLabel> ([] { return tr ("global.exportHint"); }, true, 12.0f, false);
        exportHint->just = Justification::topLeft;
        exportPanel->place (*exportHint, { 32, 220, 590, 130 });

        recordPanel = std::make_unique<Panel> ("panel.record", Area::result, false);
        addAndMakeVisible (*recordPanel);
        recordPanel->setBounds (685, 40, 659, 360);
        recordPanel->setDesignOrigin (646, 40);   // Inhalt in Mockup-Koordinaten
        button (record, "foot.record", { 662, 84, 180, 30 }, *recordPanel);
        recordInfo = std::make_unique<CaptionLabel> ([this] { return processor.isRecording() ? tr ("global.recording", roundToInt (processor.recordedSeconds())) : tr ("global.recordHint"); },
                                                    true, 12.0f, false);
        recordInfo->just = Justification::topLeft;
        recordPanel->place (*recordInfo, { 662, 132, 586, 120 });

        soundPanel = std::make_unique<Panel> ("panel.sound", Area::result, false);
        addAndMakeVisible (*soundPanel);
        soundPanel->setBounds (16, 408, 659, 416);
        soundPanel->setDesignOrigin (16, 380);
        qualityCaption = std::make_unique<CaptionLabel> ([] { return tr ("knob.quality"); }, false, 9.5f);
        qualityCaption->just = Justification::centred;
        soundPanel->place (*qualityCaption, { 40, 420, 120, 14 });
        quality = std::make_unique<SlideSwitch> (p.params, id::quality, 120);
        soundPanel->place (*quality, { 40, 440, 120, 34 });
        voices = std::make_unique<DigitDisplay> (p.params, id::polyphony, 70, "knob.voices");
        voices->setFormatter ([] (float v) { return String (roundToInt (v)); });
        soundPanel->place (*voices, { 200, 420, 90, 46 });
        glide = std::make_unique<Knob> (p, id::glide, 34);
        glide->setCaptionKey ("knob.glide");
        glide->placeAt (*soundPanel, 360, 450);
        declick = std::make_unique<Knob> (p, id::declick, 34);
        declick->setCaptionKey ("knob.declick");
        declick->placeAt (*soundPanel, 450, 450);
        bend = std::make_unique<Knob> (p, id::bend, 34);
        bend->setCaptionKey ("knob.bend");
        bend->setFormatter ([] (float v) { return String::fromUTF8 ("\xc2\xb1") + String (roundToInt (v)) + " st"; });
        bend->placeAt (*soundPanel, 540, 450);
        soundHint = std::make_unique<CaptionLabel> ([] { return tr ("global.soundHint"); }, true, 12.0f, false);
        soundHint->just = Justification::topLeft;
        soundPanel->place (*soundHint, { 40, 540, 580, 150 });

        folderPanel = std::make_unique<Panel> ("panel.folders", Area::result, false);
        addAndMakeVisible (*folderPanel);
        folderPanel->setBounds (685, 408, 659, 416);
        folderPanel->setDesignOrigin (646, 380);
        button (soundsFolder, "btn.soundsFolder", { 662, 420, 180, 28 }, *folderPanel);
        button (exportFolder2, "btn.exportFolder", { 852, 420, 180, 28 }, *folderPanel);
        folderInfo = std::make_unique<CaptionLabel> ([] { return tr ("global.folderHint"); }, true, 12.0f, false);
        folderInfo->just = Justification::topLeft;
        folderPanel->place (*folderInfo, { 662, 464, 586, 50 });
        linkInfo = std::make_unique<CaptionLabel> ([this]
        {
            const int m = jlimit (0, 8, roundToInt (rawParam (processor, id::linkMode)));
            return tr (Linker::modeNames()[m]) + ": " + tr ("link.desc." + String (m));
        }, true, 12.0f, false);
        linkInfo->just = Justification::topLeft;
        folderPanel->place (*linkInfo, { 662, 540, 586, 150 });

        exportFolder->onClick = exportFolder2->onClick = [this] { processor.exportFolder().createDirectory(); processor.exportFolder().revealToUser(); };
        soundsFolder->onClick = [this] { processor.soundsFolder().createDirectory(); processor.soundsFolder().revealToUser(); };
    }

    void refresh()
    {
        for (auto* c : { recordInfo.get(), linkInfo.get(), folderInfo.get() }) c->repaint();
        record->setTextKey (processor.isRecording() ? "foot.stop" : "foot.record");
    }

    std::unique_ptr<HeadButton> exportResult, exportNote, exportMidi, record;
    DragPill& dragPill() { return drag; }

private:
    MixerProcessor& processor;
    UiState& ui;
    DragPill drag;
    std::unique_ptr<Panel> exportPanel, recordPanel, soundPanel, folderPanel;
    std::unique_ptr<HeadButton> exportFolder, exportFolder2, soundsFolder;
    std::unique_ptr<CaptionLabel> exportHint, recordInfo, qualityCaption, soundHint, folderInfo, linkInfo;
    std::unique_ptr<SlideSwitch> quality;
    std::unique_ptr<DigitDisplay> voices;
    std::unique_ptr<Knob> glide, declick, bend;
};

//==============================================================================
class MixerEditor::Content : public Component, private ChangeListener, private pb::i18n::Listener
{
public:
    explicit Content (MixerProcessor& p)
        : processor (p), session (sessionOf (p)), presets (presetsOf (p)), presetMenu (presets, *this),
          main (p, ui), effects (p, ui), matrix (p), global (p, ui), lcd (p, presets, session), dragPill (p)
    {
        ui.selectSource = [this] (int s) { selectSource (s); };
        ui.message = [this] (const String& t) { message (t); };
        ui.showBrowser = [this] (int s) { showBrowser (s); };
        ui.showTools = [this] (int s) { showTools (s); };
        ui.refreshAll = [this] { refresh(); };

        for (Component* page : { (Component*) &main, (Component*) &effects, (Component*) &matrix, (Component*) &global })
        {
            addChildComponent (page);
            page->setBounds (0, bodyY, logicalW, logicalH - bodyY - footH);
        }
        const char* tabKeys[] = { "tab.main", "tab.effects", "tab.matrix", "tab.global" };
        for (int i = 0; i < 4; ++i)
        {
            auto* t = tabs.add (new TabButton (tabKeys[i]));
            t->onClick = [this, i] { showPage (i); };
            addAndMakeVisible (t);
        }
        addAndMakeVisible (lcd);
        lcd.onMenu = [this] { presetMenu.show (PopupMenu::Options().withTargetComponent (&lcd).withMinimumWidth (lcd.getWidth()), {}, nullptr); };

        const char* listenKeys[] = { "listen.a", "listen.b", "seg.result" };
        const char* listenTips[] = { "tip.listenA", "tip.listenB", "tip.listenR" };
        const Area listenAreas[] = { Area::slotA, Area::slotB, Area::result };
        for (int s = 0; s < numStages; ++s)
        {
            auto* b = listen.add (new SegButton (tr (listenKeys[s]), lookFor (listenAreas[s], isDark()).acc()));
            pb::setTooltipKey (*b, listenTips[s]);
            b->onClick = [this, s] { processor.setListenStage (s); refresh(); };
            addAndMakeVisible (b);
        }
        for (int i = 0; i < 4; ++i)
        {
            auto* b = abButtons.add (new SegButton (i == 0 ? "A" : i == 1 ? "B" : ""));
            if (i == 2) b->symbol = "undo";
            if (i == 3) b->symbol = "redo";
            pb::setTooltipKey (*b, i < 2 ? "tip.ab" : i == 2 ? "tip.undo" : "tip.redo");
            b->onClick = [this, i]
            {
                if (i < 2) session.selectSlot (i);
                else if (i == 2) session.undo();
                else session.redo();
                refresh();
            };
            addAndMakeVisible (b);
        }
        power.setClickingTogglesState (true);
        powerAttachment = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (p.params, id::bypass, power);
        pb::setTooltipKey (power, "tip.power");
        addAndMakeVisible (power);

        // Fuß
        addAndMakeVisible (dragPill);
        noteButton = std::make_unique<FootButton> ([] { return tr ("foot.note"); });
        noteButton->onClick = [this] { noteMenu (noteButton.get()); };
        midiButton = std::make_unique<FootButton> ([] { return tr ("foot.midi"); });
        midiButton->onClick = [this] { midiExport(); };
        recordButton = std::make_unique<FootButton> ([this]
        {
            return processor.isRecording() ? tr ("foot.save", roundToInt (processor.recordedSeconds())) : tr ("foot.record");
        }, true);
        pb::setTooltipKey (*recordButton, "tip.record");
        recordButton->onClick = [this] { toggleRecord(); };
        for (auto* b : { (Button*) noteButton.get(), (Button*) midiButton.get(), (Button*) recordButton.get() })
            addAndMakeVisible (b);
        global.exportResult->onClick = [this] { String e; const auto f = processor.exportResult (e); if (f.existsAsFile()) f.revealToUser(); else message (e); };
        global.exportNote->onClick = [this] { noteMenu (global.exportNote.get()); };
        global.exportMidi->onClick = [this] { midiExport(); };
        global.record->onClick = [this] { toggleRecord(); };

        processor.addChangeListener (this);
        processor.fx.addChangeListener (this);
        ui.selectedSource = (int) ModSource::env1;
        main.selectSource (ui.selectedSource);

        int page = 0;
        const auto view = SystemStats::getEnvironmentVariable ("PB_MIXER_VIEW", {});   // Editor-Bilder der Reiter
        if (view == "effects") page = 1; else if (view == "matrix") page = 2; else if (view == "global") page = 3;
        if (view.startsWith ("lfo")) selectSource ((int) ModSource::lfo1);
        showPage (page);
        layoutHeader();
        refresh();
        noKeyboardFocus (*this);
    }

    ~Content() override
    {
        processor.removeChangeListener (this);
        processor.fx.removeChangeListener (this);
    }

    //--------------------------------------------------------------------------------------
    void paint (Graphics& g) override
    {
        const bool dark = isDark();
        const auto& P = Palette::get (dark);
        const auto& T = tokens (dark);
        g.fillAll (P.base);

        // Kopf
        const auto head = Rectangle<float> (0.0f, 0.0f, (float) logicalW, (float) headH);
        g.setGradientFill (ColourGradient (dark ? Colour (0xff1e2126) : Colours::white, 0.0f, 0.0f, dark ? Colour (0xff15171b) : Colour (0xffeef0f2), 0.0f, head.getBottom(), false));
        g.fillRect (head);
        g.setColour (dark ? Colours::white.withAlpha (0.05f) : Colours::white.withAlpha (0.8f));
        g.fillRect (0.0f, 0.0f, head.getWidth(), 1.0f);
        g.setColour (dark ? Colours::black : Colour (0xffc9cdd3));
        g.fillRect (0.0f, head.getBottom() - 1.0f, head.getWidth(), 1.0f);

        auto mark = Drawable::parseSVGPath ("M2.5 8.35C2.5 7.88 2.83 7.3 3.23 7.06L9.38 3.37C9.72 3.17 10.28 3.17 10.62 3.37L16.77 7.06C17.17 7.3 17.5 7.88 17.5 8.35V14.35C17.5 15.26 16.76 16 15.85 16H4.15C3.24 16 2.5 15.26 2.5 14.35ZM7 10.5C6.45 10.5 6 10.95 6 11.5C6 12.05 6.45 12.5 7 12.5H13C13.55 12.5 14 12.05 14 11.5C14 10.95 13.55 10.5 13 10.5ZM11 17.25V18.5C11 19.05 10.55 19.5 10 19.5C9.45 19.5 9 19.05 9 18.5V17.25ZM10 0.5C10.55 0.5 11 0.95 11 1.5V2.02L10.81 1.9C10.37 1.61 9.63 1.61 9.19 1.9L9 2.02V1.5C9 0.95 9.45 0.5 10 0.5Z");
        mark.applyTransform (AffineTransform::scale (22.0f / 20.0f).translated (16.0f, 13.0f));
        g.setColour (T.text);
        g.fillPath (mark);
        g.setFont (pro::font (17.0f, pro::Weight::bold, 0.32f));
        g.drawText ("MIXER", Rectangle<float> (48.0f, 9.0f, 160.0f, 20.0f), Justification::centredLeft, false);
        g.setFont (pro::font (8.5f, pro::Weight::bold, 0.2f));
        g.setColour (T.faint);
        g.drawText (pro::upper (tr ("wm.sub")), Rectangle<float> (48.0f, 29.0f, 170.0f, 11.0f), Justification::centredLeft, false);

        caption (g, tr ("caption.listen"), listenCaption.toFloat(), T.muted, Justification::centredRight, 10.5f);
        drawSegmentWell (g, segBounds (listen).toFloat(), P);
        drawSegmentWell (g, segBounds (abButtons).toFloat(), P);

        // MIDI-Lampe
        const auto mint = lookFor (Area::mod, dark).acc();
        const auto dot = Rectangle<float> (7.0f, 7.0f).withCentre ({ (float) midiArea.getX() + 3.5f, 24.0f });
        if (midiFlash > 0)
        {
            Path pth; pth.addEllipse (dot);
            DropShadow (mint, 6, {}).drawForPath (g, pth);
        }
        g.setColour (midiFlash > 0 ? mint : T.track);
        g.fillEllipse (dot);
        caption (g, "MIDI", midiArea.toFloat().withTrimmedLeft (13.0f), T.muted, Justification::centredLeft, 10.0f);

        // LED-Pegel 2 x 8
        const float lvl = jlimit (0.0f, 1.0f, (Decibels::gainToDecibels (shownPeak, -48.0f) + 48.0f) / 48.0f);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 8; ++i)
            {
                const bool on = (float) (7 - i) / 8.0f < lvl - (float) ch * 0.05f;
                g.setColour (on ? (i < 1 ? Colour (0xffff453a) : i < 3 ? Colour (0xffffd60a) : mint) : (dark ? Colour (0xff22262c) : Colour (0xffc9cdd3)));
                g.fillRoundedRectangle ((float) ledArea.getX() + (float) ch * 6.0f, (float) ledArea.getY() + (float) i * 4.0f, 4.0f, 3.0f, 1.0f);
            }

        // Fuß
        const auto foot = Rectangle<float> (0.0f, (float) (logicalH - footH), (float) logicalW, (float) footH);
        g.setColour (dark ? Colours::black.withAlpha (0.25f) : Colours::white.withAlpha (0.55f));
        g.fillRect (foot);
        g.setColour (T.line);
        g.fillRect (foot.withHeight (1.0f));
        const bool busy = processor.isRendering();
        const bool blink = (Time::getMillisecondCounter() / 250) % 2 == 0;
        const auto res = lookFor (Area::result, dark).acc();
        g.setColour (busy ? (blink ? res : res.withAlpha (0.3f)) : processor.isPlayable() ? mint : T.faint);
        g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre ({ 17.5f, foot.getCentreY() }));
        const auto bold = pro::font (12.0f, pro::Weight::bold);
        const auto word = footWord();
        g.setFont (bold);
        g.setColour (T.text);
        const float ww = pro::textWidth (bold, word) + 2.0f;
        g.drawText (word, Rectangle<float> (27.0f, foot.getY(), ww, foot.getHeight()), Justification::centredLeft, false);
        g.setFont (pro::font (12.0f));
        g.setColour (T.muted);
        g.drawText (footDescription(), Rectangle<float> (27.0f + ww + 6.0f, foot.getY(), (float) dragPill.getX() - ww - 50.0f, foot.getHeight()),
                    Justification::centredLeft, true);
        if (busy)
        {
            const float prog = processor.renderPhase() == MixerProcessor::RenderPhase::waiting ? 0.0f : processor.renderProgress();
            g.setColour (res);
            g.fillRect (0.0f, foot.getY(), (float) logicalW * prog, 2.0f);
        }
        g.setColour (T.line2);
        g.fillRect ((float) footMeter.getX() - 9.0f, foot.getCentreY() - 7.0f, 1.0f, 14.0f);
        const auto track = footMeter.toFloat();
        g.setColour (T.track);
        g.fillRoundedRectangle (track, 1.5f);
        g.setColour (res);
        g.fillRoundedRectangle (track.withWidth (track.getWidth() * lvl), 1.5f);
    }

    void resized() override { layoutHeader(); }

    //--------------------------------------------------------------------------------------
    void layoutHeader()
    {
        int x = 48 + roundToInt (jmax (pro::textWidth (pro::font (17.0f, pro::Weight::bold, 0.32f), "MIXER"),
                                       pro::textWidth (pro::font (8.5f, pro::Weight::bold, 0.2f), pro::upper (tr ("wm.sub"))))) + 18;
        for (auto* t : tabs)
        {
            const int w = t->preferredWidth();
            t->setBounds (x, 0, w, headH - 1);
            x += w + 2;
        }
        const int tabsEnd = x - 2;
        int right = logicalW - 12;
        power.setBounds (right - 36, 6, 36, 36);
        right -= 36 + 10;
        ledArea = { right - 10, 9, 10, 31 };
        right -= 10 + 12;
        right = layoutSeg (abButtons, right) - 12;
        const int midiW = 13 + roundToInt (pro::textWidth (pro::font (10.0f, pro::Weight::bold, 0.14f), "MIDI")) + 2;
        midiArea = { right - midiW, 14, midiW, 20 };
        right -= midiW + 12;
        right = layoutSeg (listen, right) - 10;
        const int capW = roundToInt (pro::textWidth (pro::font (10.5f, pro::Weight::bold, 0.14f), pro::upper (tr ("caption.listen")))) + 2;
        listenCaption = { right - capW, 14, capW, 20 };
        right -= capW + 12;
        const int avail = right - (tabsEnd + 12);
        const int lw = jlimit (160, 300, avail);
        lcd.setBounds (tabsEnd + 12 + jmax (0, (avail - lw) / 2), 7, lw, 34);

        // Fuß von rechts
        int fx = logicalW - 24;   // rechts unten liegt der Größengriff
        footMeter = { fx - 44, logicalH - footH / 2 - 1, 44, 3 };
        fx -= 44 + 18;
        for (auto* b : { recordButton.get(), midiButton.get(), noteButton.get() })
        {
            const int w = b->preferredWidth();
            b->setBounds (fx - w, logicalH - footH + 4, w, 22);
            fx -= w + 4;
        }
        const int dw = dragPill.preferredWidth();
        dragPill.setBounds (fx - 6 - dw, logicalH - footH + 4, dw, 22);
        if (browser != nullptr) browser->setBounds (getLocalBounds());
    }

    void refresh()
    {
        updating = true;
        for (int s = 0; s < numStages; ++s)
        {
            listen[s]->setToggleState (processor.listenStage() == s, dontSendNotification);
            listen[s]->setEnabled (processor.canListen (s));
        }
        abButtons[0]->setToggleState (session.activeSlot() == 0, dontSendNotification);
        abButtons[1]->setToggleState (session.activeSlot() == 1, dontSendNotification);
        abButtons[2]->setEnabled (session.canUndo());
        abButtons[3]->setEnabled (session.canRedo());
        recordButton->active = processor.isRecording();
        main.refresh();
        effects.refresh();
        matrix.refresh();
        global.refresh();
        const bool bypassed = rawParam (processor, id::bypass) > 0.5f;
        for (Component* page : { (Component*) &main, (Component*) &effects, (Component*) &matrix, (Component*) &global })
        {
            page->setAlpha (bypassed ? 0.4f : 1.0f);
            forEachPanel (*page, [bypassed] (Panel& panel) { panel.updateLook (bypassed); });
        }
        layoutHeader();
        updating = false;
        repaint();
    }

    void themeChanged()
    {
        const Area listenAreas[] = { Area::slotA, Area::slotB, Area::result };
        for (int s = 0; s < numStages; ++s) listen[s]->stripe = lookFor (listenAreas[s], isDark()).acc();
        refresh();
        for (auto* c : getChildren()) c->repaint();
        repaintAll (*this);
    }

    void tick()
    {
        shownPeak = jmax (processor.outputPeak.exchange (0.0f), shownPeak * 0.85f);
        repaint (ledArea.expanded (2));
        repaint (footMeter.expanded (2));
        const auto key = String ((int) processor.isRendering()) + "|" + String ((int) processor.isBActive()) + "|" + String ((int) processor.isRecording())
                       + String ((int) processor.recordedSeconds()) + "|" + String (processor.listenStage()) + "|" + String ((int) processor.isPlayable())
                       + "|" + String ((int) processor.hasSource (stageA)) + String ((int) processor.hasSource (stageB))
                       + "|" + String ((int) session.canUndo()) + String ((int) session.canRedo()) + String (session.activeSlot())
                       + "|" + String (rawParam (processor, id::bypass) > 0.5f ? 1 : 0) + "|" + String (roundToInt (rawParam (processor, id::linkMode)));
        if (key != lastKey) { lastKey = key; refresh(); }
        const auto notes = processor.noteCount();
        if (notes != lastNotes) { lastNotes = notes; midiFlash = 3; repaint (midiArea.expanded (4)); }
        else if (midiFlash > 0) { --midiFlash; repaint (midiArea.expanded (4)); }
        if (const auto v = processor.parameterVersion(); v != lastParamVersion)
        {
            lastParamVersion = v;
            main.refresh();
            matrix.refresh();
            global.refresh();
        }
        lcd.repaint();
        main.keyboard.repaint();
        repaint (0, logicalH - footH, logicalW, footH);
    }

    void dragChanged() { repaintAll (*this); }

private:
    static constexpr int headH = 48, footH = 30;

    static pro::Session& sessionOf (MixerProcessor& p)
    {
        if (p.uiSession == nullptr) p.uiSession = std::make_shared<pro::Session> (p);
        return *static_cast<pro::Session*> (p.uiSession.get());
    }
    static pb::PresetManager& presetsOf (MixerProcessor& p)
    {
        if (p.uiPresets == nullptr) p.uiPresets = std::make_shared<pb::PresetManager> (p.params, std::vector<pb::Preset> {}, "FH Mixer");
        return *static_cast<pb::PresetManager*> (p.uiPresets.get());
    }

    static void repaintAll (Component& c)
    {
        c.repaint();
        for (auto* child : c.getChildren()) repaintAll (*child);
    }

    int layoutSeg (OwnedArray<SegButton>& buttons, int right)
    {
        int w = 2;
        std::vector<int> widths;
        for (auto* b : buttons)
        {
            const int bw = b->symbol.isNotEmpty() || b->getButtonText().length() <= 1 ? 26
                         : roundToInt (pro::textWidth (pro::font (11.0f, pro::Weight::bold), b->getButtonText())) + 16;
            widths.push_back (bw);
            w += bw + 2;
        }
        int x = right - w + 2;
        for (int i = 0; i < buttons.size(); ++i)
        {
            buttons[i]->setBounds (x, 13, widths[(size_t) i], 22);
            x += widths[(size_t) i] + 2;
        }
        return right - w;
    }
    Rectangle<int> segBounds (const OwnedArray<SegButton>& buttons) const
    {
        Rectangle<int> r;
        for (auto* b : buttons) r = r.isEmpty() ? b->getBounds() : r.getUnion (b->getBounds());
        return r.expanded (2);
    }

    void showPage (int i)
    {
        page = i;
        for (int k = 0; k < tabs.size(); ++k) tabs[k]->setToggleState (k == i, dontSendNotification);
        main.setVisible (i == 0);
        effects.setVisible (i == 1);
        matrix.setVisible (i == 2);
        global.setVisible (i == 3);
        refresh();
    }

    void selectSource (int s)
    {
        ui.selectedSource = jlimit (0, (int) ModSource::count - 1, s);
        main.selectSource (ui.selectedSource);
    }

    void changeListenerCallback (ChangeBroadcaster*) override { refresh(); }

    void languageChanged() override
    {
        pb::applyLanguage (*this);
        const char* listenKeys[] = { "listen.a", "listen.b", "seg.result" };
        for (int s = 0; s < numStages; ++s) listen[s]->setButtonText (tr (listenKeys[s]));
        main.languageChanged();
        refresh();
        repaintAll (*this);
    }

    String footWord() const
    {
        if (processor.isRendering()) return tr ("foot.rendering");
        if (! processor.hasSource (stageA) && ! processor.hasSource (stageB)) return tr ("foot.empty");
        if (! processor.isPlayable()) return tr ("foot.notReady");
        if (processor.listenStage() != stageR) return tr ("foot.solo", processor.listenStage() == stageA ? "A" : "B");
        return tr ("foot.ready");
    }

    String footDescription() const
    {
        using P = MixerProcessor::RenderPhase;
        if (processor.isRendering())
        {
            String phaseKey = "status.editing";
            switch (processor.renderPhase())
            {
                case P::waiting:   phaseKey = "status.waiting"; break;
                case P::bakeA:     phaseKey = "status.bakeA"; break;
                case P::bakeB:     phaseKey = "status.bakeB"; break;
                case P::bakeR:     phaseKey = "status.bakeR"; break;
                case P::linking:   return tr ("status.linking", pro::upper (tr (Linker::modeNames()[roundToInt (rawParam (processor, id::linkMode))])));
                case P::preparing: phaseKey = "status.preparing"; break;
                case P::editing:
                case P::idle:      break;
            }
            return tr (phaseKey) + String::fromUTF8 ("  \xc2\xb7  ") + String (roundToInt (processor.renderProgress() * 100.0f)) + " %";
        }
        if (! processor.hasSource (stageA) && ! processor.hasSource (stageB)) return tr ("foot.emptyDesc");
        if (! processor.isPlayable()) return tr (processor.hasSource (stageA) ? "status.notPlayable" : "status.noA");
        if (processor.listenStage() != stageR)
            if (auto e = processor.edited (processor.listenStage()))
                return secondsText (e->sound.seconds());
        const auto dot = String::fromUTF8 (" \xc2\xb7 ");
        String t;
        if (processor.isBActive())
        {
            const int m = jlimit (0, 8, roundToInt (rawParam (processor, id::linkMode)));
            t << tr (Linker::modeNames()[m]) << dot;
        }
        else
            t << tr ("foot.onlyA") << dot;
        if (auto r = processor.edited (stageR))
            t << secondsText (r->sound.seconds()) << dot;
        if (auto smp = processor.playSample())
            t << tr ("foot.root", noteName (smp->rootNote));
        return t;
    }

    void message (const String& text) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::InfoIcon, "FH Mixer", text, "OK", this); }

    void toggleRecord()
    {
        if (processor.isRecording())
        {
            String e;
            const auto f = processor.saveRecording (e);
            if (f.existsAsFile()) f.revealToUser(); else message (e);
        }
        else processor.setRecording (true);
        refresh();
    }

    void showBrowser (int s)
    {
        const char* names[] = { "title.slotA", "title.slotB", "title.result" };
        browser = std::make_unique<PluginBrowser> (processor.catalog, tr ("browser.title", tr (names[s])),
                                                  [this, s] (const File& f) -> String
        {
            String err;
            return processor.loadEffect (s, f, err) ? String() : (err.isNotEmpty() ? err : tr ("browser.failed"));
        });
        SafePointer<Content> safe (this);
        browser->onClose = [safe] { MessageManager::callAsync ([safe] { if (safe != nullptr) { safe->browser.reset(); safe->refresh(); } }); };
        addAndMakeVisible (*browser);
        browser->setBounds (getLocalBounds());
        browser->grabKeyboardFocus();
    }

    void showTools (int s)
    {
        PopupMenu menuPopup;
        const auto names = SoundTools::toolNames();
        const bool has = s == stageR ? processor.edited (stageR) != nullptr : processor.hasSource (s);
        for (int i = 0; i < names.size(); ++i)
            menuPopup.addItem (i + 1, tr (names[i]), has);
        menuPopup.addItem (100, tr ("menu.undo"), processor.canUndo (s));
        menuPopup.addSeparator();
        PopupMenu fades;
        for (int v : { 0, 10, 50, 200, 1000 })
            fades.addItem (200 + v, tr ("menu.fadeIn", v), true, roundToInt (processor.stageSettings (s).fadeInMs) == v);
        fades.addSeparator();
        for (int v : { 0, 10, 50, 200, 1000 })
            fades.addItem (2000 + v, tr ("menu.fadeOut", v), true, roundToInt (processor.stageSettings (s).fadeOutMs) == v);
        menuPopup.addSubMenu (tr ("menu.fades"), fades);
        if (s != stageR)
        {
            PopupMenu levels;
            for (int v : { 0, -3, -6, -12 })
                levels.addItem (3000 + 100 + v, pro::fmt::db ((float) v), true, std::abs (rawParam (processor, id::stage (s, id::level)) - (float) v) < 0.05f);
            menuPopup.addSubMenu (tr ("menu.level"), levels);
            menuPopup.addItem (300, tr ("menu.invertSetting"), has, processor.stageSettings (s).invert);
            menuPopup.addItem (301, tr ("menu.removeFile"), has);
        }
        else
            menuPopup.addItem (302, tr ("menu.detectRoot"), has);
        menuPopup.showMenuAsync (PopupMenu::Options().withMousePosition(), [this, s] (int r)
        {
            if (r >= 1 && r <= 7) processor.applyTool (s, (SoundTools::Tool) (r - 1));
            else if (r == 100) processor.undo (s);
            else if (r >= 3000) setParam (processor, id::stage (s, id::level), (float) (r - 3100));
            else if (r >= 2000) setParam (processor, id::stage (s, id::fadeOut), (float) (r - 2000));
            else if (r >= 200) setParam (processor, id::stage (s, id::fadeIn), (float) (r - 200));
            else if (r == 300) setParam (processor, id::stage (s, id::invert), processor.stageSettings (s).invert ? 0.0f : 1.0f);
            else if (r == 301) processor.clearSource (s);
            else if (r == 302 && processor.detectRoot() < 0) message (tr ("msg.noRoot"));
        });
    }

    void noteMenu (Component* target)
    {
        PopupMenu notes;
        for (int n = 36; n <= 96; n += 12)
            notes.addItem (n, noteName (n));
        notes.showMenuAsync (PopupMenu::Options().withTargetComponent (target), [this] (int n)
        {
            if (n <= 0) return;
            String e;
            const auto f = processor.exportNote (n, 127, 2.0, e);
            if (f.existsAsFile()) f.revealToUser(); else message (e);
        });
    }

    void midiExport()
    {
        chooser = std::make_unique<FileChooser> (tr ("dlg.midiRender"), File(), "*.mid;*.midi");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
        {
            if (fc.getResult() == File()) return;
            String e;
            const auto f = processor.renderMidiFile (fc.getResult(), e);
            if (f.existsAsFile()) f.revealToUser(); else message (e);
        });
    }

    MixerProcessor& processor;
    UiState ui;
    pro::Session& session;
    pb::PresetManager& presets;
    pb::PresetMenu presetMenu;
    MainPage main;
    EffectsPage effects;
    MatrixPage matrix;
    GlobalPage global;
    OwnedArray<TabButton> tabs;
    PresetDisplay lcd;
    OwnedArray<SegButton> listen, abButtons;
    PowerButton power;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> powerAttachment;
    DragPill dragPill;
    std::unique_ptr<FootButton> noteButton, midiButton, recordButton;
    std::unique_ptr<PluginBrowser> browser;
    std::unique_ptr<FileChooser> chooser;
    Rectangle<int> listenCaption, midiArea, ledArea, footMeter;
    juce::uint32 lastNotes = 0, lastParamVersion = 0;
    int midiFlash = 0, page = 0;
    bool updating = false;
    float shownPeak = 0.0f;
    String lastKey;
};

//==============================================================================
MixerEditor::MixerEditor (MixerProcessor& p)
    : AudioProcessorEditor (p), processor (p)
{
    lookAndFeel = std::make_unique<ds::AluLookAndFeel>();
    lookAndFeel->setPluginColour (Colour (0xffff7a4d));
    setLookAndFeel (lookAndFeel.get());
    lookAndFeel->onThemeChanged = [this] { if (content != nullptr) content->themeChanged(); };

    content = std::make_unique<Content> (p);
    content->setBounds (0, 0, logicalW, logicalH);
    addAndMakeVisible (*content);
    content->sendLookAndFeelChange();
    ds::Theme::get().addChangeListener (this);

    // Tastendrücke gehen an den Host (FL: Computertastatur als MIDI-Keyboard), auch nach einem Klick ins Plugin
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);

    setResizable (true, true);
    setResizeLimits (roundToInt (logicalW * minFactor), roundToInt (logicalH * minFactor), roundToInt (logicalW * maxFactor), roundToInt (logicalH * maxFactor));
    if (auto* c = getConstrainer())
        c->setFixedAspectRatio ((double) logicalW / (double) logicalH);
    // gespeicherte Größe des Nutzers hat Vorrang, sonst passend zum Bildschirm unter der Maus
    float factor = 0.0f;
    if (const int saved = processor.editorWidth.load(); saved > 0)
        factor = jlimit (minFactor, maxFactor, (float) saved / (float) logicalW);
    else if (auto* d = Desktop::getInstance().getDisplays().getDisplayForPoint (Desktop::getMousePosition().toFloat()))
        factor = startFactor (d->userBounds.toNearestInt());
    else
        factor = startFactor ({});
    setSize (roundToInt ((float) logicalW * factor), roundToInt ((float) logicalH * factor));
    sizeRestored = true;
    startTimerHz (30);
}

MixerEditor::~MixerEditor()
{
    stopTimer();
    ds::Theme::get().removeChangeListener (this);
    content.reset();
    setLookAndFeel (nullptr);
}

void MixerEditor::resized()
{
    content->setTransform (AffineTransform::scale ((float) getWidth() / (float) logicalW));
    if (sizeRestored)
        processor.editorWidth.store (getWidth());   // vom Nutzer (oder Host) geändert: so wieder öffnen
}

float MixerEditor::startFactor (Rectangle<int> userArea)
{
    if (userArea.isEmpty())
        return 0.85f;
    const float f = jmin (0.72f * (float) userArea.getHeight() / (float) logicalH, 0.78f * (float) userArea.getWidth() / (float) logicalW);
    return jlimit (minFactor, 1.0f, f);
}

void MixerEditor::timerCallback()                                        { content->tick(); }
void MixerEditor::changeListenerCallback (ChangeBroadcaster*)            { content->themeChanged(); }
void MixerEditor::dragOperationStarted (const DragAndDropTarget::SourceDetails&) { content->dragChanged(); }
void MixerEditor::dragOperationEnded (const DragAndDropTarget::SourceDetails&)   { content->dragChanged(); }
