#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>

/**
    Decodes WAV, AIFF, FLAC and MP3 into memory.

    Always returns stereo (mono files are duplicated, extra channels beyond
    two are folded in) so playback and later stem separation have one shape
    to deal with. Reads in chunks so a long decode can be cancelled.
*/
namespace AudioFileLoader
{
    struct LoadedAudio
    {
        juce::AudioBuffer<float> stereo;      // 2 channels
        double       sampleRate = 0.0;
        int          sourceChannels = 0;
        int          bitsPerSample = 0;      // 0 for compressed formats
        juce::String formatName;             // e.g. "WAV file", "MP3 file"

        double lengthSeconds() const noexcept
        {
            return sampleRate > 0.0 ? stereo.getNumSamples() / sampleRate : 0.0;
        }
    };

    /** Longest file we'll load (memory guard): 15 minutes, which covers
        extended mixes while keeping memory use reasonable inside a DAW. */
    constexpr double maxSeconds = 15.0 * 60.0;

    /** File extensions offered in the Open dialog and accepted on drop. */
    juce::String supportedWildcard();   // "*.wav;*.aif;*.aiff;*.flac;*.mp3"
    bool isSupportedFile (const juce::File&);

    /** One shared, ready-to-use format manager (WAV, AIFF, FLAC, MP3). */
    juce::AudioFormatManager& formatManager();

    /** Decode a file. Returns an error the UI can show as-is on failure.
        Safe to call from any thread. */
    juce::Result load (const juce::File& file, LoadedAudio& result,
                       const std::function<bool()>& shouldAbort = {});
}
