#include "KeyDetector.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
    constexpr double targetBinHz     = 1.4;      // frequency resolution we want
    constexpr double overtoneCents   = 30.0;     // how close to an exact multiple counts as an overtone
    constexpr double twoPi           = juce::MathConstants<double>::twoPi;

    // Key templates, index 0 = tonic. Values from the published profiles.
    // Temperley (2005, Kostka-Payne corpus).
    constexpr std::array<double, 12> temperleyMajor { 0.748, 0.060, 0.488, 0.082, 0.670, 0.460, 0.096, 0.715, 0.104, 0.366, 0.057, 0.400 };
    constexpr std::array<double, 12> temperleyMinor { 0.712, 0.084, 0.474, 0.618, 0.049, 0.460, 0.105, 0.747, 0.404, 0.067, 0.133, 0.330 };
    // Fitted to Darel's library (v0.1.3): the average chroma (each value
    // square-rooted) of 1,687 tracks, rotated to their tagged tonic, split by
    // mode (1,618 minor, 69 major). Used with a minor bias of 0.15 they matched
    // the library's tags on 60.7% of tracks in 5-fold cross-validation, against
    // 45.4% for Krumhansl-Kessler (see Tests/KeyTemplateParity.cpp).
    constexpr std::array<double, 12> libraryMajor { 0.1275, 0.0646, 0.0863, 0.0626, 0.0949, 0.0863, 0.0661, 0.1076, 0.0694, 0.0951, 0.0622, 0.0773 };
    constexpr std::array<double, 12> libraryMinor { 0.1119, 0.0729, 0.0849, 0.0952, 0.0731, 0.0873, 0.0713, 0.1005, 0.0789, 0.0687, 0.0827, 0.0727 };
    // Trained key model (v0.1.4), fitted on Darel's full library: 3,190 tagged
    // tracks (house, drum & bass, hip-hop, R&B, pop...). For each candidate
    // tonic the chroma is rotated to it, square-rooted and standardised (z),
    // then scored as w . [z, 0.3 * z_i * z_j for i <= j] + offset, separately
    // for major and minor. Trained as a 24-way logistic regression; the
    // offsets include a +1.0 major calibration so major keys are predicted
    // about as often as they occur in the tags (5.7% vs 6.3%).
    // 5-fold cross-validation: 61.5% exact (MIREX 0.712), vs 58.2% for the
    // v0.1.3 library templates on the same 3,190 tracks.
    constexpr std::array<double, 90> trainedMajorWeights { 1.192271, -0.360359, -0.004471, -0.512911, 0.277689, 0.014130, -0.139640, 0.675330, -0.280676, 0.093876, -0.551072, -0.404168, 0.601183, -0.388100, 0.134357, -0.246521, 0.286600, -0.100155, -0.058763, 0.532270, -0.187879, 0.221609, -0.491251, -0.303350, -0.129414, -0.051172, 0.269751, -0.238194, 0.156709, 0.312872, -0.133933, 0.113580, -0.005561, 0.283783, -0.190321, -0.104162, 0.196870, 0.080329, -0.066330, -0.192974, 0.102812, -0.130232, -0.043848, -0.045140, 0.119489, -0.347117, -0.143588, -0.089721, 0.112297, -0.141647, 0.022971, 0.028162, 0.116368, 0.222176, -0.350967, -0.059648, 0.018706, 0.347550, 0.064868, -0.006004, 0.023366, -0.023019, -0.331060, -0.060059, 0.019259, 0.220627, 0.135105, -0.023149, 0.198420, -0.364426, -0.234384, 0.251666, -0.123773, 0.216367, 0.122470, -0.162742, -0.217987, 0.104449, -0.346030, 0.130381, -0.267298, -0.012779, 0.066101, 0.076359, -0.412384, 0.055304, 0.059719, 0.030494, 0.113787, -0.526112 };
    constexpr std::array<double, 90> trainedMinorWeights { 1.013919, -0.329863, -0.083135, 0.463885, -0.440439, -0.131519, -0.263425, 0.726742, 0.006838, -0.495020, -0.162984, -0.304999, 0.746949, -0.137745, 0.199668, -0.126961, -0.282274, 0.237053, 0.057401, 0.140007, -0.357977, -0.241442, 0.062434, -0.297114, 0.282549, 0.195215, -0.293696, 0.330993, -0.147874, 0.222545, -0.204762, -0.461303, 0.409708, -0.442378, 0.246749, -0.198659, 0.339014, -0.344934, 0.168994, -0.031221, -0.402753, 0.212956, -0.334540, 0.151421, 0.044839, 0.202490, 0.104003, 0.022297, -0.177035, 0.230446, -0.257430, 0.202462, -0.122557, -0.123033, 0.087991, -0.302011, 0.141871, -0.019126, 0.390853, -0.069145, -0.053403, 0.015182, 0.112665, 0.100095, 0.471626, -0.271418, -0.209268, -0.040487, -0.141674, 0.402429, -0.173743, -0.269810, 0.086214, -0.305004, -0.053742, 0.179982, 0.305052, -0.217948, 0.056004, -0.364784, 0.188405, 0.449501, -0.159276, 0.230447, -0.091465, 0.107946, -0.092024, 0.330407, 0.414893, 0.120261 };
    constexpr double trainedMajorOffset = 0.260842;   // includes +1.0 major calibration
    constexpr double trainedMinorOffset = 0.739158;

    // Krumhansl & Kessler (1982) probe-tone ratings.
    constexpr std::array<double, 12> krumhanslMajor { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    constexpr std::array<double, 12> krumhanslMinor { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    struct Peak
    {
        float midi;        // fractional MIDI note number
        float amplitude;   // compressed magnitude
    };

    struct RawPeak
    {
        double frequency;
        float  magnitude;
        float  weight;     // 1 = a note; overtoneWeight = an overtone of a lower note
    };

    /** Marks peaks that are non-octave overtones of a lower peak. 'frame' is
        sorted by frequency. The lower peak must be reasonably strong compared
        to the candidate, as a real fundamental would be. */
    void markOvertones (std::vector<RawPeak>& frame, float overtoneWeight)
    {
        for (size_t i = 1; i < frame.size(); ++i)
        {
            for (size_t j = 0; j < i; ++j)
            {
                if (frame[j].weight < 1.0f || frame[j].magnitude < 0.25f * frame[i].magnitude)
                    continue;   // only true notes, of comparable strength, can own overtones

                const auto ratio = frame[i].frequency / frame[j].frequency;
                const auto h = std::round (ratio);
                if (h < 2.0 || h > 16.0)
                    continue;

                const auto cents = 1200.0 * std::abs (std::log2 (ratio / h));
                if (cents > overtoneCents)
                    continue;

                // 2x, 4x, 8x, 16x are the same note an octave up: keep them.
                const auto harmonic = (int) h;
                const auto isOctave = (harmonic & (harmonic - 1)) == 0;
                if (! isOctave)
                    frame[i].weight = overtoneWeight;

                break;
            }
        }
    }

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

    /** Trained-model features for the chroma rotated to 'tonic'. */
    std::array<double, 90> trainedFeatures (const std::array<float, 12>& chroma, int tonic)
    {
        std::array<double, 12> z {};
        double mean = 0.0;
        for (int i = 0; i < 12; ++i)
        {
            z[(size_t) i] = std::sqrt (juce::jmax (0.0, (double) chroma[(size_t) ((tonic + i) % 12)]));
            mean += z[(size_t) i];
        }
        mean /= 12.0;

        double variance = 0.0;
        for (auto v : z)
            variance += (v - mean) * (v - mean);
        const auto stdDev = std::sqrt (variance / 12.0) + 1.0e-9;

        for (auto& v : z)
            v = (v - mean) / stdDev;

        std::array<double, 90> f {};
        size_t n = 0;
        for (auto v : z)
            f[n++] = v;
        for (int i = 0; i < 12; ++i)
            for (int j = i; j < 12; ++j)
                f[n++] = 0.3 * z[(size_t) i] * z[(size_t) j];

        return f;
    }

    double dot (const std::array<double, 90>& a, const std::array<double, 90>& b)
    {
        double sum = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
            sum += a[i] * b[i];
        return sum;
    }

    Ranked rankKeys (const std::array<float, 12>& rawChroma, KeyDetector::Profile profile,
                     double minorBias, double chromaPower)
    {
        if (profile == KeyDetector::Profile::trained)
        {
            Ranked r;
            auto consider = [&r] (MusicalKey key, double score)
            {
                if (score > r.bestScore)      { r.second = r.best; r.secondScore = r.bestScore; r.best = key; r.bestScore = score; }
                else if (score > r.secondScore) { r.second = key; r.secondScore = score; }
            };

            // Same input the model was trained on: chroma scaled so its maximum is 1.
            auto chroma = rawChroma;
            const auto maxValue = *std::max_element (chroma.begin(), chroma.end());
            if (maxValue > 0.0f)
                for (auto& c : chroma)
                    c /= maxValue;

            for (int tonic = 0; tonic < 12; ++tonic)
            {
                const auto f = trainedFeatures (chroma, tonic);
                consider (MusicalKey (tonic, MusicalKey::Mode::major), dot (trainedMajorWeights, f) + trainedMajorOffset);
                consider (MusicalKey (tonic, MusicalKey::Mode::minor), dot (trainedMinorWeights, f) + trainedMinorOffset + minorBias);
            }

            return r;
        }

        const auto* major = &krumhanslMajor;
        const auto* minor = &krumhanslMinor;
        if (profile == KeyDetector::Profile::temperley) { major = &temperleyMajor; minor = &temperleyMinor; }
        if (profile == KeyDetector::Profile::library)   { major = &libraryMajor;   minor = &libraryMinor; }

        // Compress the chroma the same way the library templates were built.
        std::array<float, 12> chroma {};
        for (size_t i = 0; i < 12; ++i)
            chroma[i] = (float) std::pow (juce::jmax (0.0f, rawChroma[i]), chromaPower);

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
            consider (MusicalKey (tonic, MusicalKey::Mode::major), pearson (chroma, tonic, *major));
            consider (MusicalKey (tonic, MusicalKey::Mode::minor), pearson (chroma, tonic, *minor) + minorBias);
        }

        return r;
    }
}

