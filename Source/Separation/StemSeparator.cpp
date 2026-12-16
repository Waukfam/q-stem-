#include "StemSeparator.h"
#include "DemucsSpectrogram.h"
#include <cmath>

namespace
{
    constexpr double overlap = 0.25;   // Demucs default

    double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;
        for (int k = 1; k < 50; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;
            if (term < 1.0e-12 * sum)
                break;
        }
        return sum;
    }
}

//==============================================================================
juce::AudioBuffer<float> StemSeparator::resample (const juce::AudioBuffer<float>& input, double fromRate,
                                                  double toRate, int outputLength)
{
    const auto channels = input.getNumChannels();
    const auto inLength = input.getNumSamples();
    juce::AudioBuffer<float> output (channels, outputLength);
    output.clear();

    if (inLength == 0 || outputLength == 0)
        return output;

    if (std::abs (fromRate - toRate) < 1.0e-6)
    {
        for (int ch = 0; ch < channels; ++ch)
            output.copyFrom (ch, 0, input, ch, 0, juce::jmin (inLength, outputLength));
        return output;
    }

    // Kaiser-windowed sinc. When reducing the rate, the cut-off moves down so
    // nothing above the new Nyquist frequency folds back (no aliasing).
    constexpr int zeroCrossings = 24;
    constexpr int tableResolution = 512;      // kernel samples per input sample
    constexpr double kaiserBeta = 8.0;

    const auto ratio = fromRate / toRate;     // input samples per output sample
    const auto cutoff = juce::jmin (1.0, toRate / fromRate) * 0.97;
    const auto halfWidth = zeroCrossings / cutoff;
    const auto tableSize = (int) std::ceil (halfWidth * tableResolution) + 2;

    std::vector<float> table ((size_t) tableSize);
    const auto i0Beta = besselI0 (kaiserBeta);
    for (int i = 0; i < tableSize; ++i)
    {
        const auto t = (double) i / tableResolution;
        if (t >= halfWidth) { table[(size_t) i] = 0.0f; continue; }

        const auto x = juce::MathConstants<double>::pi * cutoff * t;
        const auto sinc = i == 0 ? 1.0 : std::sin (x) / x;
        const auto r = t / halfWidth;
        const auto window = besselI0 (kaiserBeta * std::sqrt (1.0 - r * r)) / i0Beta;
        table[(size_t) i] = (float) (cutoff * sinc * window);
    }

    auto kernel = [&] (double t) -> float
    {
        t = std::abs (t) * tableResolution;
        const auto i = (int) t;
        if (i + 1 >= tableSize)
            return 0.0f;
        const auto frac = (float) (t - i);
        return table[(size_t) i] + frac * (table[(size_t) i + 1] - table[(size_t) i]);
    };

    for (int ch = 0; ch < channels; ++ch)
    {
        const auto* x = input.getReadPointer (ch);
        auto* y = output.getWritePointer (ch);

        for (int k = 0; k < outputLength; ++k)
        {
            const auto position = k * ratio;
            const auto first = juce::jmax (0, (int) std::ceil (position - halfWidth));
            const auto last  = juce::jmin (inLength - 1, (int) std::floor (position + halfWidth));

            double sum = 0.0;
            for (int n = first; n <= last; ++n)
                sum += (double) x[n] * kernel (position - n);

            y[k] = (float) sum;
        }
    }

    return output;
}

