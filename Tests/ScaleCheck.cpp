// Prüft den Editor von FH Mixer bei mehreren Fenstergrößen und Bildschirmskalierungen (Windows 100/125/150 %):
// jede Komponente in einem Panelkopf und in der oberen Kopfleiste liegt vollständig darin, mit mindestens 3 px
// Abstand oben und unten (in Bildschirmpixeln). Dazu in Englisch und Deutsch: Regler, Beschriftungen und Werte
// überschneiden sich in keinem Panel und bleiben mindestens 4 px vom Panelrand weg.
//
//   PbMixerScaleCheck.exe                                      Prüfung (ctest)
//   PbMixerScaleCheck.exe shot <bild.png> <faktor> <skala> [light|dark]   Bild bei Größe 1280*faktor, Skala 1/1.25/1.5

#include <juce_audio_processors/juce_audio_processors.h>
#include "DesignSystem.h"
#include "MixerUi.h"
#include "MixerEditor.h"

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

using namespace juce;
namespace pro = pb::pro;

namespace
{
    constexpr float minGap = 3.0f;
    constexpr int topHeadH = 48;   // obere Kopfleiste des Editors (logisch)

    Rectangle<float> device (Component& root, Component& c, Rectangle<float> local, float displayScale)
    {
        return root.getLocalArea (&c, local) * displayScale;
    }

    String describe (Component& c)
    {
        auto name = String (typeid (c).name()).fromLastOccurrenceOf (":", false, false);
        if (auto* b = dynamic_cast<Button*> (&c)) name << " \"" << b->getButtonText() << "\"";
        return name;
    }

    int checkBand (Component& root, Component& owner, Component& child, float bandTop, float bandBottom, float ds,
                   float scale, const String& where)
    {
        const auto band = device (root, owner, { 0.0f, bandTop, (float) owner.getWidth(), bandBottom - bandTop }, ds);
        const auto r = device (root, child, child.getLocalBounds().toFloat(), ds);
        const float top = r.getY() - band.getY(), bottom = band.getBottom() - r.getBottom();
        // unter 0,75 (kleinstes Fenster ohne Windows-Skalierung) zählt der Abstand in Design-Pixeln
        const float need = scale >= 0.75f ? minGap : minGap * scale;
        if (top + 0.01f >= need && bottom + 0.01f >= need)
            return 0;
        std::printf ("  FEHLER %s: %s  oben %.2f px, unten %.2f px (mind. %.2f)\n", where.toRawUTF8(),
                     describe (child).toRawUTF8(), top, bottom, need);
        return 1;
    }

    /** Tatsächlich bemalte Fläche einer Komponente (Regler: Ring und breitester Text statt der breiten Komponente). */
    Rectangle<int> ink (Component& c)
    {
        const auto b = c.getBounds();
        const auto narrow = [&b] (float w) { const int iw = jmin (b.getWidth(), (int) std::ceil (w) + 2); return b.withSizeKeepingCentre (iw, b.getHeight()); };
        if (auto* k = dynamic_cast<pro::Knob*> (&c))
        {
            const bool big = k->getKnobSize() >= 70;
            const float tw = jmax (pro::textWidth (pro::font (big ? 11.5f : 10.5f, pro::Weight::bold, 0.13f), pro::upper (k->caption())),
                                   pro::textWidth (pro::font (big ? 13.0f : 12.0f, pro::Weight::semiBold, 0.0f, true), k->valueText()));
            return narrow (jmax ((float) k->getKnobSize() + 12.0f, tw));
        }
        if (auto* v = dynamic_cast<mixui::VirtualKnob*> (&c))
        {
            const int size = v->preferredSize().x - 64 - 12;
            const float tw = jmax (pro::textWidth (pro::font (10.5f, pro::Weight::bold, 0.13f), pro::upper (v->caption())),
                                   pro::textWidth (pro::font (12.0f, pro::Weight::semiBold, 0.0f, true), v->text ? v->text() : String()));
            return narrow (jmax ((float) size + 12.0f, tw));
        }
        return b;
    }

