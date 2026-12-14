#pragma once

#include <juce_core/juce_core.h>
#include <optional>

/**
    A musical key (tonic pitch class + major/minor) and the notations DJs use:

        standardName()  "A minor", "Db major"
        shortName()     "Am", "Db"
        camelot()       "8A", "3B"       (Mixed In Key / Camelot wheel)

    parse() reads all of the above, plus Open Key ("1m", "6d") and common
    variants ("08A", "A min", "C#m", "Gb major", "8A - Energy 6"), so we can
    compare our result with tags written by Mixed In Key, rekordbox, Serato
    or Traktor.
*/
struct MusicalKey
{
    enum class Mode { major, minor };

    int  pitchClass = 0;            // 0 = C, 1 = Db ... 11 = B
    Mode mode       = Mode::major;

    MusicalKey() = default;
    MusicalKey (int pc, Mode m) noexcept : pitchClass (((pc % 12) + 12) % 12), mode (m) {}

    bool isMinor() const noexcept   { return mode == Mode::minor; }

    juce::String standardName() const;
    juce::String shortName() const;
    juce::String camelot() const;
    int          camelotNumber() const noexcept;   // 1..12

    /** The relative major/minor (A minor <-> C major). */
    MusicalKey relative() const noexcept;

    static MusicalKey fromCamelot (int number, bool minor) noexcept;
    static std::optional<MusicalKey> parse (const juce::String& text);

    bool operator== (const MusicalKey& o) const noexcept { return pitchClass == o.pitchClass && mode == o.mode; }
    bool operator!= (const MusicalKey& o) const noexcept { return ! operator== (o); }
};

/** How an estimated key relates to a reference key (MIREX categories). */
enum class KeyRelation { same, fifth, relative, parallel, other };

KeyRelation compareKeys (const MusicalKey& estimate, const MusicalKey& reference) noexcept;
juce::String toString (KeyRelation) ;
