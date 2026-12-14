#pragma once

#include "MusicalKey.h"
#include <array>
#include <functional>

/**
    Whole-track key estimation.

    Method
      1. High-resolution spectrum (~1.4 Hz bins) every ~0.19 s.
      2. Keep only spectral peaks between 55 Hz and 2.1 kHz. Tonal sounds
         (bass, chords, leads, vocals) make sharp peaks; drums and noise are
         broadband, so peak-picking largely ignores them.
      3. Estimate the track's tuning (e.g. A = 438 Hz) from where those peaks
         sit relative to equal temperament, and correct for it.
      4. Fold the peaks into a 12-bin chroma (pitch-class) profile.
      5. Correlate the profile with all 24 rotated key templates and pick the
         best match.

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

    Result analyse (const float* mono, int numSamples, double sampleRate,
                    Profile profile = Profile::krumhansl,
                    const std::function<bool()>& shouldAbort = {});

    /** Score a chroma vector against all 24 keys with the given templates. */
    Result classifyChroma (const std::array<float, 12>& chroma, Profile profile);
}
