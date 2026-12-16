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
      6. Fold into a 12-bin chroma (pitch-class) profile, compress it
         (square root) and correlate it with all 24 rotated key templates.

    Classifier (v0.1.4): a model trained on Darel's full library of 3,190
    tagged tracks (house, drum & bass, hip-hop, R&B, pop). In 5-fold
    cross-validation it matched the tags on 61.5% of tracks (MIREX 0.712),
    against 58.2% for the v0.1.3 templates and 44.8% for textbook
    Krumhansl-Kessler on the same tracks. Its confidence is well calibrated:
    "high" answers (>= 0.75) matched 83% of the time. Template profiles
    (library, Krumhansl, Temperley) remain available through Settings.

    On synthetic tech-house grooves (minor keys, untuned kicks, saw bass)
    the detector scores 99/108 exact.
*/
namespace KeyDetector
{
    enum class Profile
    {
        trained,      // trained model on Darel's full library (default since v0.1.4)
        library,      // templates fitted to the House folder (v0.1.3)
        krumhansl,    // Krumhansl & Kessler (1982), the v0.1.1-v0.1.2 default
        temperley     // Temperley (2005)
    };

    /** Margin over the runner-up key that counts as full confidence. */
    constexpr double confidenceFullMargin = 0.15;          // template profiles (correlation units)
    constexpr double trainedConfidenceFullMargin = 2.0;    // trained model (logit units)

    struct Result
    {
        bool       valid = false;
        MusicalKey key;
        float      confidence = 0.0f;      // 0..1, margin over the runner-up key
        float      correlation = 0.0f;     // template match, -1..1
        double     tuningCents = 0.0;      // estimated deviation from A440
        std::array<float, 12> chroma {};   // normalised pitch-class profile (C..B)

        MusicalKey alternativeKey;         // previous release's answer, for reports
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
        Profile profile          = Profile::trained;
        double  minorBias        = 0.0;      // extra score for minor keys (the trained model has its own calibration;
                                             // use 0.15 with Profile::library)
        double  chromaPower      = 0.5;      // chroma compression before matching templates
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

    /** Score a chroma vector against all 24 keys. */
    Result classifyChroma (const std::array<float, 12>& chroma, const Settings& settings = {});
}
