#include "ClipStems.h"

juce::Range<juce::int64> ClipStems::render (juce::int64 clipStart, int count, juce::AudioBuffer<float>& out, int outStart) const noexcept
{
    const auto have = juce::Range<juce::int64>::withStartAndLength (start, length());
    const auto want = juce::Range<juce::int64>::withStartAndLength (clipStart, count);
    const auto part = have.getIntersectionWith (want);
    if (part.isEmpty() || stems == nullptr)
        return {};

    const auto from = (int) (part.getStart() - start);
    const auto to = outStart + (int) (part.getStart() - clipStart);
    const auto n = (int) part.getLength();
    const auto outChannels = out.getNumChannels();

    for (size_t s = 0; s < stems->size() && s < gains.size(); ++s)
    {
        const auto gain = gains[s];
        if (gain == 0.0f)
            continue;
        const auto& stem = (*stems)[s];
        const auto stemChannels = stem.getNumChannels();
        if (stemChannels == 0)
            continue;

        if (outChannels == 1 && stemChannels > 1)
        {
            out.addFrom (0, to, stem, 0, from, n, gain * 0.5f);
            out.addFrom (0, to, stem, 1, from, n, gain * 0.5f);
        }
        else
        {
            for (int ch = 0; ch < outChannels; ++ch)
                out.addFrom (ch, to, stem, juce::jmin (ch, stemChannels - 1), from, n, gain);
        }
    }
    return part;
}

//==============================================================================
void ClipStemsStore::set (const std::string& id, std::shared_ptr<const ClipStems> stems)
{
    std::shared_ptr<const ClipStems> old;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        auto& slot = entries[id];
        old = slot;
        slot = std::move (stems);
    }
    failures.erase (id);
    notify (id);
    // Keep the old one alive a while: an audio callback may still hold a copy,
    // and the last release (big buffers) must not happen on the audio thread.
    retired.push_back (std::move (old));
    if (retired.size() > 8)
        retired.erase (retired.begin());
}

void ClipStemsStore::remove (const std::string& id)
{
    std::shared_ptr<const ClipStems> old;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        const auto it = entries.find (id);
        if (it == entries.end())
            return;
        old = it->second;
        entries.erase (it);
    }
    retired.push_back (std::move (old));
    if (retired.size() > 8)
        retired.erase (retired.begin());
    notify (id);
}

std::shared_ptr<const ClipStems> ClipStemsStore::find (const std::string& id) const noexcept
{
    const juce::SpinLock::ScopedTryLockType sl (lock);
    if (! sl.isLocked())
        return {};
    const auto it = entries.find (id);
    return it != entries.end() ? it->second : nullptr;
}

std::shared_ptr<const ClipStems> ClipStemsStore::get (const std::string& id) const
{
    const juce::SpinLock::ScopedLockType sl (lock);
    const auto it = entries.find (id);
    return it != entries.end() ? it->second : nullptr;
}

void ClipStemsStore::noteRestoreFailure (const std::string& id, const juce::String& label, const juce::String& reason)
{
    failures[id] = "\"" + label + "\" couldn't be restored: " + reason;
    notify (id);
}

juce::String ClipStemsStore::restoreFailure (const std::string& id) const
{
    const auto it = failures.find (id);
    return it != failures.end() ? it->second : juce::String();
}

juce::StringArray ClipStemsStore::describe() const
{
    juce::StringArray lines;
    const juce::SpinLock::ScopedLockType sl (lock);
    for (const auto& [id, c] : entries)
        if (c != nullptr)
            lines.add (juce::String::fromUTF8 (id.c_str()) + ": " + c->label + " (" + juce::String (c->files.size()) + " files"
                       + (c->files.isEmpty() ? juce::String() : ", " + juce::File (c->files[0]).getParentDirectory().getFullPathName()) + ")");
    return lines;
}

//==============================================================================
namespace
{
    constexpr int archiveMagic = 0x51535443;   // "QSTC"
    constexpr int archiveVersion = 1;
}

void ClipStemsStore::write (juce::OutputStream& out, const std::vector<std::string>* only) const
{
    std::vector<std::pair<std::string, std::shared_ptr<const ClipStems>>> chosen;
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        for (const auto& [id, stems] : entries)
            if (stems != nullptr && (only == nullptr || std::find (only->begin(), only->end(), id) != only->end()))
                chosen.emplace_back (id, stems);
    }

    out.writeInt (archiveMagic);
    out.writeInt (archiveVersion);
    out.writeInt ((int) chosen.size());
    for (const auto& [id, c] : chosen)
    {
        out.writeString (juce::String::fromUTF8 (id.c_str()));
        out.writeString (c->label);
        out.writeDouble (c->sampleRate);
        out.writeInt64 (c->start);
        out.writeDouble (c->loweredDb);
        out.writeInt ((int) c->gains.size());
        for (auto g : c->gains)
            out.writeFloat (g);
        out.writeInt (c->files.size());
        for (const auto& f : c->files)
            out.writeString (f);
    }
}

bool ClipStemsStore::read (juce::InputStream& in, std::vector<Archived>& entries)
{
    entries.clear();
    if (in.getTotalLength() == 0)
        return true;   // nothing stored
    if (in.readInt() != archiveMagic || in.readInt() != archiveVersion)
        return false;

    const auto count = in.readInt();
    if (count < 0 || count > 100000)
        return false;
    for (int i = 0; i < count && ! in.isExhausted(); ++i)
    {
        Archived a;
        a.modificationID = in.readString().toStdString();
        a.label = in.readString();
        a.sampleRate = in.readDouble();
        a.start = in.readInt64();
        a.loweredDb = in.readDouble();
        const auto gains = in.readInt();
        if (gains < 0 || gains > 64)
            return false;
        for (int g = 0; g < gains; ++g)
            a.gains.push_back (in.readFloat());
        const auto files = in.readInt();
        if (files < 0 || files > 64)
            return false;
        for (int f = 0; f < files; ++f)
            a.files.add (in.readString());
        entries.push_back (std::move (a));
    }
    return (int) entries.size() == count;
}

juce::Result ClipStemsStore::load (const Archived& a, ClipStems& out)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    auto stems = std::make_shared<ClipStems::Stems>();
    for (const auto& path : a.files)
    {
        const juce::File file (path);
        if (file.hasFileExtension (".mp3"))
            return juce::Result::fail ("MP3 stems aren't sample-exact: separate the clip again");
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr)
            return juce::Result::fail ("missing or unreadable: " + path);
        if (! juce::approximatelyEqual (reader->sampleRate, a.sampleRate))
            return juce::Result::fail ("wrong sample rate: " + path);
        const auto length = (int) reader->lengthInSamples;
        juce::AudioBuffer<float> buffer (juce::jlimit (1, 2, (int) reader->numChannels), length);
        if (! reader->read (&buffer, 0, length, 0, true, buffer.getNumChannels() > 1))
            return juce::Result::fail ("couldn't read: " + path);
        if (a.loweredDb > 0.0)
            buffer.applyGain (juce::Decibels::decibelsToGain ((float) a.loweredDb));
        stems->push_back (std::move (buffer));
    }
    if (stems->empty())
        return juce::Result::fail ("no stem files");

    out.stems = stems;
    out.gains = a.gains;
    out.start = a.start;
    out.sampleRate = a.sampleRate;
    out.label = a.label;
    out.files = a.files;
    out.loweredDb = a.loweredDb;
    return juce::Result::ok();
}
