#include "MusicalKey.h"

namespace
{
    // Flats for the black keys, except F#: the spelling most DJ software uses.
    const char* const pitchNames[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };

    int wrap12 (int value) noexcept   { return ((value % 12) + 12) % 12; }

    int letterToPitchClass (juce::juce_wchar letter) noexcept
    {
        switch (juce::CharacterFunctions::toUpperCase (letter))
        {
            case 'C': return 0;
            case 'D': return 2;
            case 'E': return 4;
            case 'F': return 5;
            case 'G': return 7;
            case 'A': return 9;
            case 'B': return 11;
            default:  return -1;
        }
    }

    /** "8A", "08a", "12B" -> key. Anything after the code is ignored. */
    std::optional<MusicalKey> parseNumberedKey (const juce::String& text)
    {
        auto t = text.getCharPointer();
        int number = 0, digits = 0;

        while (juce::CharacterFunctions::isDigit (*t) && digits < 2)
        {
            number = number * 10 + (int) (*t - '0');
            ++t; ++digits;
        }

        if (digits == 0 || number < 1 || number > 12)
            return std::nullopt;

        const auto letter = juce::CharacterFunctions::toLowerCase (*t);
        ++t;

        // Must end the token: "8A", "8A ", "8A-Energy", not "8Ab".
        if (juce::CharacterFunctions::isLetterOrDigit (*t))
            return std::nullopt;

        switch (letter)
        {
            case 'a': return MusicalKey::fromCamelot (number, true);    // Camelot minor
            case 'b': return MusicalKey::fromCamelot (number, false);   // Camelot major
            case 'm': return MusicalKey ((9 + 7 * (number - 1)), MusicalKey::Mode::minor);  // Open Key minor (1m = Am)
            case 'd': return MusicalKey ((7 * (number - 1)), MusicalKey::Mode::major);      // Open Key major (1d = C)
            default:  return std::nullopt;
        }
    }

    /** "A minor", "Am", "C#m", "Gb major", "Bbmin", "F# Major". */
    std::optional<MusicalKey> parseNamedKey (const juce::String& text)
    {
        if (text.isEmpty())
            return std::nullopt;

        auto pc = letterToPitchClass (text[0]);
        if (pc < 0)
            return std::nullopt;

        auto rest = text.substring (1);

        // Accidental. A lower-case 'b' straight after the letter is a flat
        // ("Bb", "Eb"); "bm" after a letter would be "flat minor" ("Ebm").
        if (rest.startsWithChar ('#') || rest.startsWith (juce::String::fromUTF8 ("\xe2\x99\xaf")))
        {
            pc += 1;
            rest = rest.substring (1);   // '#' and the sharp sign are one character each
        }
        else if (rest.startsWithChar ('b') || rest.startsWith (juce::String::fromUTF8 ("\xe2\x99\xad")))
        {
            pc -= 1;
            rest = rest.substring (1);
        }

        rest = rest.trimStart();

        // Keep only the first word: "minor - Energy 6" -> "minor".
        rest = rest.upToFirstOccurrenceOf (" ", false, false)
                   .upToFirstOccurrenceOf ("-", false, false)
                   .upToFirstOccurrenceOf ("/", false, false)
                   .trim();

        const auto lower = rest.toLowerCase();

        MusicalKey::Mode mode;
        if (rest.isEmpty() || rest == "M" || lower.startsWith ("maj"))
            mode = MusicalKey::Mode::major;
        else if (rest == "m" || lower.startsWith ("min"))
            mode = MusicalKey::Mode::minor;
        else
            return std::nullopt;

        return MusicalKey (pc, mode);
    }
}

//==============================================================================
juce::String MusicalKey::standardName() const
{
    return juce::String (pitchNames[pitchClass]) + (isMinor() ? " minor" : " major");
}

juce::String MusicalKey::shortName() const
{
    return juce::String (pitchNames[pitchClass]) + (isMinor() ? "m" : "");
}

int MusicalKey::camelotNumber() const noexcept
{
    // C major = 8B, A minor = 8A; each step clockwise is a perfect fifth up.
    const auto n = isMinor() ? wrap12 (7 * pitchClass + 5)
                             : wrap12 (7 * pitchClass + 8);
    return n == 0 ? 12 : n;
}

juce::String MusicalKey::camelot() const
{
    return juce::String (camelotNumber()) + (isMinor() ? "A" : "B");
}

MusicalKey MusicalKey::relative() const noexcept
{
    return isMinor() ? MusicalKey (pitchClass + 3, Mode::major)
                     : MusicalKey (pitchClass - 3, Mode::minor);
}

MusicalKey MusicalKey::fromCamelot (int number, bool minor) noexcept
{
    // Inverse of camelotNumber(): 7 is its own inverse mod 12 (7 * 7 = 49 = 1 mod 12).
    return minor ? MusicalKey (7 * (number - 5), Mode::minor)
                 : MusicalKey (7 * (number - 8), Mode::major);
}

std::optional<MusicalKey> MusicalKey::parse (const juce::String& rawText)
{
    const auto text = rawText.trim();

    if (text.isEmpty())
        return std::nullopt;

    if (juce::CharacterFunctions::isDigit (text[0]))
        return parseNumberedKey (text);

    return parseNamedKey (text);
}

//==============================================================================
KeyRelation compareKeys (const MusicalKey& est, const MusicalKey& ref) noexcept
{
    if (est == ref)
        return KeyRelation::same;

    const auto interval = ((est.pitchClass - ref.pitchClass) % 12 + 12) % 12;

    if (est.mode == ref.mode && (interval == 7 || interval == 5))
        return KeyRelation::fifth;

    if (est == ref.relative())
        return KeyRelation::relative;

    if (est.pitchClass == ref.pitchClass)
        return KeyRelation::parallel;

    return KeyRelation::other;
}

juce::String toString (KeyRelation relation)
{
    switch (relation)
    {
        case KeyRelation::same:     return "same";
        case KeyRelation::fifth:    return "fifth";
        case KeyRelation::relative: return "relative";
        case KeyRelation::parallel: return "parallel";
        case KeyRelation::other:    return "other";
    }

    return "other";
}
