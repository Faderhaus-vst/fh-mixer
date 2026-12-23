#include "PluginBrowser.h"
#include "PbI18n.h"

using namespace juce;

namespace
{
    constexpr int panelW = 560, panelH = 560, rowH = 26;
}

PluginBrowser::PluginBrowser (PluginCatalog& c, const String& t, std::function<String (const File&)> onChosen)
    : catalog (c), title (t), chosen (std::move (onChosen))
{
    setWantsKeyboardFocus (true);   // nur solange der Dialog offen ist (Suche, Esc); der Editor selbst nimmt keinen Fokus
    pb::setTextKey (loadButton, "browser.load");
    pb::setTextKey (fileButton, "browser.file");
    pb::setTextKey (cancelButton, "browser.cancel");
    pb::setTextKey (starsToggle, "browser.stars");

    search.setTextToShowWhenEmpty (pb::tr ("browser.search"), Colours::grey);
    search.addListener (this);
    addAndMakeVisible (search);

    list.setRowHeight (rowH);
    list.setOutlineThickness (0);
    addAndMakeVisible (list);

    starsToggle.onClick = [this] { onlyStars = starsToggle.getToggleState(); refilter(); };
    addAndMakeVisible (starsToggle);

    loadButton.onClick = [this]
    {
        const int row = list.getSelectedRow();
        if (isPositiveAndBelow (row, (int) visible.size()))
            choose (catalog.entries()[visible[(size_t) row]].file);
    };
    fileButton.onClick = [this]
    {
        chooser = std::make_unique<FileChooser> (title, File(), catalog.canHostVst2() ? (SystemStats::getOperatingSystemType() == SystemStats::Linux ? "*.vst3;*.so" : "*.vst3;*.dll") : "*.vst3");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectDirectories,
                              [this] (const FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f != File())
                                      choose (f);
                              });
    };
    cancelButton.onClick = [this] { if (onClose) onClose(); };
    for (auto* b : { &loadButton, &fileButton, &cancelButton })
        addAndMakeVisible (*b);

    message.setJustificationType (Justification::topLeft);
    ds::setTextRole (message, ds::TextRole::negative, 13.0f);
    addAndMakeVisible (message);

    note.setText (PluginCatalog::flStudioNote(), dontSendNotification);
    note.setJustificationType (Justification::topLeft);
    note.setMinimumHorizontalScale (1.0f);
    ds::setTextRole (note, ds::TextRole::subdued, 12.0f);
    addAndMakeVisible (note);

    refilter();
}

PluginBrowser::~PluginBrowser()
{
    search.removeListener (this);
}

Rectangle<int> PluginBrowser::panelBounds() const
{
    return getLocalBounds().withSizeKeepingCentre (jmin (panelW, getWidth() - 32), jmin (panelH, getHeight() - 32));
}

void PluginBrowser::paint (Graphics& g)
{
    auto* lnf = dynamic_cast<ds::AluLookAndFeel*> (&getLookAndFeel());
    g.fillAll (Colours::black.withAlpha (0.35f));
    if (lnf == nullptr)
        return;
    const auto& t = lnf->theme();
    const auto panel = panelBounds().toFloat();
    ds::alu::drawRaised (g, panel, 10.0f, t, ds::alu::State::normal);
    g.setFont (ds::alu::font (17.0f, ds::Weight::extraBold));
    ds::alu::drawEngraved (g, title, panel.reduced (18.0f, 0.0f).withHeight (46.0f), Justification::centredLeft, t.textTitle, t);
    ds::alu::drawWell (g, list.getBounds().toFloat().expanded (4.0f), 8.0f, t);
}

void PluginBrowser::resized()
{
    auto r = panelBounds().reduced (18);
    r.removeFromTop (34);
    auto top = r.removeFromTop (36);
    starsToggle.setBounds (top.removeFromRight (ds::AluLookAndFeel::toggleWidthFor (starsToggle.getButtonText()) + 12));
    search.setBounds (top.reduced (0, 3).withTrimmedRight (8));
    r.removeFromTop (10);

    auto bottom = r.removeFromBottom (40);
    cancelButton.setBounds (bottom.removeFromRight (120));
    bottom.removeFromRight (6);
    loadButton.setBounds (bottom.removeFromRight (110));
    fileButton.setBounds (bottom.removeFromLeft (150));
    r.removeFromBottom (6);
    note.setBounds (r.removeFromBottom (48));
    message.setBounds (r.removeFromBottom (36));
    r.removeFromBottom (6);
    list.setBounds (r.reduced (4));
}

