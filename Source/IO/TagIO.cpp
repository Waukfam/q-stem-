#include "TagIO.h"

#include <fileref.h>
#include <tpropertymap.h>
#include <mpegfile.h>
#include <id3v2tag.h>
#include <id3v2header.h>
#include <textidentificationframe.h>
#include <wavfile.h>
#include <aifffile.h>
#include <flacfile.h>
#include <xiphcomment.h>

namespace
{
    /** TagLib wants wide paths on Windows (so non-English file names work)
        and UTF-8 elsewhere. The juce::String must outlive the returned name. */
    TagLib::FileName toTagLibName (const juce::String& path)
    {
       #if JUCE_WINDOWS
        return TagLib::FileName (path.toWideCharPointer());
       #else
        return TagLib::FileName (path.toRawUTF8());
       #endif
    }

    juce::String fromTagLib (const TagLib::String& s)
    {
        return juce::String::fromUTF8 (s.toCString (true));
    }

    TagLib::String toTagLib (const juce::String& s)
    {
        return TagLib::String (s.toRawUTF8(), TagLib::String::UTF8);
    }

    juce::String firstValue (const TagLib::PropertyMap& props, const char* key)
    {
        const auto it = props.find (key);
        if (it == props.end() || it->second.isEmpty())
            return {};
        return fromTagLib (it->second.front()).trim();
    }

    /** Replace one ID3v2 text frame, leaving every other frame alone. */
    void setTextFrame (TagLib::ID3v2::Tag& tag, const char* frameId, const juce::String& value)
    {
        tag.removeFrames (frameId);

        auto frame = std::make_unique<TagLib::ID3v2::TextIdentificationFrame> (TagLib::ByteVector (frameId),
                                                                              TagLib::String::Latin1);
        frame->setText (toTagLib (value));
        tag.addFrame (frame.release());   // the tag takes ownership
    }

    /** Keep an existing tag's ID3v2 version; new tags use 2.3 for compatibility. */
    TagLib::ID3v2::Version versionFor (const TagLib::ID3v2::Tag* tag)
    {
        if (tag != nullptr && tag->header() != nullptr && tag->header()->majorVersion() == 4)
            return TagLib::ID3v2::v4;
        return TagLib::ID3v2::v3;
    }

    juce::Result cantWrite (const juce::File& file)
    {
        return juce::Result::fail ("Couldn't write tags to \"" + file.getFileName()
                                   + "\". Close any program using the file (including your DAW, "
                                     "if the track is in a session) and check it isn't read-only.");
    }
}

//==============================================================================
juce::String TagIO::formatBpm (double bpm)
{
    // ID3 defines TBPM as a whole number. Keep one decimal only when it matters.
    const auto rounded = std::round (bpm);
    return std::abs (bpm - rounded) < 0.05 ? juce::String ((int) rounded)
                                           : juce::String (bpm, 1);
}

juce::String TagIO::formatKey (const MusicalKey& key, KeyNotation notation)
{
    return notation == KeyNotation::camelot ? key.camelot() : key.shortName();
}

TagIO::Tags TagIO::read (const juce::File& file)
{
    Tags tags;

    if (! file.existsAsFile())
        return tags;

    const auto path = file.getFullPathName();
    TagLib::FileRef ref (toTagLibName (path), false);

    if (ref.isNull())
        return tags;

    const auto props = ref.properties();

    if (const auto bpmText = firstValue (props, "BPM"); bpmText.isNotEmpty())
    {
        const auto bpm = bpmText.getDoubleValue();
        if (bpm > 20.0 && bpm < 400.0)
            tags.bpm = bpm;
    }

    tags.rawKeyText = firstValue (props, "INITIALKEY");
    tags.key = MusicalKey::parse (tags.rawKeyText);

    // Mixed In Key can put the key at the start of the comment instead
    // ("8A - Energy 6"). Only trust a comment that starts with a key code.
    if (! tags.key.has_value())
    {
        const auto comment = firstValue (props, "COMMENT");
        if (comment.isNotEmpty() && juce::CharacterFunctions::isDigit (comment[0]))
        {
            if (auto parsed = MusicalKey::parse (comment))
            {
                tags.key = parsed;
                tags.rawKeyText = comment;
            }
        }
    }

    return tags;
}

juce::Result TagIO::write (const juce::File& file, double bpm, const MusicalKey& key, KeyNotation notation)
{
    if (! file.existsAsFile())
        return juce::Result::fail ("The file couldn't be found: " + file.getFullPathName());

    if (bpm <= 0.0 || bpm > 400.0)
        return juce::Result::fail ("There's no valid BPM to write yet.");

    if (! file.hasWriteAccess())
        return juce::Result::fail ("\"" + file.getFileName() + "\" is read-only, so its tags can't be changed.");

    const auto path    = file.getFullPathName();
    const auto name    = toTagLibName (path);
    const auto bpmText = formatBpm (bpm);
    const auto keyText = formatKey (key, notation);
    const auto ext     = file.getFileExtension().toLowerCase();

    bool saved = false;

    if (ext == ".mp3")
    {
        TagLib::MPEG::File f (name, false);
        if (! f.isValid() || f.readOnly())
            return cantWrite (file);

        auto* tag = f.ID3v2Tag (true);
        const auto version = versionFor (tag);
        setTextFrame (*tag, "TBPM", bpmText);
        setTextFrame (*tag, "TKEY", keyText);
        saved = f.save (TagLib::MPEG::File::ID3v2, TagLib::File::StripNone, version, TagLib::File::DoNotDuplicate);
    }
    else if (ext == ".wav" || ext == ".wave")
    {
        TagLib::RIFF::WAV::File f (name, false);
        if (! f.isValid() || f.readOnly())
            return cantWrite (file);

        auto* tag = f.ID3v2Tag();
        const auto version = versionFor (f.hasID3v2Tag() ? tag : nullptr);
        setTextFrame (*tag, "TBPM", bpmText);
        setTextFrame (*tag, "TKEY", keyText);
        saved = f.save (TagLib::RIFF::WAV::File::ID3v2, TagLib::File::StripNone, version);
    }
    else if (ext == ".aif" || ext == ".aiff")
    {
        TagLib::RIFF::AIFF::File f (name, false);
        if (! f.isValid() || f.readOnly())
            return cantWrite (file);

        auto* tag = f.tag();
        const auto version = versionFor (f.hasID3v2Tag() ? tag : nullptr);
        setTextFrame (*tag, "TBPM", bpmText);
        setTextFrame (*tag, "TKEY", keyText);
        saved = f.save (version);
    }
    else if (ext == ".flac")
    {
        TagLib::FLAC::File f (name, false);
        if (! f.isValid() || f.readOnly())
            return cantWrite (file);

        auto* comment = f.xiphComment (true);
        comment->addField ("BPM", toTagLib (bpmText), true);
        comment->addField ("INITIALKEY", toTagLib (keyText), true);
        saved = f.save();
    }
    else
    {
        return juce::Result::fail ("Tags can only be written to WAV, AIFF, FLAC and MP3 files.");
    }

    return saved ? juce::Result::ok() : cantWrite (file);
}
