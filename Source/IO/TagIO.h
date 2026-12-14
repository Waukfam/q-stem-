#pragma once

#include "Analysis/MusicalKey.h"
#include <juce_core/juce_core.h>
#include <optional>

/**
    Reads and writes the BPM and key tags DJ software uses.

      MP3, WAV, AIFF  ->  ID3v2 frames TBPM and TKEY (written as ID3v2.3, the
                          version rekordbox, Serato and Windows read best)
      FLAC            ->  Vorbis comments BPM and INITIALKEY

    Writing is surgical: only those two fields change. Artwork, cue points,
    Serato/rekordbox data and every other tag are left exactly as they were.
*/
namespace TagIO
{
    struct Tags
    {
        std::optional<double>     bpm;
        std::optional<MusicalKey> key;
        juce::String              rawKeyText;   // exactly what the file says, e.g. "8A - Energy 6"
    };

    enum class KeyNotation { standard, camelot };

    /** Never throws; missing or unreadable tags just come back empty. */
    Tags read (const juce::File& file);

    /** Writes BPM and key. Returns a user-readable error on failure
        (for example when the file is open in another program). */
    juce::Result write (const juce::File& file, double bpm, const MusicalKey& key, KeyNotation notation);

    /** Text written for each value (exposed so the UI can preview it). */
    juce::String formatBpm (double bpm);
    juce::String formatKey (const MusicalKey& key, KeyNotation notation);
}
