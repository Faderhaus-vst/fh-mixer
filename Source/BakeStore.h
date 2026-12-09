#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include "MixerTypes.h"
#include <map>

namespace mixer
{
    /** Gebackene Zonen auf der Platte:

          Dokumente\Faderhaus\FH Mixer\Bakes\<Bake-ID>\
              manifest.json                     Raster, Tempo, Samplerate, Zonen mit Loop und Release
              A\zone_<note>_<stufe>_<var>.flac  24 bit, Stereo
              B\...                             nur wenn Slot B gebacken ist
              M\...                             „Endergebnis“ (A und B zusammengebacken)

        Kleine Bakes (unter der Schwelle, Standard 50 MB) stehen zusätzlich als ZIP im Projekt. Fehlt der Ordner
        beim Laden, wird er daraus wiederhergestellt. */
    struct BakeStore
    {
        using LaneSets = std::map<juce::String, std::shared_ptr<const ZoneSet>>;   // "A", "B", "M"

        /** Dokumente\Faderhaus\FH Mixer (übernimmt beim ersten Aufruf den Ordner der alten Version) */
        static juce::File documentsRoot();
        /** Alten Ordner übernehmen, wenn es den neuen noch nicht gibt (verschieben, sonst kopieren). */
        static bool migrateFolder (const juce::File& oldFolder, const juce::File& newFolder);
        /** Dokumente\Faderhaus\FH Mixer\Bakes */
        static juce::File defaultRoot();
        /** Dokumente\Faderhaus\FH Mixer\Export */
        static juce::File exportFolder();

        static bool write (const juce::File& folder, const LaneSets&, juce::String& error);
        static bool read (const juce::File& folder, std::map<juce::String, std::shared_ptr<ZoneSet>>& out, juce::String& error);

        /** Nur eine Lane-Unterordner löschen (z.B. A und B nach dem Zusammenbacken). */
        static void removeLane (const juce::File& folder, const juce::String& lane);

        static juce::int64 folderSize (const juce::File&);
        static bool zipFolder (const juce::File& folder, juce::MemoryBlock& out);
        static bool unzipTo (const juce::MemoryBlock& zip, const juce::File& folder);

        struct Entry { juce::String id; juce::File folder; juce::int64 bytes = 0; juce::Time modified; };
        static std::vector<Entry> list (const juce::File& root);

        //--- Export -------------------------------------------------------------------------
        static bool writeAudio (const juce::File&, const juce::AudioBuffer<float>&, int numSamples, double sampleRate, juce::String& error);
        /** Alle Zonen als WAV plus SFZ-Zuordnung (offenes Format für andere Sampler). */
        static bool exportSfz (const ZoneSet&, const juce::File& folder, const juce::String& baseName, juce::String& error);
    };
}