//==============================================================================
KeyDetector::Result KeyDetector::classifyChroma (const std::array<float, 12>& chroma, const Settings& settings)
{
    Result result;
    result.chroma = chroma;

    auto total = 0.0f;
    for (auto c : chroma)
        total += c;

    if (total <= 0.0f)
        return result;   // no tonal content

    const auto ranked = rankKeys (chroma, settings.profile, settings.minorBias, settings.chromaPower);

    result.key         = ranked.best;
    result.correlation = (float) ranked.bestScore;

    // Margin over the runner-up, scaled to 0..1. Trained model on Darel's
    // library (cross-validated): margin >= 1.5 (confidence >= 0.75) was right
    // 83% of the time, 0.5-1.5 about 60%, below 0.5 about 37%.
    const auto fullMargin = settings.profile == Profile::trained ? trainedConfidenceFullMargin : confidenceFullMargin;
    result.confidence = (float) juce::jlimit (0.0, 1.0, (ranked.bestScore - ranked.secondScore) / fullMargin);

    // For comparison in reports: the previous release's method.
    switch (settings.profile)
    {
        case Profile::trained:   result.alternativeKey = rankKeys (chroma, Profile::library, 0.15, 0.5).best;  break;
        case Profile::library:   result.alternativeKey = rankKeys (chroma, Profile::krumhansl, 0.0, 1.0).best; break;
        case Profile::krumhansl:
        case Profile::temperley: result.alternativeKey = rankKeys (chroma, Profile::temperley, 0.0, 1.0).best; break;
    }

    // Templates are correlations (a real match is > 0); the trained model's
    // scores have no fixed zero, so any non-silent chroma gives a key.
    result.valid = settings.profile == Profile::trained || ranked.bestScore > 0.0;
    return result;
}

