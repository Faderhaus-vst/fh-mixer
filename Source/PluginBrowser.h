#pragma once

#include "PluginCatalog.h"
#include "AluLookAndFeel.h"

/** Dialog „Plugin laden“ als Overlay im Editor (Alu): Suche, Liste (PB-Plugins oben, Sterne), Datei wählen.
    Die Liste kommt aus dem Katalog von FH Split (Scan der Faderhaus-App + VST3-Ordner). Ob ein Plugin ein Instrument
    oder ein Effekt ist, weiß man erst beim Laden - eine falsche Wahl meldet der Dialog und bleibt offen. */
class PluginBrowser : public juce::Component,
                      private juce::ListBoxModel,
                      private juce::TextEditor::Listener
{
public:
    /** onChosen: Datei laden; liefert Fehlertext (leer = geladen, Dialog schließt). */
    PluginBrowser (PluginCatalog&, const juce::String& title, std::function<juce::String (const juce::File&)> onChosen);
    ~PluginBrowser() override;

    std::function<void()> onClose;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void returnKeyPressed (int row) override;
    void textEditorTextChanged (juce::TextEditor&) override;

    void refilter();
    void choose (const juce::File&);
    juce::Rectangle<int> panelBounds() const;

    PluginCatalog& catalog;
    juce::String title;
    std::function<juce::String (const juce::File&)> chosen;
    std::vector<size_t> visible;      // Indizes in catalog.entries()
    bool onlyStars = false;

    juce::TextEditor search;
    juce::ListBox list { "Plugins", this };
    juce::TextButton loadButton, fileButton, cancelButton;   // Texte über Schlüssel im Konstruktor
    juce::ToggleButton starsToggle;
    juce::Label message, note;
    std::unique_ptr<juce::FileChooser> chooser;
};