    int checkPanelContent (mixui::Panel& panel, const String& lang)
    {
        int fails = 0;
        std::vector<Component*> items;
        for (auto* ch : panel.getChildren())
            if (ch->isVisible() && ! (ch->getY() < mixui::Panel::headH && ch->getHeight() < mixui::Panel::headH))
                items.push_back (ch);
        const auto inner = Rectangle<int> (4, mixui::Panel::headH, panel.getWidth() - 8, panel.getHeight() - mixui::Panel::headH - 4);
        for (size_t i = 0; i < items.size(); ++i)
        {
            const auto a = ink (*items[i]);
            if (! inner.contains (a))
            {
                ++fails;
                std::printf ("  FEHLER %s Rand: %s in Panel %d x %d bei %d,%d %d x %d\n", lang.toRawUTF8(), describe (*items[i]).toRawUTF8(),
                             panel.getWidth(), panel.getHeight(), a.getX(), a.getY(), a.getWidth(), a.getHeight());
            }
            for (size_t j = i + 1; j < items.size(); ++j)
            {
                const auto b = ink (*items[j]);
                if (a.intersects (b) && items[i]->getBounds() != items[j]->getBounds())   // gleiche Fläche = Überlagerung (Hinweis über der Tastatur)
                {
                    ++fails;
                    std::printf ("  FEHLER %s Ueberlappung, Panel bei %d,%d: %s (%d,%d %dx%d) mit %s (%d,%d %dx%d)\n", lang.toRawUTF8(),
                                 panel.getX(), panel.getY(), describe (*items[i]).toRawUTF8(), a.getX(), a.getY(), a.getWidth(), a.getHeight(),
                                 describe (*items[j]).toRawUTF8(), b.getX(), b.getY(), b.getWidth(), b.getHeight());
                }
            }
        }
        return fails;
    }

    int checkContent (Component& c, const String& lang, int& panels)
    {
        int fails = 0;
        if (auto* panel = dynamic_cast<mixui::Panel*> (&c)) { ++panels; fails += checkPanelContent (*panel, lang); }
        for (auto* ch : c.getChildren())
            fails += checkContent (*ch, lang, panels);
        return fails;
    }

    int checkTree (Component& root, Component& c, float ds, float scale, int& checked)
    {
        int fails = 0;
        if (auto* panel = dynamic_cast<mixui::Panel*> (&c))
        {
            for (auto* ch : panel->getChildren())
            {
                if (ch->getY() < mixui::Panel::headH && ch->getHeight() < mixui::Panel::headH)
                {
                    ++checked;
                    fails += checkBand (root, *panel, *ch, 0.0f, (float) mixui::Panel::headH - 1.0f, ds, scale, "Panelkopf");
                }
            }
        }
        for (auto* ch : c.getChildren())
            fails += checkTree (root, *ch, ds, scale, checked);
        return fails;
    }

    int checkEditor (AudioProcessorEditor& editor, float ds, float scale)
    {
        int checked = 0, fails = 0;
        Component* content = nullptr;
        for (auto* ch : editor.getChildren())
            if (dynamic_cast<TooltipWindow*> (ch) == nullptr) { content = ch; break; }
        if (content == nullptr) { std::printf ("  FEHLER: kein Inhalt\n"); return 1; }
        // obere Kopfleiste: alles außer den Reitern (die füllen die Leiste absichtlich bis zur Linie)
        for (auto* ch : content->getChildren())
            if (ch->getY() < topHeadH && ch->getHeight() < topHeadH - 8)
            {
                ++checked;
                fails += checkBand (editor, *content, *ch, 0.0f, (float) topHeadH - 1.0f, ds, scale, "Kopfleiste");
            }
        fails += checkTree (editor, *content, ds, scale, checked);
        std::printf ("  %d Komponenten geprüft, %d Fehler\n", checked, fails);
        return checked > 0 ? fails : 1;
    }

