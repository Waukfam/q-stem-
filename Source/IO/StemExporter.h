#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <vector>

/**
    Saves separated stems as audio files, ready to drag into a DAW.

      <folder>/<track name> - Vocals.wav   (and Drums, Bass, Other)

    - Same sample rate and length as the original, so stems line up with it
      sample for sample when dropped at the start of a DAW track.
    - 24-bit WAV. If any stem would clip (stems can peak above the original
      mix, because their sum partly cancels out), all stems are written as
      32-bit float WAV instead, so nothing is clipped and they still sum.
    - Each file is written to a temporary name and then moved into place, so
      a failed or cancelled save never leaves a half-written stem behind.
      If the old file can't be replaced (e.g. a DAW has it open), the new one
      gets a numbered name instead.
*/
namespace StemExporter
{
    struct Result
    {
        juce::Array<juce::File> files;   // one per stem, same order as the input
        bool usedFloat = false;
    };

    /** Folder for a track's stems: <root>/<track file name without extension>. */
    juce::File folderFor (const juce::File& root, const juce::File& track);

    /** Desktop/Q Stem, the default root (QSTEM_STEMS_DIR overrides it). */
    juce::File defaultRoot();

    /** "Vocals" for "vocals" etc. */
    juce::String displayName (const juce::String& sourceName);

    juce::Result save (const std::vector<juce::AudioBuffer<float>>& stems, const juce::StringArray& names,
                       double sampleRate, const juce::File& folder, const juce::String& trackName, Result& result);
}
