#include "StemSeparator.h"
#include "DemucsSpectrogram.h"
#include <cmath>
#include <thread>

namespace
{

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
namespace
{
    /** Runs fn (task, worker) for task = 0..count-1 on up to 'workers' threads
        (the calling thread is worker 0). Each worker gets its own scratch
        objects, indexed by 'worker'. */
    template <typename Fn>
    void parallelFor (int count, int workers, Fn&& fn)
    {
        workers = juce::jlimit (1, juce::jmax (1, count), workers);
        if (workers == 1)
        {
            for (int task = 0; task < count; ++task)
                fn (task, 0);
            return;
        }

        std::vector<std::thread> threads;
        threads.reserve ((size_t) workers - 1);
        for (int worker = 1; worker < workers; ++worker)
            threads.emplace_back ([&fn, count, workers, worker]
            {
                juce::ScopedNoDenormals noDenormals;   // per-thread CPU flag
                for (int task = worker; task < count; task += workers)
                    fn (task, worker);
            });

        for (int task = 0; task < count; task += workers)
            fn (task, 0);

        for (auto& t : threads)
            t.join();
    }

    /** Evenly spread shift offsets in [0, maxShift): (2k+1)/(2n) of the way. */
    int shiftOffset (int pass, int shifts, int maxShift)
    {
        return (int) (((juce::int64) maxShift * (2 * pass + 1)) / (2 * shifts));
    }
}

/** Steps 1 and 2: resample to the model's rate, normalise like Demucs (mono
    reference, unbiased std + 1e-8). */
static juce::AudioBuffer<float> prepareMix (const juce::AudioBuffer<float>& stereo, double sampleRate, double modelRate,
                                            double& mean, double& std)
{
    const auto modelLength = (int) std::llround (stereo.getNumSamples() * modelRate / sampleRate);
    auto mix = StemSeparator::resample (stereo, sampleRate, modelRate, modelLength);

    double sum = 0.0;
    for (int i = 0; i < modelLength; ++i)
        sum += 0.5 * ((double) mix.getSample (0, i) + mix.getSample (1, i));
    mean = sum / juce::jmax (1, modelLength);

    double squares = 0.0;
    for (int i = 0; i < modelLength; ++i)
    {
        const auto d = 0.5 * ((double) mix.getSample (0, i) + mix.getSample (1, i)) - mean;
        squares += d * d;
    }
    std = std::sqrt (squares / juce::jmax (1, modelLength - 1)) + 1.0e-8;

    for (int ch = 0; ch < 2; ++ch)
    {
        auto* x = mix.getWritePointer (ch);
        for (int i = 0; i < modelLength; ++i)
            x[i] = (float) ((x[i] - mean) / std);
    }
    return mix;
}

juce::Result StemSeparator::Probe::prepare (const OnnxEngine& source, const juce::AudioBuffer<float>& stereo, double sampleRate)
{
    if (! source.isLoaded())
        return juce::Result::fail ("model not loaded");

    const auto& info = source.getModelInfo();
    const auto segment = info.segmentSamples;
    const auto frames = DemucsSpectrogram::numFrames (segment);
    const auto bins = DemucsSpectrogram::numBins;

    double mean = 0.0, std = 1.0;
    const auto mix = prepareMix (stereo, sampleRate, info.sampleRate, mean, std);

    // One segment from the middle of the track: real music, not a fade-in.
    const auto start = juce::jmax (0, mix.getNumSamples() / 2 - segment / 2);
    segmentMix.assign ((size_t) segment * 2, 0.0f);
    mag.assign ((size_t) (4 * bins * frames), 0.0f);
    DemucsSpectrogram spectrogram;
    for (int ch = 0; ch < 2; ++ch)
    {
        auto* d = segmentMix.data() + (size_t) ch * (size_t) segment;
        for (int i = 0; i < segment && start + i < mix.getNumSamples(); ++i)
            d[i] = mix.getSample (ch, start + i);
        spectrogram.forward (d, segment,
                             mag.data() + (size_t) (2 * ch)     * (size_t) (bins * frames),
                             mag.data() + (size_t) (2 * ch + 1) * (size_t) (bins * frames));
    }

    prepared = true;
    return juce::Result::ok();
}

juce::Result StemSeparator::Probe::reference (OnnxEngine& trusted)
{
    if (! prepared)
        return juce::Result::fail ("probe not prepared");
    const auto r = trusted.run (segmentMix.data(), mag.data(), refSpec, refTime);
    haveReference = r.wasOk();
    return r;
}

juce::Result StemSeparator::Probe::check (OnnxEngine& candidate, double& relativeError)
{
    relativeError = 1.0e9;
    if (! haveReference)
        return juce::Result::fail ("no reference");

    std::vector<float> spec, time;
    if (const auto r = candidate.run (segmentMix.data(), mag.data(), spec, time); r.failed())
        return r;
    if (spec.size() != refSpec.size() || time.size() != refTime.size())
        return juce::Result::fail ("output sizes differ");

    double peak = 0.0, diff = 0.0;
    auto compare = [&] (const std::vector<float>& x, const std::vector<float>& y)
    {
        for (size_t i = 0; i < x.size(); ++i)
        {
            if (! std::isfinite (y[i]))
            {
                diff = 1.0e9;   // NaN / infinity: clearly wrong
                continue;
            }
            peak = juce::jmax (peak, (double) std::abs (x[i]));
            diff = juce::jmax (diff, (double) std::abs (x[i] - y[i]));
        }
    };
    compare (refTime, time);
    compare (refSpec, spec);
    relativeError = diff / juce::jmax (1.0e-9, peak);
    return juce::Result::ok();
}

juce::Result StemSeparator::compareEngines (OnnxEngine& a, OnnxEngine& b, const juce::AudioBuffer<float>& stereo,
                                            double sampleRate, double& relativeError)
{
    relativeError = 1.0;
    Probe probe;
    if (auto r = probe.prepare (a, stereo, sampleRate); r.failed())  return r;
    if (auto r = probe.reference (a); r.failed())                     return r;
    return probe.check (b, relativeError);
}

juce::StringArray StemSeparator::fineTunedModelFiles()
{
    return { "htdemucs_ft_drums.onnx", "htdemucs_ft_bass.onnx", "htdemucs_ft_other.onnx", "htdemucs_ft_vocals.onnx" };
}

bool StemSeparator::fineTunedModelsInstalled()
{
    for (const auto& file : fineTunedModelFiles())
        if (! OnnxEngine::findModel (file).existsAsFile())
            return false;
    return true;
}

StemSeparator::Options StemSeparator::Options::forQuality (Quality quality)
{
    Options o;
    switch (quality)
    {
        case Quality::quick:    o.overlap = 0.1;  o.shifts = 0; break;
        case Quality::standard: o.overlap = 0.25; o.shifts = 0; break;
        case Quality::high:     o.overlap = 0.25; o.shifts = 2; break;
        case Quality::fineTuned:
        case Quality::best:      o.overlap = 0.25; o.shifts = 0; break;
    }
    return o;
}

juce::Result StemSeparator::separate (OnnxEngine& engine, const juce::AudioBuffer<float>& stereo, double sampleRate,
                                      Stems& result, const std::function<void (float)>& progress,
                                      const std::function<bool()>& shouldAbort, const Options& options)
{
    if (! engine.isLoaded())
        return juce::Result::fail ("The separation model isn't loaded.");

    if (stereo.getNumChannels() != 2 || stereo.getNumSamples() == 0)
        return juce::Result::fail ("Separation needs a stereo track.");

    const auto started = juce::Time::getMillisecondCounterHiRes();
    const auto& info = engine.getModelInfo();
    if (options.onlySource >= info.sources.size())
        return juce::Result::fail ("The model has no stem number " + juce::String (options.onlySource) + ".");

    // The model's sources to compute ('kept'), and where each goes in the result.
    std::vector<int> kept;
    for (int s = 0; s < info.sources.size(); ++s)
        if (options.onlySource < 0 || s == options.onlySource)
            kept.push_back (s);
    const auto numSources = (int) kept.size();
    const auto segment = info.segmentSamples;
    const auto frames = DemucsSpectrogram::numFrames (segment);
    const auto bins = DemucsSpectrogram::numBins;

    // ---- 1 & 2. Model sample rate, normalised ----------------------------------
    const auto originalLength = stereo.getNumSamples();
    double mean = 0.0, std = 1.0;
    auto mix = prepareMix (stereo, sampleRate, info.sampleRate, mean, std);
    const auto modelLength = mix.getNumSamples();

    // ---- 3 & 4. Overlapping segments, triangular blending ----------------------
    //
    // One pass covers a "view" of 'source': viewLength samples starting at
    // viewOffset. Like Demucs's TensorChunk, a segment near the edge of the
    // view is padded with real audio from 'source' beyond the view where there
    // is some, zeros beyond that. Results go into 'dest' (viewLength long).
    const auto overlap = juce::jlimit (0.0, 0.9, options.overlap);
    const auto stride = juce::jmax (1, (int) ((1.0 - overlap) * segment));
    const auto half = segment / 2;
    std::vector<float> weight ((size_t) segment);
    for (int i = 0; i < segment; ++i)
        weight[(size_t) i] = i < half ? (float) (i + 1) : (float) (segment - i);
    const auto maxWeight = *std::max_element (weight.begin(), weight.end());
    for (auto& w : weight)
        w /= maxWeight;

    // Spectrogram work runs on several threads; each has its own scratch.
    const auto workers = juce::jlimit (1, 8, options.helperThreads > 0 ? options.helperThreads
                                                                        : juce::SystemStats::getNumCpus());
    std::vector<std::unique_ptr<DemucsSpectrogram>> spectrograms;
    std::vector<std::vector<float>> rebuilt;
    for (int w = 0; w < workers; ++w)
    {
        spectrograms.push_back (std::make_unique<DemucsSpectrogram>());
        rebuilt.emplace_back ((size_t) segment);
    }

    std::vector<float> segmentMix ((size_t) segment * 2);
    std::vector<float> mag ((size_t) (4 * bins * frames));
    std::vector<float> specOut, timeOut;

    const auto shifts = juce::jlimit (0, 8, options.shifts);
    const auto passes = juce::jmax (1, shifts);
    const auto maxShift = (int) (0.5 * info.sampleRate);
    const auto passLength = [&] (int pass) { return shifts > 0 ? modelLength + maxShift - shiftOffset (pass, shifts, maxShift) : modelLength; };

    int totalSegments = 0;
    for (int pass = 0; pass < passes; ++pass)
        totalSegments += (passLength (pass) + stride - 1) / stride;

    int done = 0;

    auto runPass = [&] (const juce::AudioBuffer<float>& source, int viewOffset, int viewLength,
                        std::vector<juce::AudioBuffer<float>>& dest) -> juce::Result
    {
        const auto sourceLength = source.getNumSamples();
        std::vector<double> sumWeight ((size_t) viewLength, 0.0);

        for (auto& buffer : dest)
        {
            buffer.setSize (2, viewLength);
            buffer.clear();
        }

        for (int offset = 0; offset < viewLength; offset += stride)
        {
            if (shouldAbort && shouldAbort())
                return juce::Result::fail ("Cancelled");

            // Pad the chunk to a full segment, centred like TensorChunk.padded().
            const auto chunkLength = juce::jmin (segment, viewLength - offset);
            const auto delta = segment - chunkLength;
            const auto start = viewOffset + offset - delta / 2;

            parallelFor (2, workers, [&] (int ch, int worker)
            {
                const auto* x = source.getReadPointer (ch);
                auto* d = segmentMix.data() + (size_t) ch * (size_t) segment;
                for (int i = 0; i < segment; ++i)
                {
                    const auto src = start + i;
                    d[i] = (src >= 0 && src < sourceLength) ? x[src] : 0.0f;
                }

                spectrograms[(size_t) worker]->forward (d, segment,
                                                        mag.data() + (size_t) (2 * ch)     * (size_t) (bins * frames),
                                                        mag.data() + (size_t) (2 * ch + 1) * (size_t) (bins * frames));
            });

            const auto runStarted = juce::Time::getMillisecondCounterHiRes();
            if (const auto ran = engine.run (segmentMix.data(), mag.data(), specOut, timeOut); ran.failed())
                return ran;
            const auto runSeconds = (juce::Time::getMillisecondCounterHiRes() - runStarted) / 1000.0;

            // Each source = time branch + inverse STFT of the frequency branch,
            // trimmed back to the chunk and blended in.
            // One task per (source, channel): each writes only its own channel.
            const auto trim = delta / 2;
            parallelFor (numSources * 2, workers, [&] (int task, int worker)
            {
                const auto k = task / 2, ch = task % 2;   // k: result slot
                const auto s = kept[(size_t) k];          // s: the model's source
                auto& scratch = rebuilt[(size_t) worker];

                const auto* time = timeOut.data() + ((size_t) s * 2 + (size_t) ch) * (size_t) segment;
                std::copy (time, time + segment, scratch.begin());

                const auto* specBase = specOut.data() + ((size_t) s * 4 + (size_t) (2 * ch)) * (size_t) (bins * frames);
                spectrograms[(size_t) worker]->inverseAdd (specBase, specBase + (size_t) (bins * frames), segment, scratch.data());

                auto* out = dest[(size_t) k].getWritePointer (ch);
                for (int i = 0; i < chunkLength; ++i)
                    out[offset + i] += weight[(size_t) i] * scratch[(size_t) (trim + i)];
            });

            for (int i = 0; i < chunkLength; ++i)
                sumWeight[(size_t) (offset + i)] += weight[(size_t) i];

            ++done;
            if (options.onSegment)
                options.onSegment (done, totalSegments, runSeconds);
            if (progress)
                progress ((float) done / (float) totalSegments);

            // Gentle mode: let the GPU rest, in short naps so Cancel stays quick.
            if (options.pauseRatio > 0.0)
            {
                const auto restUntil = juce::Time::getMillisecondCounterHiRes() + runSeconds * options.pauseRatio * 1000.0;
                while (juce::Time::getMillisecondCounterHiRes() < restUntil)
                {
                    if (shouldAbort && shouldAbort())
                        return juce::Result::fail ("Cancelled");
                    juce::Thread::sleep (20);
                }
            }
        }

        for (auto& buffer : dest)
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* x = buffer.getWritePointer (ch);
                for (int i = 0; i < viewLength; ++i)
                    x[i] = (float) (x[i] / sumWeight[(size_t) i]);
            }

        return juce::Result::ok();
    };