//==============================================================================
juce::Result StemSeparator::separate (OnnxEngine& engine, const juce::AudioBuffer<float>& stereo, double sampleRate,
                                      Stems& result, const std::function<void (float)>& progress,
                                      const std::function<bool()>& shouldAbort)
{
    if (! engine.isLoaded())
        return juce::Result::fail ("The separation model isn't loaded.");

    if (stereo.getNumChannels() != 2 || stereo.getNumSamples() == 0)
        return juce::Result::fail ("Separation needs a stereo track.");

    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto& info = engine.getModelInfo();
    const auto numSources = info.sources.size();
    const auto segment = info.segmentSamples;
    const auto frames = DemucsSpectrogram::numFrames (segment);
    const auto bins = DemucsSpectrogram::numBins;

    // ---- 1. Model sample rate -------------------------------------------------
    const auto originalLength = stereo.getNumSamples();
    const auto modelLength = (int) std::llround (originalLength * info.sampleRate / sampleRate);
    auto mix = resample (stereo, sampleRate, info.sampleRate, modelLength);

    // ---- 2. Normalise (Demucs: mono reference, unbiased std + 1e-8) -----------
    double sum = 0.0;
    for (int i = 0; i < modelLength; ++i)
        sum += 0.5 * ((double) mix.getSample (0, i) + mix.getSample (1, i));
    const auto mean = sum / modelLength;

    double squares = 0.0;
    for (int i = 0; i < modelLength; ++i)
    {
        const auto d = 0.5 * ((double) mix.getSample (0, i) + mix.getSample (1, i)) - mean;
        squares += d * d;
    }
    const auto std = std::sqrt (squares / juce::jmax (1, modelLength - 1)) + 1.0e-8;

    for (int ch = 0; ch < 2; ++ch)
    {
        auto* x = mix.getWritePointer (ch);
        for (int i = 0; i < modelLength; ++i)
            x[i] = (float) ((x[i] - mean) / std);
    }

    // ---- 3 & 4. Overlapping segments, triangular blending ----------------------
    const auto stride = (int) ((1.0 - overlap) * segment);
    const auto half = segment / 2;
    std::vector<float> weight ((size_t) segment);
    for (int i = 0; i < segment; ++i)
        weight[(size_t) i] = i < half ? (float) (i + 1) : (float) (segment - i);
    const auto maxWeight = *std::max_element (weight.begin(), weight.end());
    for (auto& w : weight)
        w /= maxWeight;

    std::vector<juce::AudioBuffer<float>> out ((size_t) numSources);
    for (auto& buffer : out)
    {
        buffer.setSize (2, modelLength);
        buffer.clear();
    }
    std::vector<double> sumWeight ((size_t) modelLength, 0.0);

    DemucsSpectrogram spectrogram;
    std::vector<float> segmentMix ((size_t) segment * 2);
    std::vector<float> mag ((size_t) (4 * bins * frames));
    std::vector<float> specOut, timeOut;
    std::vector<float> rebuilt ((size_t) segment);

    const auto numSegments = (modelLength + stride - 1) / stride;
    int done = 0;

    for (int offset = 0; offset < modelLength; offset += stride)
    {
        if (shouldAbort && shouldAbort())
            return juce::Result::fail ("Cancelled");

        // Pad the chunk to a full segment using the real neighbouring audio
        // (zeros beyond the track), centred like Demucs's TensorChunk.padded().
        const auto chunkLength = juce::jmin (segment, modelLength - offset);
        const auto delta = segment - chunkLength;
        const auto start = offset - delta / 2;

        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* x = mix.getReadPointer (ch);
            auto* dest = segmentMix.data() + (size_t) ch * (size_t) segment;
            for (int i = 0; i < segment; ++i)
            {
                const auto src = start + i;
                dest[i] = (src >= 0 && src < modelLength) ? x[src] : 0.0f;
            }

            spectrogram.forward (dest, segment,
                                 mag.data() + (size_t) (2 * ch)     * (size_t) (bins * frames),
                                 mag.data() + (size_t) (2 * ch + 1) * (size_t) (bins * frames));
        }

        if (const auto ran = engine.run (segmentMix.data(), mag.data(), specOut, timeOut); ran.failed())
            return ran;

        // Each source = time branch + inverse STFT of the frequency branch,
        // trimmed back to the chunk and blended in.
        const auto trim = delta / 2;
        for (int s = 0; s < numSources; ++s)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                const auto* time = timeOut.data() + ((size_t) s * 2 + (size_t) ch) * (size_t) segment;
                std::copy (time, time + segment, rebuilt.begin());

                const auto* specBase = specOut.data() + ((size_t) s * 4 + (size_t) (2 * ch)) * (size_t) (bins * frames);
                spectrogram.inverseAdd (specBase, specBase + (size_t) (bins * frames), segment, rebuilt.data());

                auto* dest = out[(size_t) s].getWritePointer (ch);
                for (int i = 0; i < chunkLength; ++i)
                    dest[offset + i] += weight[(size_t) i] * rebuilt[(size_t) (trim + i)];
            }
        }

        for (int i = 0; i < chunkLength; ++i)
            sumWeight[(size_t) (offset + i)] += weight[(size_t) i];

        ++done;
        if (progress)
            progress ((float) done / (float) numSegments);
    }

    // ---- 5. Normalise blending, undo scaling, back to the track's rate ---------
    for (auto& buffer : out)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* x = buffer.getWritePointer (ch);
            for (int i = 0; i < modelLength; ++i)
                x[i] = (float) (x[i] / sumWeight[(size_t) i] * std + mean);
        }
    }

    result.names = info.sources;
    result.audio.clear();
    for (auto& buffer : out)
        result.audio.push_back (resample (buffer, info.sampleRate, sampleRate, originalLength));

    result.sampleRate = sampleRate;
    result.segments = done;
    result.device = engine.getDeviceName();
    result.processingSeconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    return juce::Result::ok();
}