bool PluginBrowser::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey)
    {
        if (onClose) onClose();
        return true;
    }
    return false;
}

void PluginBrowser::mouseDown (const MouseEvent& e)
{
    if (! panelBounds().contains (e.getPosition()) && onClose)
        onClose();
}

int PluginBrowser::getNumRows()
{
    return (int) visible.size();
}

void PluginBrowser::paintListBoxItem (int row, Graphics& g, int width, int height, bool selected)
{
    if (! isPositiveAndBelow (row, (int) visible.size()))
        return;
    auto* lnf = dynamic_cast<ds::AluLookAndFeel*> (&getLookAndFeel());
    if (lnf == nullptr)
        return;
    const auto& t = lnf->theme();
    const auto pc = lnf->getPluginColour();
    const auto& e = catalog.entries()[visible[(size_t) row]];
    auto r = Rectangle<float> (0.0f, 0.0f, (float) width, (float) height);
    if (selected)
    {
        g.setColour (t.cellFillOn);
        g.fillRoundedRectangle (r.reduced (2.0f, 1.0f), 4.0f);
        g.setColour (pc);
        g.drawRoundedRectangle (r.reduced (2.5f, 1.5f), 4.0f, 1.5f);
    }
    // Stern
    const auto star = r.removeFromLeft ((float) height).reduced (5.0f);
    ds::drawIcon (g, ds::Icon::star, star, e.starred ? pc : t.scale.withAlpha (0.5f));
    g.setFont (ds::alu::font (13.0f, e.favourite ? ds::Weight::semiBold : ds::Weight::regular));
    g.setColour (t.readout);
    g.drawText (e.name, r.withTrimmedRight (110.0f), Justification::centredLeft, true);
    g.setFont (ds::alu::scaleFont());
    g.setColour (t.scale);
    g.drawText (e.format + (e.favourite ? "  FH" : e.fromFaderhaus ? "  Faderhaus" : ""), r.removeFromRight (104.0f).withTrimmedRight (8.0f),
                Justification::centredRight, false);
}

void PluginBrowser::listBoxItemClicked (int row, const MouseEvent& e)
{
    if (e.x < rowH && isPositiveAndBelow (row, (int) visible.size()))
    {
        catalog.toggleStar (visible[(size_t) row]);
        if (onlyStars)
            refilter();
        list.repaint();
    }
    message.setText ({}, dontSendNotification);
}

void PluginBrowser::listBoxItemDoubleClicked (int row, const MouseEvent&)
{
    if (isPositiveAndBelow (row, (int) visible.size()))
        choose (catalog.entries()[visible[(size_t) row]].file);
}

void PluginBrowser::returnKeyPressed (int row)
{
    if (isPositiveAndBelow (row, (int) visible.size()))
        choose (catalog.entries()[visible[(size_t) row]].file);
}

void PluginBrowser::textEditorTextChanged (TextEditor&)
{
    refilter();
}

void PluginBrowser::refilter()
{
    visible.clear();
    const auto words = StringArray::fromTokens (search.getText().trim(), true);
    const auto& all = catalog.entries();
    for (size_t i = 0; i < all.size(); ++i)
    {
        if (onlyStars && ! all[i].starred)
            continue;
        bool match = true;
        for (auto& w : words)
            match = match && all[i].name.containsIgnoreCase (w);
        if (match)
            visible.push_back (i);
    }
    list.updateContent();
    list.repaint();
    if (! visible.empty())
        list.selectRow (0);
}

void PluginBrowser::choose (const File& f)
{
    message.setText (pb::tr ("browser.loading", f.getFileNameWithoutExtension()), dontSendNotification);
    message.repaint();
    const auto error = chosen != nullptr ? chosen (f) : String();
    if (error.isEmpty())
    {
        if (onClose) onClose();
        return;
    }
    message.setText (error, dontSendNotification);
}
