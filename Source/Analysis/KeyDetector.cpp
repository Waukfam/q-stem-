#include "KeyDetector.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
    constexpr double minFrequency    = 55.0;     // A1
    constexpr double maxFrequency    = 2100.0;   // ~C7
    constexpr double targetBinHz     = 1.4;      // frequency resolution we want
    constexpr float  peakOverMean    = 2.0f;     // a peak must beat the frame's mean by this
    constexpr double twoPi           = juce::MathConstants<double>::twoPi;

    // Key templates, index 0 = tonic. Values from the published profiles.
    // Temperley (2005, Kostka-Payne corpus).
    constexpr std::array<double, 12> temperleyMajor { 0.748, 0.060, 0.488, 0.082, 0.670, 0.460, 0.096, 0.715, 0.104, 0.366, 0.057, 0.400 };
    constexpr std::array<double, 12> temperleyMinor { 0.712, 0.084, 0.474, 0.618, 0.049, 0.460, 0.105, 0.747, 0.404, 0.067, 0.133, 0.330 };
    // Krumhansl & Kessler (1982) probe-tone ratings.
    constexpr std::array<double, 12> krumhanslMajor { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    constexpr std::array<double, 12> krumhanslMinor { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    struct Peak
    {
        float midi;        // fractional MIDI note number
        float amplitude;   // compressed magnitude
    };

    double pearson (const std::array<float, 12>& chroma, int tonic, const std::array<double, 12>& profile)
    {
        double meanC = 0.0, meanP = 0.0;
        for (int i = 0; i < 12; ++i)
        {
            meanC += chroma[(size_t) ((tonic + i) % 12)];
            meanP += profile[(size_t) i];
        }
        meanC /= 12.0;
        meanP /= 12.0;

        double num = 0.0, denC = 0.0, denP = 0.0;
        for (int i = 0; i < 12; ++i)
        {
            const auto c = chroma[(size_t) ((tonic + i) % 12)] - meanC;
            const auto p = profile[(size_t) i] - meanP;
            num  += c * p;
            denC += c * c;
            denP += p * p;
        }

        const auto den = std::sqrt (denC * denP);
        return den > 0.0 ? num / den : 0.0;
    }

    struct Ranked
    {
        MusicalKey best, second;
        double bestScore = -2.0, secondScore = -2.0;
    };

    Ranked rankKeys (const std::array<float, 12>& chroma, KeyDetector::Profile profile)
    {
        const auto& major = profile == KeyDetector::Profile::temperley ? temperleyMajor : krumhanslMajor;
        const auto& minor = profile == KeyDetector::Profile::temperley ? temperleyMinor : krumhanslMinor;

        Ranked r;
        auto consider = [&r] (MusicalKey key, double score)
        {
            if (score > r.bestScore)
            {
                r.second = r.best;  r.secondScore = r.bestScore;
                r.best   = key;     r.bestScore   = score;
            }
            else if (score > r.secondScore)
            {
                r.second = key;     r.secondScore = score;
            }
        };

        for (int tonic = 0; tonic < 12; ++tonic)
        {
            consider (MusicalKey (tonic, MusicalKey::Mode::major), pearson (chroma, tonic, major));
            consider (MusicalKey (tonic, MusicalKey::Mode::minor), pearson (chroma, tonic, minor));
        }

        return r;
    }

    KeyDetector::Profile otherProfile (KeyDetector::Profile p)
    {
        return p == KeyDetector::Profile::temperley ? KeyDetector::Profile::krumhansl
                                                    : KeyDetector::Profile::temperley;
    }
}

//==============================================================================
KeyDetector::Result KeyDetector::classifyChroma (const std::array<float, 12>& chroma, Profile profile)
{
    Result result;
    result.chroma = chroma;

    auto total = 0.0f;
    for (auto c : chroma)
        total += c;

    if (total <= 0.0f)
        return result;   // no tonal content

    const auto ranked = rankKeys (chroma, profile);

    result.key         = ranked.best;
    result.correlation = (float) ranked.bestScore;
    result.confidence  = (float) juce::jlimit (0.0, 1.0, (ranked.bestScore - ranked.secondScore) * 5.0);
    result.alternativeKey = rankKeys (chroma, otherProfile (profile)).best;
    result.valid = ranked.bestScore > 0.0;
    return result;
}

KeyDetector::Result KeyDetector::analyse (const float* mono, int numSamples, double sampleRate,
                                          Profile profile, const std::function<bool()>& shouldAbort)
{
    if (mono == nullptr || sampleRate <= 0.0 || numSamples < (int) (minimumSeconds * sampleRate))
        return {};

    // ---- 1. Spectral peaks ---------------------------------------------------
    const auto fftOrder = juce::jlimit (13, 17, (int) std::ceil (std::log2 (sampleRate / targetBinHz)));
    const auto fftSize  = 1 << fftOrder;
    const auto hop      = fftSize / 4;

    if (numSamples < fftSize)
        return {};

    juce::dsp::FFT fft (fftOrder);
    juce::dsp::WindowingFunction<float> window ((size_t) fftSize, juce::dsp::WindowingFunction<float>::hann, false);

    const auto binHz    = sampleRate / fftSize;
    const auto firstBin = juce::jmax (2, (int) std::floor (minFrequency / binHz));
    const auto lastBin  = juce::jmin (fftSize / 2 - 2, (int) std::ceil (maxFrequency / binHz));
    const auto numFrames = (numSamples - fftSize) / hop + 1;

    std::vector<float> fftData ((size_t) fftSize * 2);
    std::vector<Peak> peaks;
    std::vector<size_t> frameStarts;   // index into peaks where each frame begins
    peaks.reserve ((size_t) numFrames * 64);
    frameStarts.reserve ((size_t) numFrames + 1);

    for (int frame = 0; frame < numFrames; ++frame)
    {
        if ((frame & 31) == 0 && shouldAbort && shouldAbort())
            return {};

        frameStarts.push_back (peaks.size());

        std::fill (fftData.begin(), fftData.end(), 0.0f);
        std::copy_n (mono + (size_t) frame * (size_t) hop, fftSize, fftData.begin());
        window.multiplyWithWindowingTable (fftData.data(), (size_t) fftSize);
        fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

        const auto* mag = fftData.data();

        double sum = 0.0;
        for (int b = firstBin; b <= lastBin; ++b)
            sum += mag[b];

        const auto mean = (float) (sum / (lastBin - firstBin + 1));
        if (mean <= 1.0e-9f)
            continue;   // silent frame

        const auto threshold = mean * peakOverMean;

        for (int b = firstBin; b <= lastBin; ++b)
        {
            const auto m = mag[b];
            if (m < threshold || m <= mag[b - 1] || m < mag[b + 1] || m <= mag[b - 2] || m < mag[b + 2])
                continue;

            // Parabolic interpolation on log magnitude for a sub-bin frequency.
            const auto a = std::log (mag[b - 1] + 1.0e-12f);
            const auto c = std::log (mag[b + 1] + 1.0e-12f);
            const auto bm = std::log (m + 1.0e-12f);
            const auto denom = a - 2.0f * bm + c;
            const auto offset = std::abs (denom) > 1.0e-12f ? 0.5f * (a - c) / denom : 0.0f;

            const auto freq = (b + juce::jlimit (-0.5f, 0.5f, offset)) * binHz;
            const auto midi = (float) (69.0 + 12.0 * std::log2 (freq / 440.0));

            // Square-root compression: loud parts still count more, but a
            // single loud stab can't outweigh the rest of the track.
            peaks.push_back ({ midi, std::sqrt (m / mean) });
        }
    }

    frameStarts.push_back (peaks.size());

    if (peaks.empty())
        return {};

    // ---- 2. Tuning: weighted circular mean of each peak's offset from the grid
    double sx = 0.0, sy = 0.0;
    for (const auto& p : peaks)
    {
        const auto angle = twoPi * (p.midi - std::round (p.midi));
        sx += p.amplitude * std::cos (angle);
        sy += p.amplitude * std::sin (angle);
    }

    const auto tuningSemitones = std::atan2 (sy, sx) / twoPi;   // -0.5..0.5

    // ---- 3. Chroma -----------------------------------------------------------
    std::array<float, 12> chroma {};

    for (size_t f = 0; f + 1 < frameStarts.size(); ++f)
    {
        std::array<float, 12> frameChroma {};

        for (auto i = frameStarts[f]; i < frameStarts[f + 1]; ++i)
        {
            const auto m = peaks[i].midi - tuningSemitones;
            const auto nearest = std::round (m);
            const auto deviation = m - nearest;                          // -0.5..0.5
            const auto weight = std::cos (juce::MathConstants<double>::pi * deviation);
            const auto pc = ((int) nearest % 12 + 12) % 12;

            frameChroma[(size_t) pc] += (float) (weight * weight) * peaks[i].amplitude;
        }

        for (int pc = 0; pc < 12; ++pc)
            chroma[(size_t) pc] += frameChroma[(size_t) pc];
    }

    const auto maxValue = *std::max_element (chroma.begin(), chroma.end());
    if (maxValue <= 0.0f)
        return {};

    for (auto& c : chroma)
        c /= maxValue;

    // ---- 4. Match against key templates -------------------------------------
    auto result = classifyChroma (chroma, profile);
    result.tuningCents = tuningSemitones * 100.0;
    return result;
}
