#include "PluginCatalog.h"
#include "PbI18n.h"
#include <set>

using namespace juce;

namespace
{

    String displayName (const File& f)
    {
        return f.getFileNameWithoutExtension().trim();
    }

    bool isPb (const String& name) { return name.startsWithIgnoreCase ("PB "); }
}

PluginCatalog::PluginCatalog()
{
    addDefaultFormatsToManager (formats);
}

File PluginCatalog::faderhausPluginList()
{
    // die Faderhaus-App speichert ihren Scan unter %APPDATA%\PluginLauncher (der interne Name ist geblieben)
   #if JUCE_LINUX
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("Faderhaus").getChildFile ("plugins.txt");
   #else
    return File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("PluginLauncher").getChildFile ("plugins.txt");
   #endif
}

bool PluginCatalog::isSelf (const String& name)
{
    return name.startsWithIgnoreCase ("PB Mixer");   // auch "PB Mixer (test)"
}

String PluginCatalog::flStudioNote()
{
    return pb::tr ("browser.flNote");
}

bool PluginCatalog::canHostVst2() const
{
    for (auto* f : formats.getFormats())
        if (f->getName() == "VST")
            return true;
    return false;
}

const std::vector<PluginCatalog::Entry>& PluginCatalog::entries()
{
    if (! built)
        refresh();
    return list;
}

void PluginCatalog::refresh()
{
    built = true;
    list.clear();
    std::set<String> seen;
    std::set<String> stars;
    {
        StringArray s;
        s.addLines (starFile().loadFileAsString());
        for (auto& l : s)
            if (l.trim().isNotEmpty())
                stars.insert (l.trim().toLowerCase());
    }
    const bool vst2 = canHostVst2();

    const auto add = [&] (const File& f, bool fromFaderhaus)
    {
        const auto key = f.getFullPathName().toLowerCase();
        if (seen.count (key) > 0)
            return;

        const bool isVst3 = f.hasFileExtension ("vst3");
        const bool isVst2 = f.hasFileExtension (SystemStats::getOperatingSystemType() == SystemStats::Linux ? "so" : "dll");
        if (! isVst3 && ! (isVst2 && vst2))
            return;

        Entry e;
        e.file = f;
        e.name = displayName (f);
        if (e.name.isEmpty() || isSelf (e.name))
            return;   // PB Mixer lädt sich nicht selbst
        e.format = isVst3 ? "VST3" : "VST2";
        e.favourite = isPb (e.name);
        e.fromFaderhaus = fromFaderhaus;
        e.starred = stars.count (key) > 0;
        seen.insert (key);
        list.push_back (e);
    };

    // 1. Scan der Faderhaus-App
    StringArray lines;
    lines.addLines (faderhausPluginList().loadFileAsString());
    for (auto& line : lines)
        if (const auto path = line.trim(); path.isNotEmpty() && File::isAbsolutePath (path))
            if (const File f (path); f.exists())
                add (f, true);

    // 2. Standard-VST3-Ordner (Bundles sind Ordner - nicht hineinsteigen)
   #if JUCE_LINUX
    const Array<File> roots { File::getSpecialLocation (File::userHomeDirectory).getChildFile (".vst3"), File ("/usr/lib/vst3"), File ("/usr/local/lib/vst3") };
   #else
    const Array<File> roots { File (SystemStats::getEnvironmentVariable ("CommonProgramFiles", "C:\\Program Files\\Common Files")).getChildFile ("VST3"),
                              File::getSpecialLocation (File::windowsLocalAppData).getChildFile ("Programs").getChildFile ("Common").getChildFile ("VST3") };
   #endif

    std::function<void (const File&, int)> walk = [&] (const File& dir, int depth)
    {
        if (depth > 6)
            return;
        for (const auto& entry : RangedDirectoryIterator (dir, false, "*", File::findFilesAndDirectories))
        {
            const auto& f = entry.getFile();
            if (f.hasFileExtension ("vst3"))
                add (f, false);
            else if (entry.isDirectory())
                walk (f, depth + 1);
        }
    };
    for (auto& root : roots)
        if (root.isDirectory())
            walk (root, 0);

    // PB-Favoriten oben, sonst alphabetisch
    std::sort (list.begin(), list.end(), [] (const Entry& a, const Entry& b)
    {
        if (a.favourite != b.favourite)
            return a.favourite;
        return a.name.compareNatural (b.name) < 0;
    });
}

bool PluginCatalog::isInstrument (const AudioPluginInstance& p)
{
    return p.getPluginDescription().isInstrument || p.getBusCount (true) == 0
        || (p.acceptsMidi() && p.getTotalNumInputChannels() == 0);
}

