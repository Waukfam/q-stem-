#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <map>
#include <memory>
#include <vector>

/*
    "Send to clip": what a clip on the DAW timeline plays instead of its
    original audio, once Q Stem has separated it.

    A ClipStems holds the separated stems (sharing the session's buffers, no
    copy), a gain per stem (1 = in, 0 = out, or the preview volumes), and where
    the stems start in the clip's audio. Kept per ARA audio modification
    (its persistent ID), stored in the song (stem file paths + gains, not the
    audio), and rebuilt from the stem files when the song is opened again.

    Plain C++ (no ARA), so it can be unit-tested.
*/
struct ClipStems
{
    using Stems = std::vector<juce::AudioBuffer<float>>;

    std::shared_ptr<const Stems> stems;
    std::vector<float> gains;              // one per stem, linear
    juce::int64 start = 0;                 // clip (modification) sample where stems[..][0] is
    double sampleRate = 0.0;
    juce::String label;                    // "Vocals", "Instrumental (no vocals)", ...

    // For the song archive: where the audio comes from after a reload.
    juce::StringArray files;               // same order as stems
    double loweredDb = 0.0;                // the files were saved this much quieter

    juce::int64 length() const noexcept    { return stems != nullptr && ! stems->empty() ? (*stems)[0].getNumSamples() : 0; }

    /** Adds the stem mix for clip samples [clipStart, clipStart + count) into
        'out' at 'outStart' (channels as in 'out': stereo stems, mono summed).
        Samples outside the stems are left untouched. Returns the part rendered
        (in clip samples; empty if none). Real-time safe. */
    juce::Range<juce::int64> render (juce::int64 clipStart, int count, juce::AudioBuffer<float>& out, int outStart) const noexcept;
};

/** All clips' ClipStems, shared by the document controller (owner, message
    thread) and the playback renderers (audio thread). */
class ClipStemsStore
{
public:
    /** Told (on the message thread) when a clip's entry is set, removed or
        failed to restore, e.g. when a reopened song's stems finish loading. */
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void clipStemsChanged (const std::string& modificationID) = 0;
    };
    void addListener (Listener* l)       { listeners.add (l); }
    void removeListener (Listener* l)    { listeners.remove (l); }

    void set (const std::string& modificationID, std::shared_ptr<const ClipStems>);
    void remove (const std::string& modificationID);
    /** Audio thread: never blocks (may return null while being changed). */
    std::shared_ptr<const ClipStems> find (const std::string& modificationID) const noexcept;
    std::shared_ptr<const ClipStems> get (const std::string& modificationID) const;   // message thread

    /** A clip whose stems couldn't be rebuilt when the song was opened (message thread). */
    void noteRestoreFailure (const std::string& modificationID, const juce::String& label, const juce::String& reason);
    juce::String restoreFailure (const std::string& modificationID) const;     // "" if none
    /** Every entry, for the log: "id: label (n files)". */
    juce::StringArray describe() const;

    // ---- Archive (in the DAW's song file) ----
    /** Writes the entries for these modification IDs (all if 'only' is null). */
    void write (juce::OutputStream&, const std::vector<std::string>* only) const;
    struct Archived
    {
        std::string modificationID;
        juce::String label;
        juce::StringArray files;
        std::vector<float> gains;
        juce::int64 start = 0;
        double sampleRate = 0.0, loweredDb = 0.0;
    };
    static bool read (juce::InputStream&, std::vector<Archived>& entries);

    /** Loads an archived entry's stem files (any thread). Fails if a file is
        missing, unreadable, MP3 (not sample-exact) or the wrong sample rate. */
    static juce::Result load (const Archived&, ClipStems& out);

private:
    mutable juce::SpinLock lock;
    std::map<std::string, std::shared_ptr<const ClipStems>> entries;
    std::vector<std::shared_ptr<const ClipStems>> retired;   // freed here, never on the audio thread
    std::map<std::string, juce::String> failures;
    juce::ListenerList<Listener> listeners;
    void notify (const std::string& id)  { listeners.call ([&id] (Listener& l) { l.clipStemsChanged (id); }); }
};
