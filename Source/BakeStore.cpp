#include "BakeStore.h"
#include <mutex>
#include "PbI18n.h"

using namespace juce;

namespace mixer
{
    namespace
    {
        String zoneFile (const Zone& z)
        {
            return "zone_" + String (z.rootNote) + "_" + String (z.layer) + "_" + String (z.variant) + ".flac";
        }

        var settingsToVar (const BakeSettings& s)
        {
            auto* o = new DynamicObject();
            o->setProperty ("raster", (int) s.raster);
            o->setProperty ("layers", s.layers);
            o->setProperty ("lowNote", s.lowNote);
            o->setProperty ("highNote", s.highNote);
            o->setProperty ("hold", s.holdSeconds);
            o->setProperty ("tail", s.tailSeconds);
            o->setProperty ("variants", s.variants);
            o->setProperty ("freshState", s.freshState);
            o->setProperty ("realtime", s.realtime);
            o->setProperty ("transpose", s.transpose);
            return var (o);
        }

        BakeSettings settingsFromVar (const var& v)
        {
            BakeSettings s;
            s.raster = (Raster) jlimit (0, 2, (int) v.getProperty ("raster", 0));
            s.layers = jlimit (1, maxLayers, (int) v.getProperty ("layers", 2));
            s.lowNote = (int) v.getProperty ("lowNote", 21);
            s.highNote = (int) v.getProperty ("highNote", 108);
            s.holdSeconds = (double) v.getProperty ("hold", 2.0);
            s.tailSeconds = (double) v.getProperty ("tail", 4.0);
            s.variants = jlimit (1, maxVariants, (int) v.getProperty ("variants", 1));
            s.freshState = (bool) v.getProperty ("freshState", false);
            s.realtime = (bool) v.getProperty ("realtime", false);
            s.transpose = (int) v.getProperty ("transpose", 0);
            return s;
        }

        var intArray (const std::vector<int>& v)
        {
            Array<var> a;
            for (auto x : v) a.add (x);
            return var (a);
        }

        std::vector<int> intVector (const var& v)
        {
            std::vector<int> out;
            if (auto* a = v.getArray())
                for (auto& x : *a) out.push_back ((int) x);
            return out;
        }
    }

    File BakeStore::documentsRoot()
    {
        const auto docs = File::getSpecialLocation (File::userDocumentsDirectory);
        const auto root = docs.getChildFile ("Faderhaus").getChildFile ("FH Mixer");
        // einmalig: Ordner der alten Version (vor der Umbenennung) übernehmen
        static std::once_flag migrated;
        std::call_once (migrated, [&] { migrateFolder (docs.getChildFile ("Patchbay").getChildFile ("PB Mixer"), root); });
        return root;
    }

    bool BakeStore::migrateFolder (const File& oldFolder, const File& newFolder)
    {
        if (! oldFolder.isDirectory() || newFolder.exists())
            return false;
        newFolder.getParentDirectory().createDirectory();
        if (oldFolder.moveFileTo (newFolder))
            return true;
        if (! oldFolder.copyDirectoryTo (newFolder))   // anderes Laufwerk o. Ä.: kopieren, dann alten Ordner löschen
            return false;
        oldFolder.deleteRecursively();
        return true;
    }

    File BakeStore::defaultRoot()   { return documentsRoot().getChildFile ("Bakes"); }
    File BakeStore::exportFolder()  { return documentsRoot().getChildFile ("Export"); }

