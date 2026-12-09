#include "MixerUi.h"
#include "DesignSystem.h"

using namespace juce;

namespace mixui
{
    using pb::tr;

    namespace
    {
        Point<float> polar (Point<float> c, float r, float deg)
        {
            const float a = degreesToRadians (deg);
            return { c.x + r * std::sin (a), c.y - r * std::cos (a) };
        }

        void strokeRound (Graphics& g, const Path& p, float w)
        {
            g.strokePath (p, PathStrokeType (w, PathStrokeType::curved, PathStrokeType::rounded));
        }

        void dashedRect (Graphics& g, Rectangle<float> r, float radius, Colour c)
        {
            Path p;
            p.addRoundedRectangle (r, radius);
            Path dashed;
            const float dashes[] = { 4.0f, 3.0f };
            PathStrokeType (1.5f).createDashedStroke (dashed, p, dashes, 2);
            g.setColour (c);
            g.fillPath (dashed);
        }

        const pro::Accent accents[] = {
            { Colour (0xffffb547), Colour (0xffa86a00), Colour (0xffa86a00) },   // Slot A
            { Colour (0xffc58bff), Colour (0xff7b45c2), Colour (0xff7b45c2) },   // Slot B
            { Colour (0xffff7a4d), Colour (0xffc8431b), Colour (0xffc8431b) },   // Result / Filter / Kanal
            { Colour (0xff4fe0b0), Colour (0xff0e8462), Colour (0xff0e8462) },   // Modulation
        };
    }

    //==============================================================================
    Colour Palette::area (Area a) const
    {
        switch (a)
        {
            case Area::slotA:   return slotA;
            case Area::slotB:   return slotB;
            case Area::mod:     return mod;
            case Area::result:
            case Area::neutral: break;
        }
        return result;
    }

    const Palette& Palette::get (bool dark)
    {
        static const Palette d = []
        {
            Palette p;
            p.dark = true;
            p.base = Colour (0xff121418); p.panel = Colour (0xff1a1d22); p.head = Colour (0xff20242a); p.screen = Colour (0xff0c0e11);
            p.slotA = Colour (0xffffb547); p.slotB = Colour (0xffc58bff); p.result = Colour (0xffff7a4d); p.mod = Colour (0xff4fe0b0);
            p.segBg = Colour (0xff0b0d10); p.segOn = Colour (0xff2c3038);
            p.cap0 = Colour (0xffe6e8eb); p.cap1 = Colour (0xffa9aeb5);
            p.rowBg = Colour (0xff22262c);
            return p;
        }();
        static const Palette l = []
        {
            Palette p;
            p.dark = false;
            p.base = Colour (0xffe6e8eb); p.panel = Colour (0xfff6f7f8); p.head = Colour (0xffeceef1); p.screen = Colour (0xff111419);
            p.slotA = Colour (0xffa86a00); p.slotB = Colour (0xff7b45c2); p.result = Colour (0xffc8431b); p.mod = Colour (0xff0e8462);
            p.segBg = Colour (0xffd3d6db); p.segOn = Colours::white;
            p.cap0 = Colours::white; p.cap1 = Colour (0xffc9cdd3);
            p.rowBg = Colours::white;
            return p;
        }();
        return dark ? d : l;
    }

    const pro::Tokens& tokens (bool dark)
    {
        // Mixer.dc.html renderVals(): Text, Linien und Kapseln weichen von den Tokens der Profi-Linie ab
        static const pro::Tokens d = []
        {
            auto t = pro::Tokens::get (true);
            t.text = Colour (0xffe9ebee); t.muted = Colour (0xffa3a9b2); t.faint = Colour (0xff7d838c);
            t.line = Colours::white.withAlpha (0.07f); t.line2 = Colours::white.withAlpha (0.13f);
            t.ctrl = Colour (0xff262a31); t.grid = Colours::white.withAlpha (0.05f);
            return t;
        }();
        static const pro::Tokens l = []
        {
            auto t = pro::Tokens::get (false);
            t.text = Colour (0xff15171b); t.muted = Colour (0xff4d535c); t.faint = Colour (0xff6a7079);
            t.line = Colours::black.withAlpha (0.08f); t.line2 = Colours::black.withAlpha (0.15f);
            t.ctrl = Colours::white; t.grid = Colours::black.withAlpha (0.06f);
            return t;
        }();
        return dark ? d : l;
    }

    pro::Look lookFor (Area a, bool dark, bool bypassed)
    {
        const auto& acc = accents[a == Area::neutral ? 2 : (int) a];
        auto look = pro::Look::make (dark, acc, bypassed);
        look.t = &tokens (dark);
        return look;
    }

    bool isDark() { return ds::isDark(); }