    std::vector<juce::AudioBuffer<float>> out ((size_t) numSources);

    if (shifts == 0)
    {
        if (const auto r = runPass (mix, 0, modelLength, out); r.failed())
            return r;
    }
    else
    {
        // demucs.apply.apply_model with shifts: pad the track by half a second
        // of silence on each side, run it shifted by 'offset', keep the part
        // that lines up with the original, and average the passes. (Demucs
        // picks the offsets at random; Q Stem spreads them evenly, so the
        // result is the same every time.)
        juce::AudioBuffer<float> padded (2, modelLength + 2 * maxShift);
        padded.clear();
        for (int ch = 0; ch < 2; ++ch)
            padded.copyFrom (ch, maxShift, mix, ch, 0, modelLength);

        for (auto& buffer : out)
        {
            buffer.setSize (2, modelLength);
            buffer.clear();
        }

        std::vector<juce::AudioBuffer<float>> passOut ((size_t) numSources);
        for (int pass = 0; pass < shifts; ++pass)
        {
            const auto offset = shiftOffset (pass, shifts, maxShift);
            if (const auto r = runPass (padded, offset, passLength (pass), passOut); r.failed())
                return r;

            for (int s = 0; s < numSources; ++s)
                for (int ch = 0; ch < 2; ++ch)
                    out[(size_t) s].addFrom (ch, 0, passOut[(size_t) s], ch, maxShift - offset, modelLength, 1.0f / (float) shifts);
        }
    }

    // ---- 6. Undo the normalisation, back to the track's rate -------------------
    for (auto& buffer : out)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            auto* x = buffer.getWritePointer (ch);
            for (int i = 0; i < modelLength; ++i)
                x[i] = (float) (x[i] * std + mean);
        }
    }

    result.names.clear();
    for (auto s : kept)
        result.names.add (info.sources[s]);
    result.audio.clear();
    for (auto& buffer : out)
        result.audio.push_back (resample (buffer, info.sampleRate, sampleRate, originalLength));

    result.sampleRate = sampleRate;
    result.segments = done;
    result.device = engine.getDeviceName();
    result.processingSeconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
    return juce::Result::ok();
}
