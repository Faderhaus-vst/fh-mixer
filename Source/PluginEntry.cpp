// Einstieg: Processor anlegen, Editor und Fenster der gehosteten Plugins (braucht das Designsystem).
#include "MixerProcessor.h"
#include "MixerEditor.h"
#include "DesignSystem.h"

using namespace juce;

namespace
{
    /** Fenster eines gehosteten Plugins (Editor des Plugins oder generische Regler). */
    class PluginWindow : public DocumentWindow
    {
    public:
        PluginWindow (AudioPluginInstance& plugin, const String& title, std::function<void()> onCloseRequested)
            : DocumentWindow (title, ds::palette().backgroundBase, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
              onClose (std::move (onCloseRequested))
        {
            setUsingNativeTitleBar (true);
            AudioProcessorEditor* editor = plugin.hasEditor() ? plugin.createEditorAndMakeActive() : nullptr;
            if (editor == nullptr)
                editor = new GenericAudioProcessorEditor (plugin);
            setContentOwned (editor, true);
            setResizable (editor->isResizable(), false);
            setAlwaysOnTop (true);   // sonst verschwindet es hinter dem Host-Fenster
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            ds::updateTitleBar (*this);
        }

        ~PluginWindow() override { clearContentComponent(); }   // Editor vor dem Plugin löschen

        void closeButtonPressed() override
        {
            if (onClose)
                onClose();
        }

    private:
        std::function<void()> onClose;
    };
}

std::unique_ptr<DocumentWindow> createPluginWindow (AudioPluginInstance& plugin, const String& title, std::function<void()> onClose)
{
    return std::make_unique<PluginWindow> (plugin, title, std::move (onClose));
}

AudioProcessorEditor* MixerProcessor::createEditor()
{
    return new MixerEditor (*this);
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MixerProcessor();
}