    void setFactor (AudioProcessorEditor& editor, float factor)
    {
        editor.setSize (roundToInt (MixerEditor::logicalW * factor), roundToInt (MixerEditor::logicalH * factor));
    }
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI gui;

    const bool shot = argc >= 5 && String (argv[1]) == "shot";
   #if DS_HAS_RUNTIME
    if (shot && argc > 5)
        ds::Theme::get().setMode (ds::Theme::modeFromString (argv[5]));
   #endif

    std::unique_ptr<AudioProcessor> processor (createPluginFilter());
    processor->setPlayConfigDetails (0, 2, 48000.0, 512);
    processor->prepareToPlay (48000.0, 512);
    std::unique_ptr<AudioProcessorEditor> editor (processor->createEditorAndMakeActive());
    if (editor == nullptr)
        return 1;

    int fails = 0;
    if (shot)
    {
        // "start" = Startgröße auf einem 1080p-Bildschirm mit Taskleiste (nutzbar 1920 x 1040)
        const float factor = String (argv[3]) == "start" ? MixerEditor::startFactor ({ 0, 0, 1920, 1040 }) : String (argv[3]).getFloatValue();
        const float ds = String (argv[4]).getFloatValue();
        setFactor (*editor, factor);
        const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, ds);
        const File target (File::getCurrentWorkingDirectory().getChildFile (String::fromUTF8 (argv[2])));
        target.deleteFile();
        FileOutputStream out (target);
        PNGImageFormat().writeImageToStream (image, out);
        std::printf ("%s: %dx%d\n", target.getFullPathName().toRawUTF8(), image.getWidth(), image.getHeight());
    }
    else
    {
        // Startgröße: 1080p etwa 0,85, nie über 1,0, kleine Bildschirme nicht unter die Mindestgröße
        const float start1080 = MixerEditor::startFactor ({ 0, 0, 1920, 1040 });
        const float start4k = MixerEditor::startFactor ({ 0, 0, 3840, 2100 });
        const float startSmall = MixerEditor::startFactor ({ 0, 0, 1366, 728 });
        std::printf ("Startfaktor: 1080p %.3f (%d x %d), 4K %.3f, 1366x768 %.3f\n", start1080,
                     roundToInt (MixerEditor::logicalW * start1080), roundToInt (MixerEditor::logicalH * start1080), start4k, startSmall);
        if (start1080 < 0.8f || start1080 > 0.9f || start4k > 1.0f || startSmall < MixerEditor::minFactor)
        {
            std::printf ("  FEHLER: Startfaktor außerhalb der Grenzen\n");
            ++fails;
        }
        for (float factor : { 0.6f, 0.8f, start1080, 1.0f, 1.1f, 1.25f, 1.5f, 2.0f })
            for (float ds : { 1.0f, 1.25f, 1.5f })
            {
                setFactor (*editor, factor);
                std::printf ("Faktor %.2f, Skalierung %.0f %% (%d x %d):\n", factor, ds * 100.0f, editor->getWidth(), editor->getHeight());
                fails += checkEditor (*editor, ds, factor * ds);
            }
        // Überlappungen: Geometrie hängt nicht vom Faktor ab, die Textbreite von der Sprache
        setFactor (*editor, 1.0f);
        for (auto lang : { pb::Language::english, pb::Language::german })
        {
            pb::i18n::setLanguage (lang, false);
            int panels = 0;
            const auto code = pb::i18n::code (lang);
            const int f = checkContent (*editor, code, panels);
            std::printf ("Panelinhalt %s: %d Panels geprüft, %d Fehler\n", code.toRawUTF8(), panels, f);
            fails += f;
        }
        std::printf (fails == 0 ? "Alle Köpfe und Panels sauber.\n" : "%d Fehler.\n", fails);
    }

    processor->editorBeingDeleted (editor.get());
    editor = nullptr;
    processor->releaseResources();
    processor = nullptr;
    return fails == 0 ? 0 : 1;
}
