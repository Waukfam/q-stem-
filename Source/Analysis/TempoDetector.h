#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <vector>

/**
    Whole-track tempo (BPM) estimation, tuned for music with a steady tempo
    such as house, techno, hip-hop and pop.

    Method
      1. Onset-strength envelope: log-magnitude spectral flux (~172 frames/s).
      2. Autocorrelation of the envelope (via FFT).
      3. Every candidate tempo 60-200 BPM is scored by how strongly the
         envelope repeats at 1, 2, 3 ... 8 beat periods (a comb over the
         autocorrelation), weighted by a gentle prior around 120 BPM.
      4. The winner is refined to 0.01 BPM using up to 32 beat periods, then
         snapped to the nearest whole BPM when within 0.1 (producers almost
         always work at whole-number tempos).

    The half/double-time ambiguity is musical, not a bug: the UI offers
    1/2x and 2x buttons for that.
*/
namespace TempoDetector
{
    struct Candidate
    {
        double bpm = 0.0;
        double score = 0.0;          // comb score x tempo prior
    };

    struct Result
    {
        bool   valid = false;
        double bpm = 0.0;
        float  confidence = 0.0f;    // 0..1, how clearly the winner stood out

        /** The strongest competing tempos (best first), for diagnostics. */
        std::vector<Candidate> candidates;
    };

    /** Shortest audio we'll attempt (seconds). */
    constexpr double minimumSeconds = 8.0;

    /** @param mono         mono samples
        @param numSamples   number of samples
        @param sampleRate   sample rate in Hz
        @param shouldAbort  optional; return true to cancel early          */
    Result analyse (const float* mono, int numSamples, double sampleRate,
                    const std::function<bool()>& shouldAbort = {});

    /** Snaps to a whole BPM when within this distance. */
    constexpr double snapToIntegerWithin = 0.1;

    /** Tempos at or above this are reported at half speed: drum & bass reads
        87 rather than 174, trap and dubstep 70-80 rather than 140-160. That's
        how Darel's library is tagged: from 140 BPM up, most tags are the half
        tempo. Measured on his 3,194 tagged tracks, 140 gives the best
        agreement (89.9%, vs 83.3% halving only from 160). The 2x button in
        the app shows the full tempo. */
    constexpr double halfTimeFrom = 140.0;
}