std::unique_ptr<AudioPluginInstance> PluginCatalog::checked (std::unique_ptr<AudioPluginInstance> p, String& error,
                                                            std::optional<Kind> kind)
{
    if (p == nullptr)
        return {};
    if (isSelf (p->getName()))
    {
        error = pb::tr ("err.self");
        return {};
    }
    if (p->isMidiEffect())
    {
        error = pb::tr ("err.midiFx");
        return {};
    }
    if (kind == Kind::effect && isInstrument (*p))
    {
        error = pb::tr ("err.isInstrument");
        return {};
    }
    if (kind == Kind::instrument && ! isInstrument (*p))
    {
        error = pb::tr ("err.isEffect");
        return {};
    }
    return p;
}

std::unique_ptr<AudioPluginInstance> PluginCatalog::load (const File& file, Kind kind, double sampleRate, int blockSize, String& error)
{
    if (isSelf (displayName (file)))
    {
        error = pb::tr ("err.self");
        return {};
    }

    for (auto* format : formats.getFormats())
    {
        if (! format->fileMightContainThisPluginType (file.getFullPathName()))
            continue;

        OwnedArray<PluginDescription> found;
        format->findAllTypesForFile (found, file.getFullPathName());

        for (auto* d : found)
        {
            if (isSelf (d->name))
            {
                error = pb::tr ("err.self");
                continue;
            }
            String err;
            if (auto p = checked (formats.createPluginInstance (*d, sampleRate, blockSize, err), err, kind))
                return p;
            error = err;
        }
        if (found.isEmpty() && error.isEmpty())
            error = pb::tr ("err.noPluginInFile");
    }

    if (error.isEmpty())
        error = pb::tr ("err.format");
    return {};
}

std::unique_ptr<AudioPluginInstance> PluginCatalog::create (const PluginDescription& desc, double sampleRate, int blockSize, String& error)
{
    if (isSelf (desc.name))
    {
        error = pb::tr ("err.self");
        return {};
    }

    auto p = formats.createPluginInstance (desc, sampleRate, blockSize, error);

    // Datei verschoben? Gleiche Datei über ihren Namen in der Liste suchen
    if (p == nullptr)
    {
        const auto fileName = File::createFileWithoutCheckingPath (desc.fileOrIdentifier).getFileName();
        for (auto& e : entries())
            if (e.file.getFileName().equalsIgnoreCase (fileName) && e.file.getFullPathName() != desc.fileOrIdentifier)
            {
                String err;
                if (auto moved = load (e.file, desc.isInstrument ? Kind::instrument : Kind::effect, sampleRate, blockSize, err))
                {
                    error.clear();
                    return moved;
                }
            }
        if (error.isEmpty())
            error = pb::tr ("err.pluginNotFound", desc.fileOrIdentifier);
        return {};
    }
    return checked (std::move (p), error, std::nullopt);
}

//==============================================================================
// Favoriten (Stern im Dialog): Liste der Dateipfade unter %APPDATA%\Faderhaus\FH Mixer

File PluginCatalog::starFile()
{
    const auto appData = File::getSpecialLocation (File::userApplicationDataDirectory);
    const auto file = appData.getChildFile ("Faderhaus").getChildFile ("FH Mixer").getChildFile ("favoriten.txt");
    if (! file.existsAsFile())
    {
        // einmalig: Favoriten der alten Version (vor der Umbenennung) übernehmen
        const auto old = appData.getChildFile ("Patchbay").getChildFile ("PB Mixer").getChildFile ("favoriten.txt");
        if (old.existsAsFile() && file.getParentDirectory().createDirectory())
            old.copyFileTo (file);
    }
    return file;
}

void PluginCatalog::toggleStar (size_t index)
{
    if (index >= list.size())
        return;
    list[index].starred = ! list[index].starred;

    // Bestehende Datei übernehmen (auch Pfade, die gerade nicht in der Liste sind), dann diesen Eintrag ändern
    StringArray lines;
    lines.addLines (starFile().loadFileAsString());
    lines.trim();
    lines.removeEmptyStrings();
    const auto key = list[index].file.getFullPathName();
    lines.removeString (key, true);
    if (list[index].starred)
        lines.add (key);

    starFile().getParentDirectory().createDirectory();
    starFile().replaceWithText (lines.joinIntoString ("\n"));
}

int PluginCatalog::numStarred() const
{
    int n = 0;
    for (auto& e : list)
        n += e.starred ? 1 : 0;
    return n;
}
