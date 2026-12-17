#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <vector>

/**
    Saves separated stems as audio files, ready to drag into a DAW.

      <folder>/<track name> - Vocals - 124 BPM - 8A.wav   (and Drums, Bass, Other;
                                                        BPM/key part optional)

    - Formats: WAV (16/24-bit, 32-bit float), AIFF (16/24-bit), FLAC (16/24-bit),
      MP3 (320 kbps CBR, LAME; only if built with it: see hasMp3()). WAV, AIFF
      and FLAC are sample-exact; MP3 has a few ms of encoder delay, which
      players and DAWs that read the LAME header remove.

    - Same sample rate and length as the original, so stems line up with it
      sample for sample when dropped at the start of a DAW track.
    - 24-bit WAV by default. If any stem would clip (stems can peak above the
      original mix, because their sum partly cancels out), either all stems
      are written as 32-bit float WAV instead (default: levels untouched), or
      all stems are turned down by the same amount so the loudest peak sits
      just under 0 dBFS (keeps the chosen format; stems still sum to the
      track, just quieter).
    - Dither for 16/24-bit: off, TPDF (the standard: turns rounding error into
      a steady, signal-independent hiss, so fade-outs and quiet tails stay
      smooth instead of turning gritty), or TPDF with noise shaping (pushes
      that hiss up towards frequencies the ear is less sensitive to). At
      24-bit it sits around -141 dBFS; it really matters at 16-bit.
    - Each file is written to a temporary name and then moved into place, so
      a failed or cancelled save never leaves a half-written stem behind.
      If the old file can't be replaced (e.g. a DAW has it open), the new one
      gets a numbered name instead.
*/
namespace StemExporter
{
    enum class Dither { off, tpdf, shaped };
    enum class Format { wav, aiff, flac, mp3 };
    enum class WhenClipping { floatWav, lowerAll };

    struct Options
    {
        Format format = Format::wav;
        int bits = 24;                 // 16, 24 or 32 (float: WAV only; AIFF/FLAC use 24)
        Dither dither = Dither::tpdf;  // 16/24-bit only
        WhenClipping whenClipping = WhenClipping::floatWav;
        /** Added to each file name, e.g. "124 BPM - 8A" (empty = none). */
        juce::String nameSuffix;
    };

    /** True if this build can write MP3 (LAME). */
    bool hasMp3();
    juce::String extensionFor (Format);
    juce::String formatName (Format);   // "WAV", "AIFF", "FLAC", "MP3"

    /** "<track> - Vocals[ - <suffix>].<ext>", made safe for Windows. */
    juce::String fileNameFor (const juce::String& trackName, const juce::String& sourceName,
                              const juce::String& suffix, const juce::String& extension);

    /** Rounds one channel to 'bits' with the chosen dither. Output is the
        integer sample value (e.g. -32768..32767 at 16-bit). Exposed for tests. */
    void quantise (const float* input, int numSamples, int bits, Dither, juce::uint32 seed, int* output);

    struct Result
    {
        juce::Array<juce::File> files;   // one per stem, same order as the input
        bool usedFloat = false;          // clipping: saved as 32-bit float WAV instead
        double loweredDb = 0.0;          // clipping: all stems turned down by this much (dB)
        Format format = Format::wav;     // what was actually written
        int bits = 24;                   // ditto (0 for MP3)
    };

    /** Folder for a track's stems: <root>/<track file name without extension><suffix>. */
    juce::File folderFor (const juce::File& root, const juce::File& track, const juce::String& suffix = {});

    /** Desktop/Q Stem, the default root (QSTEM_STEMS_DIR overrides it). */
    juce::File defaultRoot();

    /** "Vocals" for "vocals" etc. */
    juce::String displayName (const juce::String& sourceName);

    juce::Result save (const std::vector<juce::AudioBuffer<float>>& stems, const juce::StringArray& names,
                       double sampleRate, const juce::File& folder, const juce::String& trackName, Result& result,
                       const Options& options = {});
}