    bool BakeStore::write (const File& folder, const LaneSets& lanes, String& error)
    {
        if (! folder.createDirectory())
        {
            error = pb::tr ("err.folder", folder.getFullPathName());
            return false;
        }

        FlacAudioFormat flac;
        auto* root = new DynamicObject();
        root->setProperty ("format", "PB Mixer Bake");
        root->setProperty ("version", 1);
        root->setProperty ("created", Time::getCurrentTime().toISO8601 (true));
        auto* lanesObj = new DynamicObject();

        for (auto& [name, set] : lanes)
        {
            if (set == nullptr)
                continue;
            const auto dir = folder.getChildFile (name);
            dir.deleteRecursively();
            dir.createDirectory();

            auto* lane = new DynamicObject();
            lane->setProperty ("sampleRate", set->sampleRate);
            lane->setProperty ("tempo", set->tempo);
            lane->setProperty ("timeSigNum", set->timeSigNum);
            lane->setProperty ("timeSigDen", set->timeSigDen);
            lane->setProperty ("settings", settingsToVar (set->settings));
            lane->setProperty ("roots", intArray (set->roots));
            lane->setProperty ("velocities", intArray (set->velocities));
            lane->setProperty ("variants", set->variants);

            Array<var> zones;
            AudioBuffer<float> buf;
            for (auto& z : set->zones)
            {
                const auto file = dir.getChildFile (zoneFile (z));
                z.data.copyTo (buf);
                std::unique_ptr<OutputStream> stream = std::make_unique<FileOutputStream> (file);
                if (static_cast<FileOutputStream*> (stream.get())->failedToOpen())
                {
                    error = pb::tr ("err.write", file.getFullPathName());
                    return false;
                }
                auto writer = flac.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (set->sampleRate)
                                                                                       .withNumChannels (2)
                                                                                       .withBitsPerSample (24));
                if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (buf, 0, jmax (1, z.data.getLength())))
                {
                    error = pb::tr ("err.write", file.getFullPathName());
                    return false;
                }
                writer.reset();

                auto* zo = new DynamicObject();
                zo->setProperty ("root", z.rootNote);
                zo->setProperty ("layer", z.layer);
                zo->setProperty ("variant", z.variant);
                zo->setProperty ("velocity", z.velocity);
                zo->setProperty ("file", zoneFile (z));
                zo->setProperty ("length", z.data.getLength());
                zo->setProperty ("releaseStart", z.releaseStart);
                zo->setProperty ("loopStart", z.loopStart);
                zo->setProperty ("loopEnd", z.loopEnd);
                zo->setProperty ("oneShot", z.oneShot);
                zones.add (var (zo));
            }
            lane->setProperty ("zones", zones);
            lanesObj->setProperty (name, var (lane));
        }
        root->setProperty ("lanes", var (lanesObj));

        if (! folder.getChildFile ("manifest.json").replaceWithText (JSON::toString (var (root))))
        {
            error = pb::tr ("err.write", folder.getChildFile ("manifest.json").getFullPathName());
            return false;
        }
        return true;
    }

    bool BakeStore::read (const File& folder, std::map<String, std::shared_ptr<ZoneSet>>& out, String& error)
    {
        out.clear();
        const auto manifest = JSON::parse (folder.getChildFile ("manifest.json"));
        auto* lanesObj = manifest.getProperty ("lanes", {}).getDynamicObject();
        if (lanesObj == nullptr)
        {
            error = pb::tr ("err.bakeMissing", folder.getFullPathName());
            return false;
        }

        FlacAudioFormat flac;
        for (auto& prop : lanesObj->getProperties())
        {
            const auto name = prop.name.toString();
            const auto& lane = prop.value;
            auto set = std::make_shared<ZoneSet>();
            set->sampleRate = (double) lane.getProperty ("sampleRate", 48000.0);
            set->tempo = (double) lane.getProperty ("tempo", 120.0);
            set->timeSigNum = (int) lane.getProperty ("timeSigNum", 4);
            set->timeSigDen = (int) lane.getProperty ("timeSigDen", 4);
            set->settings = settingsFromVar (lane.getProperty ("settings", {}));
            set->roots = intVector (lane.getProperty ("roots", {}));
            set->velocities = intVector (lane.getProperty ("velocities", {}));
            set->variants = jlimit (1, maxVariants, (int) lane.getProperty ("variants", 1));

            const auto* zones = lane.getProperty ("zones", {}).getArray();
            if (zones == nullptr || set->roots.empty() || set->velocities.empty()
                || zones->size() != (int) set->roots.size() * set->layers() * set->variants)
            {
                error = pb::tr ("err.bakeMissing", folder.getFullPathName());
                return false;
            }
            set->zones.resize ((size_t) zones->size());
            const auto dir = folder.getChildFile (name);
            AudioBuffer<float> buf;
            for (int i = 0; i < zones->size(); ++i)
            {
                const auto& zv = zones->getReference (i);
                auto& z = set->zones[(size_t) i];
                z.rootNote = (int) zv.getProperty ("root", 60);
                z.layer = (int) zv.getProperty ("layer", 0);
                z.variant = (int) zv.getProperty ("variant", 0);
                z.velocity = (int) zv.getProperty ("velocity", 127);
                z.releaseStart = (int) zv.getProperty ("releaseStart", 0);
                z.loopStart = (int) zv.getProperty ("loopStart", 0);
                z.loopEnd = (int) zv.getProperty ("loopEnd", 0);
                z.oneShot = (bool) zv.getProperty ("oneShot", false);

                const auto file = dir.getChildFile (zv.getProperty ("file", "").toString());
                std::unique_ptr<AudioFormatReader> reader (flac.createReaderFor (file.createInputStream().release(), true));
                if (reader == nullptr)
                {
                    error = pb::tr ("err.bakeMissing", file.getFullPathName());
                    return false;
                }
                const int len = (int) reader->lengthInSamples;
                buf.setSize (2, jmax (1, len), false, false, true);
                buf.clear();
                reader->read (&buf, 0, len, 0, true, true);
                if (reader->numChannels == 1)
                    buf.copyFrom (1, 0, buf, 0, 0, len);
                z.data.setFrom (buf, len);
                z.computeRms (set->sampleRate);
            }
            out[name] = set;
        }
        return true;
    }

    void BakeStore::removeLane (const File& folder, const String& lane)
    {
        folder.getChildFile (lane).deleteRecursively();
        auto manifest = JSON::parse (folder.getChildFile ("manifest.json"));
        if (auto* lanes = manifest.getProperty ("lanes", {}).getDynamicObject())
        {
            lanes->removeProperty (lane);
            folder.getChildFile ("manifest.json").replaceWithText (JSON::toString (manifest));
        }
    }

    int64 BakeStore::folderSize (const File& folder)
    {
        int64 sum = 0;
        for (const auto& e : RangedDirectoryIterator (folder, true, "*", File::findFiles))
            sum += e.getFileSize();
        return sum;
    }

    bool BakeStore::zipFolder (const File& folder, MemoryBlock& out)
    {
        ZipFile::Builder zip;
        for (const auto& e : RangedDirectoryIterator (folder, true, "*", File::findFiles))
            zip.addFile (e.getFile(), 0, e.getFile().getRelativePathFrom (folder).replaceCharacter ('\\', '/'));
        MemoryOutputStream mo (out, false);
        return zip.writeToStream (mo, nullptr);
    }

    bool BakeStore::unzipTo (const MemoryBlock& data, const File& folder)
    {
        MemoryInputStream in (data, false);
        ZipFile zip (in);
        if (zip.getNumEntries() == 0)
            return false;
        folder.createDirectory();
        return zip.uncompressTo (folder, true).wasOk();
    }

    std::vector<BakeStore::Entry> BakeStore::list (const File& root)
    {
        std::vector<Entry> v;
        for (const auto& e : RangedDirectoryIterator (root, false, "*", File::findDirectories))
        {
            const auto dir = e.getFile();
            if (! dir.getChildFile ("manifest.json").existsAsFile())
                continue;
            v.push_back ({ dir.getFileName(), dir, folderSize (dir), dir.getChildFile ("manifest.json").getLastModificationTime() });
        }
        std::sort (v.begin(), v.end(), [] (const Entry& a, const Entry& b) { return a.modified > b.modified; });
        return v;
    }

    bool BakeStore::writeAudio (const File& file, const AudioBuffer<float>& buf, int numSamples, double sr, String& error)
    {
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        WavAudioFormat wav;
        std::unique_ptr<OutputStream> stream = std::make_unique<FileOutputStream> (file);
        if (static_cast<FileOutputStream*> (stream.get())->failedToOpen())
        {
            error = pb::tr ("err.write", file.getFullPathName());
            return false;
        }
        auto writer = wav.createWriterFor (stream, AudioFormatWriterOptions().withSampleRate (sr)
                                                                              .withNumChannels (jmin (2, buf.getNumChannels()))
                                                                              .withBitsPerSample (24));
        if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (buf, 0, jmax (1, numSamples)))
        {
            error = pb::tr ("err.write", file.getFullPathName());
            return false;
        }
        return true;
    }

    bool BakeStore::exportSfz (const ZoneSet& set, const File& folder, const String& baseName, String& error)
    {
        const auto samples = folder.getChildFile ("samples");
        samples.createDirectory();

        String sfz;
        sfz << "// " << baseName << " - baked with FH Mixer (Faderhaus)\n"
            << "// Tempo while baking: " << String (set.tempo, 2) << " BPM, sample rate " << String (set.sampleRate, 0) << " Hz\n\n"
            << "<control>\ndefault_path=samples/\n\n";

        AudioBuffer<float> buf;
        const int numRoots = (int) set.roots.size();
        for (int r = 0; r < numRoots; ++r)
        {
            const int lokey = r == 0 ? 0 : (set.roots[(size_t) r - 1] + set.roots[(size_t) r]) / 2 + 1;
            const int hikey = r == numRoots - 1 ? 127 : (set.roots[(size_t) r] + set.roots[(size_t) r + 1]) / 2;
            for (int layer = 0; layer < set.layers(); ++layer)
            {
                const int lovel = layer == 0 ? 1 : set.velocities[(size_t) layer - 1] + 1;
                const int hivel = layer == set.layers() - 1 ? 127 : set.velocities[(size_t) layer];
                for (int v = 0; v < set.variants; ++v)
                {
                    const auto* z = set.find (r, layer, v);
                    if (z == nullptr)
                        continue;
                    const String name = noteName (z->rootNote).replace ("#", "s") + "_v" + String (z->velocity)
                                        + (set.variants > 1 ? "_rr" + String (v + 1) : String()) + ".wav";
                    z->data.copyTo (buf);
                    if (! writeAudio (samples.getChildFile (name), buf, z->data.getLength(), set.sampleRate, error))
                        return false;

                    sfz << "<region> sample=" << name
                        << " pitch_keycenter=" << z->rootNote << " lokey=" << lokey << " hikey=" << hikey
                        << " lovel=" << lovel << " hivel=" << hivel;
                    if (set.variants > 1)
                        sfz << " seq_length=" << set.variants << " seq_position=" << (v + 1);
                    if (z->oneShot)
                        sfz << " loop_mode=one_shot";
                    else if (z->hasLoop())
                        sfz << " loop_mode=loop_sustain loop_start=" << z->loopStart << " loop_end=" << (z->loopEnd - 1);
                    sfz << "\n";
                }
            }
        }
        if (! folder.getChildFile (baseName + ".sfz").replaceWithText (sfz))
        {
            error = pb::tr ("err.write", folder.getChildFile (baseName + ".sfz").getFullPathName());
            return false;
        }
        return true;
    }
}