KeyDetector::Result KeyDetector::analyse (const float* mono, int numSamples, double sampleRate,
                                          const Settings& settings, const std::function<bool()>& shouldAbort)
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
    const auto firstBin = juce::jmax (2, (int) std::floor (settings.detectMinHz / binHz));
    const auto lastBin  = juce::jmin (fftSize / 2 - 2, (int) std::ceil (settings.maxHz / binHz));
    const auto numFrames = (numSamples - fftSize) / hop + 1;

    // Fine log-frequency grid for the spectrum method: 10 bands per semitone
    // from MIDI 23 (~31 Hz) to 100 (~2.6 kHz), filled from every FFT bin.
    constexpr int fineLowMidi = 23, fineHighMidi = 100, finePerSemitone = 10;
    constexpr int numFine = (fineHighMidi - fineLowMidi) * finePerSemitone;
    const auto useSpectrum = settings.method == Method::spectrum;

    std::vector<int> binToFine ((size_t) lastBin + 1, -1);
    for (int b = firstBin; b <= lastBin; ++b)
    {
        const auto midi = 69.0 + 12.0 * std::log2 (b * binHz / 440.0);
        const auto index = (int) std::lround ((midi - fineLowMidi) * finePerSemitone);
        if (index >= 0 && index < numFine)
            binToFine[(size_t) b] = index;
    }

    std::vector<float> fineFrames;   // numFrames x numFine
    if (useSpectrum)
        fineFrames.assign ((size_t) numFrames * numFine, 0.0f);

    std::vector<float> fftData ((size_t) fftSize * 2);
    std::vector<RawPeak> framePeaks;
    std::vector<Peak> peaks;
    std::vector<size_t> frameStarts;   // index into peaks where each frame begins
    peaks.reserve ((size_t) numFrames * (size_t) settings.maxPeaksPerFrame);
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

        if (useSpectrum)
        {
            auto* fine = fineFrames.data() + (size_t) frame * numFine;
            for (int b = firstBin; b <= lastBin; ++b)
                if (const auto index = binToFine[(size_t) b]; index >= 0)
                    fine[index] += mag[b];
        }

        const auto threshold = mean * settings.peakThreshold;
        framePeaks.clear();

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

            framePeaks.push_back ({ (b + juce::jlimit (-0.5f, 0.5f, offset)) * binHz, m / mean, 1.0f });
        }

        // Keep only the strongest peaks (the rest is mostly noise), in frequency order.
        if ((int) framePeaks.size() > settings.maxPeaksPerFrame)
        {
            std::nth_element (framePeaks.begin(), framePeaks.begin() + settings.maxPeaksPerFrame, framePeaks.end(),
                              [] (const RawPeak& x, const RawPeak& y) { return x.magnitude > y.magnitude; });
            framePeaks.resize ((size_t) settings.maxPeaksPerFrame);
            std::sort (framePeaks.begin(), framePeaks.end(),
                       [] (const RawPeak& x, const RawPeak& y) { return x.frequency < y.frequency; });
        }

        if (settings.removeOvertones)
            markOvertones (framePeaks, settings.overtoneWeight);

        for (const auto& p : framePeaks)
        {
            if (p.frequency < settings.chromaMinHz)
                continue;   // kick-drum territory: used above to find overtones, not counted as notes

            const auto midi = (float) (69.0 + 12.0 * std::log2 (p.frequency / 440.0));

            // Compressed weight: loud parts still count more, but a single
            // loud stab can't outweigh the rest of the track.
            peaks.push_back ({ midi, p.weight * std::pow (p.magnitude, settings.amplitudeExponent) });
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

    if (useSpectrum)
    {
        constexpr int numSemis = fineHighMidi - fineLowMidi;

        // Fine band -> (tuned semitone, weight), computed once.
        struct Tap { int semitone; float weight; };
        std::vector<Tap> taps ((size_t) numFine);
        for (int j = 0; j < numFine; ++j)
        {
            const auto relative = (double) j / finePerSemitone - tuningSemitones;   // semitones above fineLowMidi
            const auto nearest = std::round (relative);
            const auto d = relative - nearest;
            const auto w = std::cos (juce::MathConstants<double>::pi * d);
            taps[(size_t) j] = { (int) nearest, (float) (w * w) };
        }

        // Overtones of a note, in semitones above it, with saw-like strength 1/h.
        // Octaves (2x, 4x, 8x) are left alone: same note name.
        struct Overtone { int semitones; float strength; };
        const Overtone overtones[] = { { 19, 1.0f / 3 }, { 28, 1.0f / 5 }, { 31, 1.0f / 6 }, { 34, 1.0f / 7 },
                                       { 38, 1.0f / 9 }, { 40, 1.0f / 10 } };

        std::vector<float> semis ((size_t) numSemis), whitened ((size_t) numSemis);
        const auto chromaMinMidi = 69.0 + 12.0 * std::log2 (settings.chromaMinHz / 440.0);

        for (int frame = 0; frame < numFrames; ++frame)
        {
            std::fill (semis.begin(), semis.end(), 0.0f);
            const auto* fine = fineFrames.data() + (size_t) frame * numFine;

            for (int j = 0; j < numFine; ++j)
                if (const auto& t = taps[(size_t) j]; t.semitone >= 0 && t.semitone < numSemis)
                    semis[(size_t) t.semitone] += t.weight * fine[j];

            // Whitening: subtract the local average so broadband sound (hats,
            // claps, the kick's pitch sweep) cancels out and notes stand out.
            const auto w = settings.whitenSemitones;
            for (int k = 0; k < numSemis; ++k)
            {
                const auto lo = juce::jmax (0, k - w), hi = juce::jmin (numSemis - 1, k + w);
                double local = 0.0;
                for (int i = lo; i <= hi; ++i)
                    local += semis[(size_t) i];
                local /= (hi - lo + 1);
                whitened[(size_t) k] = juce::jmax (0.0f, semis[(size_t) k] - (float) local);
            }

            // Remove each note's expected overtones (lowest notes first).
            if (settings.overtoneSubtract > 0.0f)
                for (int k = 0; k < numSemis; ++k)
                    if (const auto v = whitened[(size_t) k]; v > 0.0f)
                        for (const auto& o : overtones)
                            if (k + o.semitones < numSemis)
                            {
                                auto& target = whitened[(size_t) (k + o.semitones)];
                                target = juce::jmax (0.0f, target - settings.overtoneSubtract * o.strength * v);
                            }

            for (int k = 0; k < numSemis; ++k)
            {
                const auto midi = fineLowMidi + k;
                if (midi < chromaMinMidi || whitened[(size_t) k] <= 0.0f)
                    continue;   // kick-drum territory, or nothing there

                chroma[(size_t) (midi % 12)] += std::pow (whitened[(size_t) k], settings.spectrumExponent);
            }
        }
    }
    else
    for (size_t f = 0; f + 1 < frameStarts.size(); ++f)
    {
        for (auto i = frameStarts[f]; i < frameStarts[f + 1]; ++i)
        {
            const auto m = peaks[i].midi - tuningSemitones;
            const auto nearest = std::round (m);
            const auto deviation = m - nearest;                          // -0.5..0.5
            const auto weight = std::cos (juce::MathConstants<double>::pi * deviation);
            const auto pc = ((int) nearest % 12 + 12) % 12;

            chroma[(size_t) pc] += (float) (weight * weight) * peaks[i].amplitude;
        }
    }

    const auto maxValue = *std::max_element (chroma.begin(), chroma.end());
    if (maxValue <= 0.0f)
        return {};

    for (auto& c : chroma)
        c /= maxValue;

    // ---- 4. Match against key templates -------------------------------------
    auto result = classifyChroma (chroma, settings);
    result.tuningCents = tuningSemitones * 100.0;
    return result;
}
