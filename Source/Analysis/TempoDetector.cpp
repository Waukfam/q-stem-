#include "TempoDetector.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace
{
    constexpr double targetFrameRate = 172.0;   // onset envelope frames per second
    constexpr double minBpm          = 70.0;    // search range: covers hip-hop to drum & bass
    constexpr double maxBpm          = 180.0;
    constexpr double coarseStepBpm   = 0.1;
    constexpr double priorCentreBpm  = 125.0;   // gentle preference for dance tempos...
    constexpr double priorWidthOct   = 1.0;     // ...that only breaks half/double ties
    constexpr double maxAnalysisHz   = 11000.0; // ignore spectral flux above this
    constexpr double lowBandMaxHz    = 250.0;   // "kick band" used for the half/double decision
    constexpr float  doubleTimeRatio = 0.6f;    // kick pulse needed at 2x to prefer the faster tempo
    constexpr double threeTwoMinBpm  = 100.0;   // range where a 2/3-tempo (drum & bass) reading can happen
    constexpr double threeTwoMaxBpm  = 125.0;
    constexpr double threeTwoRatio   = 0.8;     // the 1.5x tempo must score at least this share of the winner
    constexpr int    coarseMultiples = 8;
    constexpr int    fineMultiples   = 32;

    struct Envelope
    {
        std::vector<float> values;      // full-band onset strength
        std::vector<float> lowBand;     // kick-band onset strength
        double framesPerSecond = 0.0;
    };

    /** Subtract a moving average (~0.5 s) and keep the positive part. */
    std::vector<float> highPass (const std::vector<float>& input, double framesPerSecond)
    {
        const auto n = (int) input.size();
        const auto halfWindow = juce::jmax (1, juce::roundToInt (0.25 * framesPerSecond));

        std::vector<double> prefix ((size_t) n + 1, 0.0);
        for (int i = 0; i < n; ++i)
            prefix[(size_t) i + 1] = prefix[(size_t) i] + input[(size_t) i];

        std::vector<float> output ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            const auto lo = juce::jmax (0, i - halfWindow);
            const auto hi = juce::jmin (n, i + halfWindow + 1);
            const auto mean = (prefix[(size_t) hi] - prefix[(size_t) lo]) / (hi - lo);
            output[(size_t) i] = juce::jmax (0.0f, (float) (input[(size_t) i] - mean));
        }

        return output;
    }

    /** Log-magnitude spectral flux, high-passed and half-wave rectified. */
    Envelope computeOnsetEnvelope (const float* mono, int numSamples, double sampleRate,
                                   const std::function<bool()>& shouldAbort)
    {
        Envelope env;

        const auto hop      = juce::jmax (1, juce::roundToInt (sampleRate / targetFrameRate));
        const auto fftOrder = juce::jlimit (9, 14, (int) std::ceil (std::log2 (sampleRate * 0.046)));
        const auto fftSize  = 1 << fftOrder;

        if (numSamples < fftSize + hop)
            return env;

        env.framesPerSecond = sampleRate / hop;

        juce::dsp::FFT fft (fftOrder);
        juce::dsp::WindowingFunction<float> window ((size_t) fftSize, juce::dsp::WindowingFunction<float>::hann, false);

        const auto maxBin    = juce::jmin (fftSize / 2, (int) (maxAnalysisHz * fftSize / sampleRate));
        const auto lowMaxBin = juce::jmax (1, (int) (lowBandMaxHz * fftSize / sampleRate));
        const auto numFrames = (numSamples - fftSize) / hop + 1;
        const auto magScale  = 2.0f / (float) fftSize;   // so a full-scale sine reads ~1.0

        std::vector<float> fftData ((size_t) fftSize * 2);
        std::vector<float> previous ((size_t) maxBin + 1, 0.0f);
        env.values.resize ((size_t) numFrames);
        env.lowBand.resize ((size_t) numFrames);

        for (int frame = 0; frame < numFrames; ++frame)
        {
            if ((frame & 511) == 0 && shouldAbort && shouldAbort())
                return {};

            std::fill (fftData.begin(), fftData.end(), 0.0f);
            std::copy_n (mono + (size_t) frame * (size_t) hop, fftSize, fftData.begin());
            window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
            fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

            float flux = 0.0f, lowFlux = 0.0f;
            for (int bin = 1; bin <= maxBin; ++bin)
            {
                const auto logMag = std::log1p (1000.0f * fftData[(size_t) bin] * magScale);
                const auto rise = juce::jmax (0.0f, logMag - previous[(size_t) bin]);
                flux += rise;
                if (bin <= lowMaxBin)
                    lowFlux += rise;
                previous[(size_t) bin] = logMag;
            }

            env.values[(size_t) frame]  = flux;
            env.lowBand[(size_t) frame] = lowFlux;
        }

        // The first frame has no "previous" to compare against.
        env.values[0] = 0.0f;
        env.lowBand[0] = 0.0f;

        env.values  = highPass (env.values,  env.framesPerSecond);
        env.lowBand = highPass (env.lowBand, env.framesPerSecond);
        return env;
    }

    /** Normalised autocorrelation (lag 0 == 1), computed with an FFT. */
    std::vector<float> autocorrelate (const std::vector<float>& signal)
    {
        const auto length = signal.size();
        if (length < 4)
            return {};

        const auto mean = std::accumulate (signal.begin(), signal.end(), 0.0) / (double) length;

        auto order = 1;
        while ((size_t (1) << order) < length * 2)
            ++order;

        const auto size = size_t (1) << order;
        juce::dsp::FFT fft (order);
        std::vector<float> data (size * 2, 0.0f);

        for (size_t i = 0; i < length; ++i)
            data[i] = (float) (signal[i] - mean);

        fft.performRealOnlyForwardTransform (data.data());

        // Power spectrum (Wiener-Khinchin): |X|^2, zero phase.
        for (size_t bin = 0; bin < size; ++bin)
        {
            const auto re = data[bin * 2];
            const auto im = data[bin * 2 + 1];
            data[bin * 2]     = re * re + im * im;
            data[bin * 2 + 1] = 0.0f;
        }

        fft.performRealOnlyInverseTransform (data.data());

        if (data[0] <= 0.0f)
            return {};   // silence or a constant signal

        std::vector<float> acf (length);
        const auto norm = 1.0f / data[0];
        for (size_t i = 0; i < length; ++i)
            acf[i] = data[i] * norm;

        return acf;
    }

    float acfAt (const std::vector<float>& acf, double lag) noexcept
    {
        const auto i = (size_t) lag;
        if (i + 1 >= acf.size())
            return 0.0f;

        const auto frac = (float) (lag - (double) i);
        return acf[i] + frac * (acf[i + 1] - acf[i]);
    }

    /** Average autocorrelation at 1..multiples beat periods. */
    double combScore (const std::vector<float>& acf, double framesPerSecond, double bpm, int multiples)
    {
        const auto period = 60.0 * framesPerSecond / bpm;
        double sum = 0.0;
        int count = 0;

        for (int k = 1; k <= multiples; ++k)
        {
            const auto lag = k * period;
            if (lag >= (double) acf.size() - 1.0)
                break;

            sum += acfAt (acf, lag);
            ++count;
        }

        return count > 0 ? sum / count : 0.0;
    }

    double tempoPrior (double bpm)
    {
        const auto octaves = std::log2 (bpm / priorCentreBpm) / priorWidthOct;
        return std::exp (-0.5 * octaves * octaves);
    }
}

