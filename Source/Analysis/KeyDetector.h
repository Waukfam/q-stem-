#pragma once

#include "MusicalKey.h"
#include <array>
#include <functional>

/**
    Whole-track key estimation.

    Method (default, "spectrum")
      1. High-resolution spectrum (~1.4 Hz bins) every ~0.19 s, summed into
         semitone bands at the track's own tuning (estimated from its
         strongest spectral peaks, e.g. A = 438 Hz).
      2. Whitening: each semitone's local average (an octave around it) is
         subtracted, so broadband sound (hats, claps, the kick's pitch sweep)
         cancels out and notes stand out. Counting energy rather than
         individual peaks matters with rhythmic music: short, repeated notes
         smear into many small side peaks that would otherwise each count.
      3. Overtones removed: each note's 3rd, 5th, 6th, 7th... harmonics are
         subtracted from the semitones above it. Left in, a bass note's 5th
         harmonic (its major third) makes minor tracks look major. Octave
         harmonics stay: same note name.
      4. Everything below ~90 Hz is ignored for the note count. That's where
         kick drums live, usually tuned to a note of their own, which drags
         the result towards the kick's pitch. Bass notes still count through
         their octave harmonics.
      5. Strong compression per band per frame (4th root), so sustained parts
         across the whole track outweigh a few loud moments.
      6. Fold into a 12-bin chroma (pitch-class) profile and correlate with
         all 24 rotated key templates.

    On synthetic tech-house grooves (minor keys, untuned kicks, saw bass)
    this scores 97/108 exact vs 35/108 for the v0.1.0 peak-counting method.

    Two template sets are evaluated so we can compare them against a real
    library: Krumhansl-Kessler (default) and Temperley. Krumhansl-Kessler
    handles natural-minor (Aeolian) progressions such as i-VI-VII, which are
    everywhere in house and EDM; Temperley's minor template expects the
    harmonic-minor leading tone and tends to call those tracks the relative
    major instead.
*/
namespace KeyDetector
{
    enum class Profile { krumhansl, temperley };

    struct Result
    {
        bool       valid = false;
        MusicalKey key;
        float      confidence = 0.0f;      // 0..1, margin over the runner-up key
        float      correlation = 0.0f;     // template match, -1..1
        double     tuningCents = 0.0;      // estimated deviation from A440
        std::array<float, 12> chroma {};   // normalised pitch-class profile (C..B)

        MusicalKey alternativeKey;         // best key under the other profile
    };

    constexpr double minimumSeconds = 5.0;

    /** Tuning knobs. The defaults are what the app uses; tests sweep them. */
    enum class Method
    {
        peaks,      // count spectral peaks (v0.1.0)
        spectrum    // sum all spectral energy per semitone, whitened (v0.1.1)
    };

    struct Settings
    {
        Method  method           = Method::spectrum;
        Profile profile          = Profile::krumhansl;
        double  detectMinHz      = 35.0;     // lowest peak used to recognise overtones
        double  chromaMinHz      = 90.0;     // lowest peak that counts as a note
        double  maxHz            = 2100.0;   // highest peak considered
        int     maxPeaksPerFrame = 48;       // strongest peaks kept per frame
        bool    removeOvertones  = true;
        float   overtoneWeight   = 0.1f;     // weight left on a non-octave overtone
        float   peakThreshold    = 2.0f;     // a peak must exceed the frame mean by this factor
        float   amplitudeExponent = 0.5f;    // peak weight = (magnitude / frame mean) ^ this

        // Spectrum method
        int     whitenSemitones  = 6;        // local-mean window (each side) removed from each semitone
        float   overtoneSubtract = 3.0f;     // how much of a note's expected (1/h) overtones to remove
        float   spectrumExponent = 0.25f;    // compression of each semitone's energy per frame
    };

    Result analyse (const float* mono, int numSamples, double sampleRate,
                    const Settings& settings,
                    const std::function<bool()>& shouldAbort = {});

    inline Result analyse (const float* mono, int numSamples, double sampleRate,
                           const std::function<bool()>& shouldAbort = {})
    {
        return analyse (mono, numSamples, sampleRate, Settings{}, shouldAbort);
    }

    /** Score a chroma vector against all 24 keys with the given templates. */
    Result classifyChroma (const std::array<float, 12>& chroma, Profile profile);
}