    ColourGradient loudnessGradient (float top, float bottom)
    {
        ColourGradient g (Colour (0xffff3b30), 0.0f, top, Colour (0xffff3b30), 0.0f, bottom, false);
        g.addColour (0.16, Colour (0xffff9f0a));
        g.addColour (0.30, Colour (0xffffd60a));
        g.addColour (0.42, Colour (0xff34c7b5));
        g.addColour (0.50, Colour (0xff4aa8ff));
        g.addColour (0.58, Colour (0xff34c7b5));
        g.addColour (0.70, Colour (0xffffd60a));
        g.addColour (0.84, Colour (0xffff9f0a));
        return g;
    }

    void drawScreen (Graphics& g, Rectangle<float> r, float radius, const Palette& p, const pro::Tokens& t)
    {
        g.setColour (p.screen);
        g.fillRoundedRectangle (r, radius);
        g.setColour (t.line2);
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
    }

    void drawInset (Graphics& g, Rectangle<float> r, float radius, Colour fill)
    {
        g.setColour (fill);
        g.fillRoundedRectangle (r, radius);
        // Innenschatten oben (inset 0 1 3 schwarz .6)
        Graphics::ScopedSaveState s (g);
        Path clip;
        clip.addRoundedRectangle (r, radius);
        g.reduceClipRegion (clip);
        g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.5f), 0.0f, r.getY(), Colours::transparentBlack, 0.0f, r.getY() + 4.0f, false));
        g.fillRect (r.withHeight (4.0f));
    }

    void drawCap (Graphics& g, Rectangle<float> r, float radius, const Palette& p, Colour stripe)
    {
        Path cap;
        cap.addRoundedRectangle (r, radius);
        DropShadow (Colours::black.withAlpha (0.45f), 3, { 0, 2 }).drawForPath (g, cap);
        g.setGradientFill (ColourGradient (p.cap0, 0.0f, r.getY(), p.cap1, 0.0f, r.getBottom(), false));
        g.fillPath (cap);
        if (! stripe.isTransparent())
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (cap);
            g.setColour (stripe);
            g.fillRect (r.withTop (r.getBottom() - 3.0f));
        }
        g.setColour (Colours::black.withAlpha (0.3f));
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
    }

    void drawSegmentWell (Graphics& g, Rectangle<float> r, const Palette& p)
    {
        drawInset (g, r, 6.0f, p.segBg);
    }

    String timeText (float seconds)
    {
        return seconds < 1.0f ? pro::fmt::ms (seconds * 1000.0f) : pro::fmt::seconds (seconds);
    }

    //==============================================================================
    // Panel

    Panel::Panel (const String& key, Area a, bool showSquare) : titleKey (key), area (a), square (showSquare)
    {
        updateLook (false);
    }

    void Panel::updateLook (bool bypassed)
    {
        look = lookFor (area, isDark(), bypassed);
        repaint();
    }

    void Panel::paint (Graphics& g)
    {
        const auto& p = Palette::get (look.dark);
        const auto& T = look.tokens();
        const auto r = getLocalBounds().toFloat();
        g.setColour (p.panel);
        g.fillRoundedRectangle (r, 8.0f);
        {
            Graphics::ScopedSaveState s (g);
            Path clip;
            clip.addRoundedRectangle (r, 8.0f);
            g.reduceClipRegion (clip);
            g.setColour (p.head);
            g.fillRect (r.withHeight ((float) headH));
            g.setColour (T.line);
            g.fillRect (r.withY ((float) headH - 1.0f).withHeight (1.0f));
        }
        g.setColour (T.line);
        g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);

        float x = 10.0f;
        if (square)
        {
            const auto col = look.acc();
            const bool on = isOn ? isOn() : true;
            const auto b = squareBounds();
            if (on)
            {
                Path sq;
                sq.addRoundedRectangle (b, 2.0f);
                DropShadow (col.withAlpha (0.9f), 6, {}).drawForPath (g, sq);
                g.setColour (col);
                g.fillRoundedRectangle (b, 2.0f);
            }
            g.setColour (col);
            g.drawRoundedRectangle (b.reduced (0.75f), 2.0f, 1.5f);
            x = b.getRight() + 7.0f;
        }
        const auto f = pro::font (11.0f, pro::Weight::bold, 0.16f);
        const auto title = pro::upper (tr (titleKey));
        g.setFont (f);
        g.setColour (square ? T.text : T.muted);
        g.drawText (title, Rectangle<float> (x, 0.0f, r.getWidth() - x, (float) headH - 1.0f), Justification::centredLeft, false);
        if (subKey.isNotEmpty())
        {
            g.setFont (pro::font (11.0f, pro::Weight::semiBold));
            g.setColour (T.faint);
            g.drawText (tr (subKey), Rectangle<float> (0.0f, 0.0f, r.getWidth() - 8.0f, (float) headH - 1.0f), Justification::centredRight, false);
        }
    }

    void Panel::mouseUp (const MouseEvent& e)
    {
        if (onSquareClick && square && squareBounds().expanded (5.0f).contains (e.position))
            onSquareClick();
    }

    void Panel::place (Component& c, Rectangle<int> body)
    {
        addAndMakeVisible (c);
        c.setBounds (toLocal (body));
    }

    //==============================================================================
    // ModTarget

    bool ModDropTarget::isInterestedInDragSource (const SourceDetails& d)
    {
        return modTarget >= 0 && d.description.toString().startsWith ("mod:");
    }

    void ModDropTarget::itemDropped (const SourceDetails& d)
    {
        hover = false;
        const int src = d.description.toString().fromFirstOccurrenceOf ("mod:", false, false).getIntValue();
        processor.addModulation ((mixer::ModSource) src, (mixer::ModTarget) modTarget, 0.5f);
        if (onAssigned) onAssigned (src);
        owner.repaint();
    }

    float ModDropTarget::ringAmount() const
    {
        if (modTarget < 0) return 0.0f;
        float ring = 0.0f;
        for (auto& [slot, mod] : processor.modulations())
            if (mod.target == modTarget)
            {
                if (mod.source == selected) return mod.amount;
                if (std::abs (mod.amount) > std::abs (ring)) ring = mod.amount;
            }
        return ring;
    }

    void ModDropTarget::paintDropHint (Graphics& g, Rectangle<float> r)
    {
        if (modTarget < 0) return;
        const auto mint = lookFor (Area::mod, isDark()).acc();
        if (hover)
        {
            g.setColour (mint);
            g.drawRoundedRectangle (r, 6.0f, 2.0f);
            return;
        }
        if (auto* c = DragAndDropContainer::findParentDragContainerFor (&owner))
            if (c->isDragAndDropActive() && c->getCurrentDragDescription().toString().startsWith ("mod:"))
                dashedRect (g, r, 6.0f, mint.withAlpha (0.8f));
    }

    void ModDropTarget::showMenu()
    {
        PopupMenu menu;
        const auto names = mixer::modSourceNames();
        int any = 0;
        for (auto& [slot, mod] : processor.modulations())
        {
            if (mod.target != modTarget) continue;
            ++any;
            PopupMenu sub;
            for (int v : { -100, -50, -25, 25, 50, 100 })
                sub.addItem (1000 + slot * 20 + (v + 100) / 25, String (v) + " %", true, roundToInt (mod.amount * 100.0f) == v);
            sub.addSeparator();
            sub.addItem (500 + slot, tr ("menu.remove"));
            menu.addSubMenu (tr (names[mod.source]) + "  " + String (roundToInt (mod.amount * 100.0f)) + " %", sub);
        }
        if (any == 0)
            menu.addItem (-1, tr ("menu.noMod"), false);
        Component::SafePointer<Component> safe (&owner);
        menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&owner), [this, safe] (int r)
        {
            if (safe == nullptr) return;
            if (r >= 1000) processor.setModulationAmount ((r - 1000) / 20, (float) (((r - 1000) % 20) * 25 - 100) / 100.0f);
            else if (r >= 500) processor.removeModulation (r - 500);
            owner.repaint();
        });
    }

    //==============================================================================
    // Knob

    const int Knob::noSelection = -1;

    // Drehregler 12 % größer als im Mockup (Nutzerwunsch); placeAt skaliert um den Mittelpunkt, Raster bleibt
    static int knobSize (int mockupSize) { return juce::roundToInt ((float) mockupSize * 1.12f); }

    Knob::Knob (MixerProcessor& p, const String& pid, int size, int target, const int& selectedSource)
        : pro::Knob (p.params, pid, knobSize (size)), ModDropTarget (p, target, *this, selectedSource), isTarget (target >= 0)
    {
        if (isTarget)
            setTooltipKey ("tip.modTarget");
    }

    Knob::Knob (MixerProcessor& p, const String& pid, int size)
        : pro::Knob (p.params, pid, knobSize (size)), ModDropTarget (p, -1, *this, noSelection), isTarget (false) {}

    void Knob::placeAt (Panel& panel, int x, int cy)
    {
        const int s = getKnobSize();
        const auto pref = preferredSize();
        panel.place (*this, { x - pref.x / 2, cy - (s + 12) / 2, pref.x, pref.y });
    }

    void Knob::paint (Graphics& g)
    {
        pro::Knob::paint (g);
        if (! isTarget) return;
        const float amount = ringAmount();
        if (std::abs (amount) < 0.001f) return;
        // Stärke der Modulation als Bogen in Mint außerhalb der Spur, ab dem aktuellen Wert
        const int s = getKnobSize();
        const float w = (float) s + 12.0f;
        const Point<float> c ((float) getWidth() * 0.5f, w * 0.5f);
        const float r = (float) s * 0.46f + 6.5f;
        const float a = -135.0f + 270.0f * jlimit (0.0f, 1.0f, ref().value01());
        const float to = jlimit (-135.0f, 135.0f, a + amount * 270.0f);
        const auto mint = lookFor (Area::mod, isDark()).acc();
        g.setColour (mint);
        strokeRound (g, pro::arc (c, r, jmin (a, to), jmax (a, to)), 2.0f);
    }

    void Knob::paintOverChildren (Graphics& g)
    {
        const float w = (float) getKnobSize() + 12.0f;
        paintDropHint (g, Rectangle<float> (w + 16.0f, (float) getHeight()).withCentre ({ (float) getWidth() * 0.5f, (float) getHeight() * 0.5f }).reduced (1.0f));
    }

    void Knob::mouseDown (const MouseEvent& e)
    {
        if (isTarget && e.mods.isPopupMenu())
        {
            showMenu();
            return;
        }
        pro::Knob::mouseDown (e);
    }

    //==============================================================================
    // VirtualKnob

    VirtualKnob::VirtualKnob (int s, const String& key) : size (knobSize (s)), captionKey (key) {}

    Point<int> VirtualKnob::preferredSize() const
    {
        const int w = size + 12;
        return { w + 64, (int) std::ceil ((float) w - 1.0f + pro::lineHeight (10.5f) + 1.0f + pro::lineHeight (12.0f)) };
    }

    void VirtualKnob::placeAt (Panel& panel, int x, int cy)
    {
        const auto pref = preferredSize();
        panel.place (*this, { x - pref.x / 2, cy - (size + 12) / 2, pref.x, pref.y });
    }

    void VirtualKnob::paint (Graphics& g)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const float w = (float) size + 12.0f;
        pro::Knob::drawKnob (g, Rectangle<float> (w, w).withCentre ({ (float) getWidth() * 0.5f, w * 0.5f }), size,
                             get01 ? get01() : 0.0f, false, dragging, hovered, look);
        float y = w - 1.0f;
        const auto full = (float) getWidth();
        pro::drawText (g, pro::upper (tr (captionKey)), { 0.0f, y, full, pro::lineHeight (10.5f) }, pro::font (10.5f, pro::Weight::bold, 0.13f), T.muted);
        y += pro::lineHeight (10.5f) + 1.0f;
        pro::drawText (g, text ? text() : String(), { 0.0f, y, full, pro::lineHeight (12.0f) }, pro::font (12.0f, pro::Weight::semiBold, 0.0f, true),
                       dragging ? look.accText() : T.text);
    }

    void VirtualKnob::mouseDown (const MouseEvent&)
    {
        if (! get01) return;
        start = get01();
        dragging = true;
        if (onBegin) onBegin();
        repaint();
    }

    void VirtualKnob::mouseDrag (const MouseEvent& e)
    {
        if (! dragging || ! set01) return;
        set01 (jlimit (0.0f, 1.0f, start + pro::interact::dragDelta ((float) -e.getDistanceFromDragStartY(), 1.0f / pro::interact::dragPerPixel, e.mods.isShiftDown())));
        repaint();
    }

    void VirtualKnob::mouseUp (const MouseEvent&)
    {
        if (dragging && onEnd) onEnd();
        dragging = false;
        repaint();
    }

    void VirtualKnob::mouseDoubleClick (const MouseEvent&)
    {
        if (! set01) return;
        if (onBegin) onBegin();
        set01 (default01);
        if (onEnd) onEnd();
        repaint();
    }

    //==============================================================================
    // Fader

    const int Fader::noSelection = -1;

    Fader::Fader (MixerProcessor& p, const String& pid, int t, int target, const int* selectedSource)
        : pro::Control (p.params, pid), ModDropTarget (p, target, *this, selectedSource != nullptr ? *selectedSource : noSelection),
          travel (t), isTarget (target >= 0)
    {
        setDragAxis (Axis::vertical, (float) travel);
        if (isTarget)
            setTooltipKey ("tip.modTarget");
    }

    Point<int> Fader::preferredSize() const
    {
        return { 56, (int) std::ceil (pro::lineHeight (9.5f) + 4.0f + (float) travel + 14.0f + 4.0f + pro::lineHeight (11.0f)) };
    }

    void Fader::placeAt (Panel& panel, int x, int top)
    {
        const auto pref = preferredSize();
        panel.place (*this, { x - pref.x / 2, top, pref.x, pref.y });
    }

    float Fader::boxTop() const { return showCaption ? pro::lineHeight (9.5f) + 4.0f : 0.0f; }

    bool Fader::hitsHandle (Point<float> p) const
    {
        const float x0 = (float) getWidth() * 0.5f - 15.0f;
        return p.x >= x0 - 4.0f && p.x <= x0 + 34.0f && p.y >= boxTop() - 4.0f && p.y <= boxTop() + (float) travel + 18.0f;
    }

    void Fader::paint (Graphics& g)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const auto& P = Palette::get (look.dark);
        const float w = (float) getWidth();
        const float bx = w * 0.5f - 15.0f, by = boxTop();
        const float hh = (float) travel;
        if (showCaption)
            pro::drawText (g, pro::upper (caption()), { 0.0f, 0.0f, w, pro::lineHeight (9.5f) }, pro::font (9.5f, pro::Weight::bold, 0.12f), T.muted);

        // Skala: 10 Abschnitte, links 0..6 und rechts 24..30
        g.setColour (T.faint.withMultipliedAlpha (0.7f));
        for (int i = 0; i <= 10; ++i)
        {
            const float y = by + 7.0f + hh * (float) i / 10.0f;
            if (i == 10 && y > by + 7.0f + hh - 0.5f) { g.fillRect (bx, y - 1.0f, 6.0f, 1.0f); g.fillRect (bx + 24.0f, y - 1.0f, 6.0f, 1.0f); continue; }
            g.fillRect (bx, y, 6.0f, 1.0f);
            g.fillRect (bx + 24.0f, y, 6.0f, 1.0f);
        }
        const float t = jlimit (0.0f, 1.0f, ref().value01());
        const float cy = hh - t * hh;
        const auto track = Rectangle<float> (bx + 13.0f, by + 7.0f, 4.0f, hh);
        drawInset (g, track, 2.0f, look.dark ? Colour (0xff07080a) : Colour (0xffb9bec5));
        g.setColour (look.acc());
        g.fillRoundedRectangle (track.withTop (by + 7.0f + cy), 2.0f);
        drawCap (g, { bx + 3.0f, by + cy, 24.0f, 14.0f }, 3.0f, P);
        // Mittelrille der Kappe
        g.setColour (Colours::black.withAlpha (0.35f));
        g.fillRect (bx + 7.0f, by + cy + 6.5f, 16.0f, 1.0f);

        const auto val = Rectangle<float> (0.0f, by + hh + 14.0f + 4.0f, w, pro::lineHeight (11.0f));
        pro::drawText (g, valueText(), val, pro::font (11.0f, pro::Weight::bold, 0.0f, true), isDragging() ? look.accText() : T.text);

        if (isTarget)
            if (const float amount = ringAmount(); std::abs (amount) > 0.001f)
            {
                // Modulation: Mint-Balken neben der Schiene vom Wert aus
                const auto mint = lookFor (Area::mod, look.dark).acc();
                const float y0 = by + 7.0f + cy, y1 = jlimit (by + 7.0f, by + 7.0f + hh, y0 - amount * hh);
                g.setColour (mint);
                g.fillRoundedRectangle (Rectangle<float> (bx + 19.5f, jmin (y0, y1), 2.0f, std::abs (y1 - y0)), 1.0f);
            }
    }

    void Fader::paintOverChildren (Graphics& g)
    {
        paintDropHint (g, getLocalBounds().toFloat().reduced (1.0f));
    }

    void Fader::mouseDown (const MouseEvent& e)
    {
        if (isTarget && e.mods.isPopupMenu())
        {
            showMenu();
            return;
        }
        pro::Control::mouseDown (e);
    }

    //==============================================================================
    // SlideSwitch

    SlideSwitch::SlideSwitch (AudioProcessorValueTreeState& s, const String& pid, int w, StringArray labelsOverride)
        : pro::Control (s, pid), width (w), labels (std::move (labelsOverride))
    {
    }

    int SlideSwitch::count() const
    {
        if (! labels.isEmpty()) return labels.size();
        return jmax (2, ref().numChoices());
    }

    int SlideSwitch::indexAt (float x) const
    {
        return jlimit (0, count() - 1, (int) (x / ((float) getWidth() / (float) count())));
    }

    void SlideSwitch::paint (Graphics& g)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const auto& P = Palette::get (look.dark);
        const int n = count();
        const float seg = (float) getWidth() / (float) n;
        const int cur = jlimit (0, n - 1, roundToInt (ref().plain()));
        drawInset (g, { 0.0f, 0.0f, (float) getWidth(), 16.0f }, 8.0f, look.dark ? Colour (0xff0b0d10) : Colour (0xffc9cdd3));
        drawCap (g, { (float) cur * seg + 2.0f, 1.0f, seg - 4.0f, 14.0f }, 7.0f, P, look.acc());
        const auto names = labels.isEmpty() ? ref().choices() : labels;
        const auto f = pro::font (10.0f, pro::Weight::bold, 0.06f);
        for (int i = 0; i < n; ++i)
            pro::drawText (g, tr (names[i]), { (float) i * seg, 20.0f, seg, pro::lineHeight (10.0f) }, f, i == cur ? T.text : T.faint);
    }

    void SlideSwitch::mouseDown (const MouseEvent& e)
    {
        down = true;
        ref().begin();
        ref().setPlain ((float) indexAt (e.position.x));
    }

    void SlideSwitch::mouseDrag (const MouseEvent& e)
    {
        if (down) ref().setPlain ((float) indexAt (e.position.x));
    }

    void SlideSwitch::mouseUp (const MouseEvent&)
    {
        if (down) ref().end();
        down = false;
    }

    //==============================================================================
    // Lever

    Lever::Lever (AudioProcessorValueTreeState& s, const String& pid, const String& key) : pro::Control (s, pid)
    {
        setCaptionKey (key);
    }

    void Lever::paint (Graphics& g)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const bool on = ref().plain() > 0.5f;
        const float x0 = (float) getWidth() * 0.5f - 13.0f;
        const auto body = Rectangle<float> (x0 + 3.0f, 8.0f, 20.0f, 24.0f);
        g.setColour (look.dark ? Colour (0xff24282e) : Colour (0xffe3e6ea));
        g.fillRoundedRectangle (body, 4.0f);
        g.setColour (look.dark ? Colours::black : Colour (0xff9aa0a8));
        g.drawRoundedRectangle (body.reduced (0.5f), 4.0f, 1.0f);
        const Point<float> nut (x0 + 13.0f, 20.0f);
        g.setColour (look.dark ? Colour (0xff9aa0a8) : Colour (0xff7a8088));
        g.fillEllipse (Rectangle<float> (10.0f, 10.0f).withCentre (nut));
        const float ty = on ? 6.0f : 34.0f;
        Path stem;
        stem.startNewSubPath (nut);
        stem.lineTo (nut.x, ty);
        g.setColour (look.dark ? Colour (0xffd9dce0) : Colour (0xff5a6068));
        strokeRound (g, stem, 3.5f);
        g.setColour (look.dark ? Colours::white : Colour (0xff2a2e34));
        g.fillEllipse (Rectangle<float> (8.0f, 8.0f).withCentre ({ nut.x, ty }));

        const auto led = Rectangle<float> (6.0f, 6.0f).withCentre ({ nut.x, 45.0f });
        const auto res = lookFor (Area::result, look.dark).acc();
        if (on)
        {
            Path p; p.addEllipse (led);
            DropShadow (res, 6, {}).drawForPath (g, p);
        }
        g.setColour (on ? res : (look.dark ? Colour (0xff2a2e34) : Colour (0xffc9cdd3)));
        g.fillEllipse (led);
        pro::drawText (g, pro::upper (caption()), { 0.0f, 50.0f, (float) getWidth(), pro::lineHeight (9.5f) },
                       pro::font (9.5f, pro::Weight::bold, 0.12f), T.muted);
    }

    void Lever::mouseUp (const MouseEvent& e)
    {
        if (! getLocalBounds().contains (e.getPosition())) return;
        ref().setOncePlain (ref().plain() > 0.5f ? 0.0f : 1.0f);
        if (onToggled) onToggled();
    }

    //==============================================================================
    // DigitDisplay

    DigitDisplay::DigitDisplay (AudioProcessorValueTreeState& s, const String& pid, int w, const String& key) : pro::Control (s, pid), width (w)
    {
        setCaptionKey (key);
        setDragAxis (Axis::vertical, 120.0f);
    }

    Rectangle<float> DigitDisplay::box() const
    {
        return { ((float) getWidth() - (float) width) * 0.5f, pro::lineHeight (9.5f) + 4.0f, (float) width, 28.0f };
    }

    void DigitDisplay::paint (Graphics& g)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const auto& P = Palette::get (look.dark);
        pro::drawText (g, pro::upper (caption()), { 0.0f, 0.0f, (float) getWidth(), pro::lineHeight (9.5f) },
                       pro::font (9.5f, pro::Weight::bold, 0.12f), T.muted);
        const auto b = box();
        g.setColour (P.screen);
        g.fillRoundedRectangle (b, 5.0f);
        {
            Graphics::ScopedSaveState s (g);
            g.reduceClipRegion (b.toNearestInt());
            g.setGradientFill (ColourGradient (Colours::black.withAlpha (0.7f), 0.0f, b.getY(), Colours::transparentBlack, 0.0f, b.getY() + 5.0f, false));
            g.fillRect (b.withHeight (5.0f));
        }
        g.setColour (T.line2);
        g.drawRoundedRectangle (b.reduced (0.5f), 5.0f, 1.0f);
        const auto arrowF = pro::font (11.0f, pro::Weight::bold);
        g.setFont (arrowF);
        g.setColour (screenMuted);
        g.drawText (String::fromUTF8 ("\xe2\x97\x82"), b.withWidth (16.0f).translated (4.0f, 0.0f), Justification::centred, false);
        g.drawText (String::fromUTF8 ("\xe2\x96\xb8"), b.withTrimmedLeft (b.getWidth() - 20.0f).withWidth (16.0f), Justification::centred, false);
        // Zahl leuchtend in der Bereichsfarbe (dunkle Variante, der Bildschirm ist immer dunkel)
        const auto c = look.accent.dark;
        const auto f = pro::font (17.0f, pro::Weight::bold, 0.06f, true);
        const auto text = valueText();
        // Schein (text-shadow 0 0 8): versetzte, schwache Kopien
        g.setFont (f);
        g.setColour (c.withAlpha (0.16f));
        for (auto d : { Point<float> (-1.5f, 0.0f), Point<float> (1.5f, 0.0f), Point<float> (0.0f, -1.5f), Point<float> (0.0f, 1.5f) })
            g.drawText (text, b.translated (d.x, d.y), Justification::centred, false);
        pro::drawText (g, text, b, f, c);
    }

    void DigitDisplay::step (int delta)
    {
        auto& r = ref();
        if (auto* p = r.get())
        {
            const auto& range = p->getNormalisableRange();
            const float stepSize = range.interval > 0.0f ? range.interval : 1.0f;
            r.setOncePlain (range.snapToLegalValue (jlimit (range.start, range.end, r.plain() + (float) delta * stepSize)));
        }
    }

    void DigitDisplay::mouseDown (const MouseEvent& e)
    {
        const auto b = box();
        if (b.contains (e.position) && e.position.x < b.getX() + 18.0f) { step (-1); return; }
        if (b.contains (e.position) && e.position.x > b.getRight() - 18.0f) { step (1); return; }
        pro::Control::mouseDown (e);
    }

    void DigitDisplay::mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w)
    {
        const float d = w.isReversed ? -w.deltaY : w.deltaY;
        if (std::abs (d) > 0.0f) step (d > 0.0f ? 1 : -1);
    }

    //==============================================================================
    // RotarySwitch

    RotarySwitch::RotarySwitch (AudioProcessorValueTreeState& s, const String& pid, StringArray shortLabels)
        : pro::Control (s, pid), labels (std::move (shortLabels))
    {
    }

    void RotarySwitch::placeCentre (Panel& panel, int cx, int cy)
    {
        const auto pref = preferredSize();
        panel.place (*this, { cx - pref.x / 2, cy - pref.y / 2, pref.x, pref.y });
    }

    Point<float> RotarySwitch::labelPos (int i) const
    {
        return polar (centre(), 37.0f, -135.0f + 45.0f * (float) i);
    }

    void RotarySwitch::paint (Graphics& g)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const int n = labels.size();
        const int cur = jlimit (0, n - 1, roundToInt (ref().plain()));
        pro::Knob::drawKnob (g, Rectangle<float> (44.0f, 44.0f).withCentre (centre()), knobSize (28), (float) cur / (float) jmax (1, n - 1),
                             false, turning, isHovered(), look);
        const auto f = pro::font (9.0f, pro::Weight::bold);
        for (int i = 0; i < n; ++i)
        {
            const auto p = labelPos (i);
            const float w = pro::textWidth (f, labels[i]) + 2.0f;
            pro::drawText (g, labels[i], Rectangle<float> (w, 12.0f).withCentre ({ p.x, p.y }), f, i == cur ? T.text : T.faint);
        }
    }

    void RotarySwitch::select (int i)
    {
        ref().setPlain ((float) jlimit (0, labels.size() - 1, i));
    }

    void RotarySwitch::mouseDown (const MouseEvent& e)
    {
        for (int i = 0; i < labels.size(); ++i)
            if (e.position.getDistanceFrom (labelPos (i)) < 11.0f)
            {
                ref().begin();
                select (i);
                ref().end();
                return;
            }
        turning = true;
        startY = e.position.y;
        startIndex = roundToInt (ref().plain());
        ref().begin();
        repaint();
    }

    void RotarySwitch::mouseDrag (const MouseEvent& e)
    {
        if (turning)
            select (startIndex + (int) std::round ((startY - e.position.y) / 18.0f));
    }

    void RotarySwitch::mouseUp (const MouseEvent&)
    {
        if (turning) ref().end();
        turning = false;
        repaint();
    }

    void RotarySwitch::mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w)
    {
        const float d = w.isReversed ? -w.deltaY : w.deltaY;
        if (std::abs (d) > 0.0f)
        {
            ref().begin();
            select (roundToInt (ref().plain()) + (d > 0.0f ? 1 : -1));
            ref().end();
        }
    }

    //==============================================================================
    // Tag

    Tag::Tag (AudioProcessorValueTreeState& s, const String& pid, const String& key) : state (s), ref (s, pid), textKey (key)
    {
        shown = ref.plain() > 0.5f;
        startTimerHz (10);
    }

    void Tag::setParameter (const String& pid)
    {
        ref = pro::ParamRef (state, pid);
        shown = ref.plain() > 0.5f;
        repaint();
    }

    int Tag::preferredWidth() const
    {
        return roundToInt (pro::textWidth (pro::font (10.0f, pro::Weight::bold, 0.12f), pro::upper (tr (textKey)))) + 20 + 12 + 2;
    }

    void Tag::paint (Graphics& g)
    {
        const auto look = lookFor (Area::result, isDark());
        const auto& T = look.tokens();
        const bool on = ref.plain() > 0.5f;
        const auto r = getLocalBounds().toFloat().reduced (1.0f);
        const auto acc = look.acc();
        if (on)
        {
            g.setColour (acc.withAlpha (look.dark ? 0.16f : 0.12f));
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        }
        g.setColour (on ? acc : T.line2);
        g.drawRoundedRectangle (r, r.getHeight() * 0.5f, 1.0f);
        const auto dot = Rectangle<float> (6.0f, 6.0f).withCentre ({ 13.0f, r.getCentreY() });
        if (on)
        {
            Path p; p.addEllipse (dot);
            DropShadow (acc, 4, {}).drawForPath (g, p);
            g.setColour (acc);
            g.fillEllipse (dot);
        }
        else
        {
            g.setColour (T.faint);
            g.drawEllipse (dot.reduced (0.75f), 1.5f);
        }
        const auto f = pro::font (10.0f, pro::Weight::bold, 0.12f);
        g.setFont (f);
        g.setColour (on ? T.text : T.muted);
        g.drawText (pro::upper (tr (textKey)), r.withTrimmedLeft (22.0f), Justification::centredLeft, false);
    }

    void Tag::mouseUp (const MouseEvent& e)
    {
        if (getLocalBounds().contains (e.getPosition()))
            ref.setOncePlain (ref.plain() > 0.5f ? 0.0f : 1.0f);
        shown = ref.plain() > 0.5f;
        repaint();
    }

    //==============================================================================
    // HeadButton

    HeadButton::HeadButton (const String& key, float px, bool upperCase) : Button (key), textKey (key), fontPx (px), caps (upperCase) {}

    void HeadButton::paintButton (Graphics& g, bool over, bool down)
    {
        const auto& look = pro::lookOf (*this);
        const auto& T = look.tokens();
        const bool on = getToggleState() || accented;
        const auto col = look.acc();
        const auto r = getLocalBounds().toFloat().reduced (1.0f);   // 1 px Luft: Rand bleibt auch bei krummen Bildschirm-Faktoren im Clip
        g.setColour (on ? col.withAlpha (look.dark ? 0.18f : 0.12f) : (caps ? T.ctrl : Colours::transparentBlack));
        g.fillRoundedRectangle (r, 4.5f);
        if (over || down)
        {
            g.setColour (look.dark ? Colours::white.withAlpha (down ? 0.10f : 0.05f) : Colours::black.withAlpha (down ? 0.08f : 0.04f));
            g.fillRoundedRectangle (r, 4.5f);
        }
        g.setColour (on ? col : T.line2);
        g.drawRoundedRectangle (r, 4.5f, 1.0f);
        const auto f = pro::font (fontPx, pro::Weight::bold, caps ? 0.08f : 0.0f);
        const auto text = caps ? pro::upper (tr (textKey)) : tr (textKey);
        pro::drawText (g, text, r.reduced (3.0f, 0.0f), f, (on || caps) ? T.text : T.muted);
    }

    //==============================================================================
    // SegButton

    SegButton::SegButton (const String& text, Colour s) : Button (text), stripe (s) {}

    void SegButton::paintButton (Graphics& g, bool over, bool)
    {
        const bool dark = isDark();
        const auto& P = Palette::get (dark);
        const auto& T = tokens (dark);
        const bool on = getToggleState();
        const auto r = getLocalBounds().toFloat().reduced (1.0f);
        if (on)
        {
            Path p;
            p.addRoundedRectangle (r, 4.0f);
            DropShadow (Colours::black.withAlpha (0.4f), 2, { 0, 1 }).drawForPath (g, p);
            g.setColour (P.segOn);
            g.fillPath (p);
            if (! stripe.isTransparent())
            {
                Graphics::ScopedSaveState s (g);
                g.reduceClipRegion (p);
                g.setColour (stripe);
                g.fillRect (r.withTop (r.getBottom() - 2.0f));
            }
        }
        else if (over && isEnabled())
        {
            g.setColour (dark ? Colours::white.withAlpha (0.05f) : Colours::black.withAlpha (0.05f));
            g.fillRoundedRectangle (r, 4.0f);
        }
        const auto c = (on ? T.text : T.muted).withMultipliedAlpha (isEnabled() ? 1.0f : 0.45f);
        if (symbol.isNotEmpty())
        {
            // Undo/Redo-Pfeil
            const auto b = r.withSizeKeepingCentre (12.0f, 10.0f);
            Path p;
            const bool redo = symbol == "redo";
            const float x0 = redo ? b.getX() + 1.0f : b.getRight() - 1.0f, x1 = redo ? b.getRight() - 1.0f : b.getX() + 1.0f;
            p.startNewSubPath (x0, b.getBottom());
            p.cubicTo (x0, b.getY() + 1.0f, (x0 + x1) * 0.5f, b.getY() + 1.0f, x1, b.getY() + 4.0f);
            g.setColour (c);
            strokeRound (g, p, 1.6f);
            Path head;
            head.addTriangle (x1, b.getY() + 1.0f, x1, b.getY() + 7.0f, x1 + (redo ? -5.0f : 5.0f), b.getY() + 4.5f);
            head.applyTransform (AffineTransform::rotation (redo ? 0.5f : -0.5f, x1, b.getY() + 4.0f));
            g.fillPath (head);
            return;
        }
        pro::drawText (g, getButtonText(), r, pro::font (11.0f, pro::Weight::bold), c);
    }
}