//==============================================================================
TempoDetector::Result TempoDetector::analyse (const float* mono, int numSamples, double sampleRate,
                                              const std::function<bool()>& shouldAbort)
{
    Result result;

    if (mono == nullptr || sampleRate <= 0.0 || numSamples < (int) (minimumSeconds * sampleRate))
        return result;

    const auto env = computeOnsetEnvelope (mono, numSamples, sampleRate, shouldAbort);
    if (env.values.empty())
        return result;

    const auto acf = autocorrelate (env.values);
    if (acf.empty())
        return result;

    // ---- Coarse search -------------------------------------------------------
    std::vector<double> rawScores;
    double bestBpm = 0.0, bestWeighted = -1.0;

    for (auto bpm = minBpm; bpm <= maxBpm + 1e-9; bpm += coarseStepBpm)
    {
        const auto raw = combScore (acf, env.framesPerSecond, bpm, coarseMultiples);
        rawScores.push_back (raw);

        const auto weighted = raw * tempoPrior (bpm);
        if (weighted > bestWeighted)
        {
            bestWeighted = weighted;
            bestBpm = bpm;
        }
    }

    if (bestWeighted <= 0.0)
        return result;   // no periodicity at all

    // Top local maxima of the weighted score, at least 4 % apart (diagnostics).
    {
        std::vector<TempoDetector::Candidate> peaks;
        for (size_t i = 1; i + 1 < rawScores.size(); ++i)
        {
            const auto bpm = minBpm + (double) i * coarseStepBpm;
            const auto w  = rawScores[i]     * tempoPrior (bpm);
            const auto wl = rawScores[i - 1] * tempoPrior (bpm - coarseStepBpm);
            const auto wr = rawScores[i + 1] * tempoPrior (bpm + coarseStepBpm);
            if (w > 0.0 && w >= wl && w >= wr)
                peaks.push_back ({ bpm, w });
        }

        std::sort (peaks.begin(), peaks.end(), [] (const auto& a, const auto& b) { return a.score > b.score; });

        for (const auto& p : peaks)
        {
            const auto tooClose = std::any_of (result.candidates.begin(), result.candidates.end(),
                                               [&p] (const auto& c) { return std::abs (c.bpm - p.bpm) < 0.04 * p.bpm; });
            if (! tooClose)
                result.candidates.push_back ({ std::round (p.bpm * 10.0) / 10.0, p.score });
            if (result.candidates.size() >= 4)
                break;
        }
    }

    // ---- 2:3 check (drum & bass) -----------------------------------------
    // Syncopated drum & bass can score slightly higher at 2/3 of its tempo
    // (174 -> 116) than at the real one. When the tempo 1.5x faster scores
    // nearly as well, it's the real pulse. Measured on Darel's 1,687-track
    // library: fixes 80 tracks (all drum & bass), makes none worse.
    if (bestBpm >= threeTwoMinBpm && bestBpm <= threeTwoMaxBpm && ! result.candidates.empty())
    {
        const auto target = bestBpm * 1.5;
        for (const auto& c : result.candidates)
        {
            if (std::abs (c.bpm - target) <= 0.015 * target && c.score >= threeTwoRatio * bestWeighted)
            {
                bestBpm = c.bpm;
                break;
            }
        }
    }

    // ---- Half/double-time decision -----------------------------------------
    // The full-band comb can't tell a 140 BPM groove with claps on 2 and 4 from
    // a 70 BPM one (every 70 BPM peak is also a 140 BPM peak). The kick decides:
    // if the kick band pulses just as strongly at twice the tempo, go faster.
    if (const auto lowAcf = autocorrelate (env.lowBand); ! lowAcf.empty() && bestBpm * 2.0 <= maxBpm)
    {
        const auto slowPeriod = 60.0 * env.framesPerSecond / bestBpm;
        const auto atSlow = acfAt (lowAcf, slowPeriod);
        const auto atFast = acfAt (lowAcf, slowPeriod * 0.5);

        if (atSlow > 0.0f && atFast >= doubleTimeRatio * atSlow)
            bestBpm *= 2.0;
    }

    // ---- Fine refinement: more multiples = much finer tempo resolution -------
    auto refined = bestBpm;
    auto refinedScore = -1.0;

    for (auto bpm = bestBpm * 0.985; bpm <= bestBpm * 1.015; bpm += 0.005)
    {
        const auto score = combScore (acf, env.framesPerSecond, bpm, fineMultiples);
        if (score > refinedScore)
        {
            refinedScore = score;
            refined = bpm;
        }
    }

    const auto rounded = std::round (refined);
    result.bpm = std::abs (refined - rounded) <= snapToIntegerWithin ? rounded
                                                                     : std::round (refined * 10.0) / 10.0;

    // ---- Confidence: how far the winner stands above the typical score -------
    const auto mean = std::accumulate (rawScores.begin(), rawScores.end(), 0.0) / (double) rawScores.size();
    double variance = 0.0;
    for (auto s : rawScores)
        variance += (s - mean) * (s - mean);

    const auto stdDev = std::sqrt (variance / (double) rawScores.size());
    const auto bestRaw = combScore (acf, env.framesPerSecond, bestBpm, coarseMultiples);
    const auto z = stdDev > 0.0 ? (bestRaw - mean) / stdDev : 0.0;

    result.confidence = (float) juce::jlimit (0.0, 1.0, (z - 1.0) / 4.0);
    // Fast tempos (drum & bass, jungle) are shown at half speed: 174 -> 87.
    if (result.bpm >= halfTimeFrom - 1.0e-9)
        result.bpm /= 2.0;

    result.valid = true;
    return result;
}
