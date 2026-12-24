#include "RoformerSeparator.h"
#include "StemSeparator.h"
#include <cmath>

namespace
{
    /** numpy "reflect" padding (the edge sample is not repeated). */
    void reflectPad (const float* src, int length, int left, int right, std::vector<float>& out)
    {
        out.resize ((size_t) (length + left + right));
        const auto period = 2 * (length - 1);
        for (int i = 0; i < (int) out.size(); ++i)
        {
            auto j = i - left;
            if (period > 0)
            {
                j %= period;
                if (j < 0) j += period;
                if (j >= length) j = period - j;
            }
            else
            {
                j = 0;
            }
            out[(size_t) i] = src[j];
        }
    }

    int log2Exact (int n)
    {
        int order = 0;
        while ((1 << order) < n)
            ++order;
        jassert ((1 << order) == n);   // the FFT size must be a power of two
        return order;
    }

    /** The values the network sees for one stereo chunk, and what's needed to
        turn its masks back into audio. */
    struct ChunkWork
    {
        explicit ChunkWork (const OnnxEngine::ModelInfo& info)
            : stft (info.fftSize, info.hop),
              freqIndices (info.freqIndices),
              chunk (info.segmentSamples),
              frames (stft.numFrames (chunk)),
              bins (stft.numBins()),
              width (2 * (int) freqIndices.size())
        {
            // How many bands cover each STFT row, to average overlapping masks.
            counts.assign ((size_t) (2 * bins), 0);
            for (auto fi : freqIndices)
                ++counts[(size_t) fi];
        }

        /** Two channels of 'chunk' samples -> spectra and the network's input. */
        void analyse (const float* left, const float* right)
        {
            stft.forward (left, chunk, spectrum[0]);
            stft.forward (right, chunk, spectrum[1]);

            bands.resize ((size_t) frames * (size_t) width);
            for (int t = 0; t < frames; ++t)
            {
                auto* row = bands.data() + (size_t) t * (size_t) width;
                for (size_t i = 0; i < freqIndices.size(); ++i)
                {
                    const auto fi = freqIndices[i];
                    const auto& spec = spectrum[(size_t) (fi % 2)];
                    const auto at = ((size_t) t * (size_t) bins + (size_t) (fi / 2)) * 2;
                    row[2 * i]     = spec[at];
                    row[2 * i + 1] = spec[at + 1];
                }
            }
        }

        /** The network's masks -> this chunk's vocals ('chunk' samples per channel). */
        void synthesise (const std::vector<float>& masks, std::vector<float> (&out)[2])
        {
            for (auto& s : summed)
                s.assign ((size_t) frames * (size_t) bins * 2, 0.0f);

            for (int t = 0; t < frames; ++t)
            {
                const auto* row = masks.data() + (size_t) t * (size_t) width;
                for (size_t i = 0; i < freqIndices.size(); ++i)
                {
                    const auto fi = freqIndices[i];
                    auto& s = summed[(size_t) (fi % 2)];
                    const auto at = ((size_t) t * (size_t) bins + (size_t) (fi / 2)) * 2;
                    s[at]     += row[2 * i];
                    s[at + 1] += row[2 * i + 1];
                }
            }

            for (int ch = 0; ch < 2; ++ch)
            {
                auto& s = summed[(size_t) ch];
                const auto& x = spectrum[(size_t) ch];
                for (int t = 0; t < frames; ++t)
                    for (int f = 0; f < bins; ++f)
                    {
                        const auto at = ((size_t) t * (size_t) bins + (size_t) f) * 2;
                        const auto n = (float) juce::jmax (1, counts[(size_t) (f * 2 + ch)]);
                        const auto mr = s[at] / n, mi = s[at + 1] / n;
                        const auto xr = x[at], xi = x[at + 1];
                        s[at]     = xr * mr - xi * mi;
                        s[at + 1] = xr * mi + xi * mr;
                    }

                stft.inverse (s, frames, out[ch]);
                out[ch].resize ((size_t) chunk, 0.0f);   // hop * (frames - 1) <= chunk
            }
        }

        RoformerSeparator::Stft stft;
        std::vector<int> freqIndices;
        int chunk, frames, bins, width;
        std::vector<int> counts;
        std::vector<float> spectrum[2], summed[2], bands;
    };
}

//==============================================================================
RoformerSeparator::Stft::Stft (int size, int hopSize)
    : fftSize (size), hop (hopSize), fft (log2Exact (size))
{
    window.resize ((size_t) fftSize);
    for (int n = 0; n < fftSize; ++n)
        window[(size_t) n] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * n / fftSize));
    buffer.resize ((size_t) fftSize * 2);
}

void RoformerSeparator::Stft::forward (const float* signal, int length, std::vector<float>& spectrum)
{
    const auto frames = numFrames (length);
    const auto bins = numBins();
    reflectPad (signal, length, fftSize / 2, fftSize / 2, padded);
    spectrum.resize ((size_t) frames * (size_t) bins * 2);

    for (int t = 0; t < frames; ++t)
    {
        const auto start = (size_t) t * (size_t) hop;
        for (int n = 0; n < fftSize; ++n)
            buffer[(size_t) n] = padded[start + (size_t) n] * window[(size_t) n];
        std::fill (buffer.begin() + fftSize, buffer.end(), 0.0f);

        fft.performRealOnlyForwardTransform (buffer.data(), true);
        std::copy (buffer.begin(), buffer.begin() + bins * 2, spectrum.begin() + (std::ptrdiff_t) ((size_t) t * (size_t) bins * 2));
    }
}

void RoformerSeparator::Stft::inverse (const std::vector<float>& spectrum, int frames, std::vector<float>& output)
{
    const auto bins = numBins();
    const auto total = (size_t) (fftSize + hop * (frames - 1));
    overlap.assign (total, 0.0);
    envelope.assign (total, 0.0);

    for (int t = 0; t < frames; ++t)
    {
        std::fill (buffer.begin(), buffer.end(), 0.0f);
        std::copy (spectrum.begin() + (std::ptrdiff_t) ((size_t) t * (size_t) bins * 2),
                   spectrum.begin() + (std::ptrdiff_t) ((size_t) (t + 1) * (size_t) bins * 2), buffer.begin());
        // A real signal's lowest and highest bins are real: torch/numpy ignore
        // their imaginary parts, so do the same.
        buffer[1] = 0.0f;
        buffer[(size_t) (bins - 1) * 2 + 1] = 0.0f;

        fft.performRealOnlyInverseTransform (buffer.data());   // scaled by 1/N, like irfft

        const auto start = (size_t) t * (size_t) hop;
        for (int n = 0; n < fftSize; ++n)
        {
            overlap[start + (size_t) n]  += (double) buffer[(size_t) n] * window[(size_t) n];
            envelope[start + (size_t) n] += (double) window[(size_t) n] * window[(size_t) n];
        }
    }

    // center=True: drop fftSize / 2 at the start; keep hop * (frames - 1) samples.
    const auto length = hop * (frames - 1);
    const auto offset = (size_t) (fftSize / 2);
    output.resize ((size_t) length);
    for (int j = 0; j < length; ++j)
    {
        const auto env = envelope[offset + (size_t) j];
        output[(size_t) j] = (float) (env > 1.0e-11 ? overlap[offset + (size_t) j] / env : overlap[offset + (size_t) j]);
    }
}

//==============================================================================
juce::String RoformerSeparator::modelFileName()   { return "melband_roformer_vocals.onnx"; }
bool RoformerSeparator::modelInstalled()
{
    const auto first = OnnxEngine::findModel (modelFileName());
    // Piece 0 and the next one (loading checks the rest and says which is missing).
    return first.existsAsFile()
        && first.getSiblingFile (first.getFileNameWithoutExtension() + ".p01.onnx").existsAsFile();
}

//==============================================================================
juce::Result RoformerSeparator::Model::load (const juce::File& runtime, const juce::File& firstPiece,
                                             const OnnxEngine::Options& options)
{
    pieces.clear();
    auto first = std::make_unique<OnnxEngine>();
    if (auto r = first->load (runtime, firstPiece, options); r.failed())
        return r;
    const auto info = first->getModelInfo();
    if (! info.isRoformer() || info.piece != 0)
        return juce::Result::fail (firstPiece.getFileName() + " isn't the RoFormer vocal model (reinstall Q Stem).");
    pieces.push_back (std::move (first));

    for (int k = 1; k < info.pieces; ++k)
    {
        const auto file = firstPiece.getSiblingFile (firstPiece.getFileNameWithoutExtension()
                                                     + ".p" + juce::String (k).paddedLeft ('0', 2) + ".onnx");
        auto piece = std::make_unique<OnnxEngine>();
        auto pieceOptions = options;
        // The first piece logged the runtime and device; for the rest log only trouble
        // (a GPU error and the switch to the CPU), named by piece.
        if (options.log)
            pieceOptions.log = [log = options.log, k] (const juce::String& line)
            {
                if (line.containsIgnoreCase ("error") || line.containsIgnoreCase ("fail") || line.containsIgnoreCase ("switch"))
                    log ("piece " + juce::String (k + 1) + ": " + line);
            };
        else
            pieceOptions.log = {};
        if (auto r = piece->load (runtime, file, pieceOptions); r.failed())
        {
            pieces.clear();
            return juce::Result::fail ("Vocal model piece " + juce::String (k) + ": " + r.getErrorMessage());
        }
        if (piece->getModelInfo().piece != k)
        {
            pieces.clear();
            return juce::Result::fail (file.getFileName() + " is the wrong piece of the vocal model (reinstall Q Stem).");
        }
        pieces.push_back (std::move (piece));
    }
    return juce::Result::ok();
}

bool RoformerSeparator::Model::isUsingGpu() const noexcept
{
    return ! pieces.empty()
        && std::all_of (pieces.begin(), pieces.end(), [] (const auto& p) { return p->isUsingGpu(); });
}

juce::String RoformerSeparator::Model::getGpuNote() const
{
    for (const auto& p : pieces)
        if (p->getGpuNote().isNotEmpty())
            return p->getGpuNote();
    return {};
}

const OnnxEngine::ModelInfo& RoformerSeparator::Model::getModelInfo() const
{
    static const OnnxEngine::ModelInfo none;
    return pieces.empty() ? none : pieces.front()->getModelInfo();
}

juce::Result RoformerSeparator::Model::run (const float* bands, int frames, int width, std::vector<float>& masks,
                                            const RunOptions& options)
{
    if (pieces.empty())
        return juce::Result::fail ("The vocal model isn't loaded.");

    std::vector<int64_t> shape { 1, (int64_t) frames, (int64_t) width }, outShape;
    const float* input = bands;
    auto* output = &a;

    for (size_t k = 0; k < pieces.size(); ++k)
    {
        if (options.shouldAbort && options.shouldAbort())
            return juce::Result::fail ("Cancelled");

        const auto started = juce::Time::getMillisecondCounterHiRes();
        if (auto r = pieces[k]->runTensor (input, shape, *output, outShape); r.failed())
            return r;
        const auto seconds = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        if (options.onPiece)
            options.onPiece ((int) k, seconds);

        input = output->data();
        shape = outShape;
        output = (output == &a) ? &b : &a;

        // Rest: let the graphics card (and the power supply) recover.
        const auto restMs = juce::jmax (options.minRestMs, seconds * options.restRatio * 1000.0);
        if (restMs > 0.0)
        {
            const auto until = juce::Time::getMillisecondCounterHiRes() + restMs;
            while (juce::Time::getMillisecondCounterHiRes() < until)
            {
                if (options.shouldAbort && options.shouldAbort())
                    return juce::Result::fail ("Cancelled");
                juce::Thread::sleep (juce::jmax (1, juce::jmin (20, (int) (until - juce::Time::getMillisecondCounterHiRes()))));
            }
        }
    }

    const auto& last = (output == &a) ? b : a;   // the buffer written last
    if (last.size() != (size_t) frames * (size_t) width)
        return juce::Result::fail ("The vocal model returned an unexpected shape.");
    masks = last;
    return juce::Result::ok();
}

juce::Result RoformerSeparator::separateVocals (Model& engine, const juce::AudioBuffer<float>& stereo, double sampleRate,
                                                juce::AudioBuffer<float>& vocals,
                                                const std::function<void (float)>& progress,
                                                const std::function<bool()>& shouldAbort,
                                                const Options& options)
{
    if (! engine.isLoaded())
        return juce::Result::fail ("The vocal model isn't loaded.");
    const auto& info = engine.getModelInfo();
    if (! info.isRoformer())
        return juce::Result::fail ("The vocal model file isn't a RoFormer model (reinstall Q Stem).");
    if (stereo.getNumChannels() != 2 || stereo.getNumSamples() == 0)
        return juce::Result::fail ("Separation needs a stereo track.");

    const auto originalLength = stereo.getNumSamples();
    const auto modelLength = (int) std::llround (originalLength * info.sampleRate / sampleRate);
    const auto mix = StemSeparator::resample (stereo, sampleRate, info.sampleRate, modelLength);

    // Kim's demix_track: half a chunk of reflected audio at each end.
    const auto C = info.segmentSamples;
    const auto step = C / info.numOverlap;
    const auto fade = C / 10;
    const auto border = C - step;
    const auto padded = modelLength > 2 * border && border > 0;
    const auto total = padded ? modelLength + 2 * border : modelLength;

    std::vector<float> source[2];
    for (int ch = 0; ch < 2; ++ch)
    {
        if (padded)
            reflectPad (mix.getReadPointer (ch), modelLength, border, border, source[ch]);
        else
            source[ch].assign (mix.getReadPointer (ch), mix.getReadPointer (ch) + modelLength);
    }

    std::vector<float> fades ((size_t) C, 1.0f);
    for (int i = 0; i < fade; ++i)
    {
        // torch.linspace(0, 1, fade) and its reverse
        const auto ramp = fade > 1 ? (float) ((double) i / (fade - 1)) : 1.0f;
        fades[(size_t) i] *= ramp;
        fades[(size_t) (C - fade + i)] *= 1.0f - ramp;
    }

    std::vector<double> result[2], counter ((size_t) total, 0.0);
    for (auto& r : result)
        r.assign ((size_t) total, 0.0);

    ChunkWork work (info);
    std::vector<float> part[2], piece, masks, chunkOut[2];
    const auto totalChunks = (total + step - 1) / step;
    int done = 0;

    for (int i = 0; i < total; i += step)
    {
        if (shouldAbort && shouldAbort())
            return juce::Result::fail ("Cancelled");

        const auto length = juce::jmin (C, total - i);
        for (int ch = 0; ch < 2; ++ch)
        {
            const auto* x = source[ch].data() + i;
            if (length == C)
                part[ch].assign (x, x + C);
            else if (length > C / 2 + 1)
            {
                reflectPad (x, length, 0, C - length, piece);
                part[ch] = piece;
            }
            else
            {
                part[ch].assign ((size_t) C, 0.0f);
                std::copy (x, x + length, part[ch].begin());
            }
        }

        work.analyse (part[0].data(), part[1].data());

        RunOptions run;
        run.restRatio = options.restRatio;
        run.minRestMs = options.minRestMs;
        run.shouldAbort = shouldAbort;
        double runSeconds = 0.0;
        run.onPiece = [&] (int piece, double seconds)
        {
            runSeconds += seconds;
            if (done == 0 && options.onFirstChunkPiece)
                options.onFirstChunkPiece (piece, seconds);
        };
        if (const auto ran = engine.run (work.bands.data(), work.frames, work.width, masks, run); ran.failed())
            return ran;

        work.synthesise (masks, chunkOut);

        const auto first = i == 0, last = i + C >= total;
        for (int k = 0; k < length; ++k)
        {
            auto w = fades[(size_t) k];
            if (first && k < fade)           w = 1.0f;
            else if (last && k >= C - fade)  w = 1.0f;
            result[0][(size_t) (i + k)] += (double) chunkOut[0][(size_t) k] * w;
            result[1][(size_t) (i + k)] += (double) chunkOut[1][(size_t) k] * w;
            counter[(size_t) (i + k)] += w;
        }

        ++done;
        if (options.onChunk)
            options.onChunk (done, totalChunks, runSeconds);
        if (progress)
            progress ((float) done / (float) totalChunks);
    }

    juce::AudioBuffer<float> modelVocals (2, modelLength);
    const auto offset = padded ? border : 0;
    for (int ch = 0; ch < 2; ++ch)
    {
        auto* y = modelVocals.getWritePointer (ch);
        for (int k = 0; k < modelLength; ++k)
        {
            const auto c = counter[(size_t) (offset + k)];
            const auto v = c > 0.0 ? result[ch][(size_t) (offset + k)] / c : 0.0;
            y[k] = std::isfinite (v) ? (float) v : 0.0f;
        }
    }

    vocals = StemSeparator::resample (modelVocals, info.sampleRate, sampleRate, originalLength);
    return juce::Result::ok();
}

//==============================================================================
juce::Result RoformerSeparator::Probe::prepare (const Model& source, const juce::AudioBuffer<float>& stereo, double sampleRate)
{
    if (! source.isLoaded() || ! source.getModelInfo().isRoformer())
        return juce::Result::fail ("vocal model not loaded");

    const auto& info = source.getModelInfo();
    const auto C = info.segmentSamples;
    const auto modelLength = (int) std::llround (stereo.getNumSamples() * info.sampleRate / sampleRate);
    const auto mix = StemSeparator::resample (stereo, sampleRate, info.sampleRate, modelLength);

    // One chunk from the middle of the track: real music, not a fade-in.
    const auto start = juce::jmax (0, modelLength / 2 - C / 2);
    std::vector<float> chunk[2];
    for (int ch = 0; ch < 2; ++ch)
    {
        chunk[ch].assign ((size_t) C, 0.0f);
        for (int i = 0; i < C && start + i < modelLength; ++i)
            chunk[ch][(size_t) i] = mix.getSample (ch, start + i);
    }

    ChunkWork work (info);
    work.analyse (chunk[0].data(), chunk[1].data());
    bands = std::move (work.bands);
    frames = work.frames;
    width = work.width;
    prepared = true;
    return juce::Result::ok();
}

juce::Result RoformerSeparator::Probe::reference (Model& trusted, const RunOptions& options)
{
    if (! prepared)
        return juce::Result::fail ("probe not prepared");
    const auto r = trusted.run (bands.data(), frames, width, refMasks, options);
    haveReference = r.wasOk();
    return r;
}

juce::Result RoformerSeparator::Probe::check (Model& candidate, double& relativeError, const RunOptions& options)
{
    relativeError = 1.0e9;
    if (! haveReference)
        return juce::Result::fail ("no reference");

    std::vector<float> masks;
    if (const auto r = candidate.run (bands.data(), frames, width, masks, options); r.failed())
        return r;
    if (masks.size() != refMasks.size())
        return juce::Result::fail ("output sizes differ");

    double peak = 0.0, diff = 0.0;
    for (size_t i = 0; i < masks.size(); ++i)
    {
        if (! std::isfinite (masks[i]))
        {
            diff = 1.0e9;
            continue;
        }
        peak = juce::jmax (peak, (double) std::abs (refMasks[i]));
        diff = juce::jmax (diff, (double) std::abs (refMasks[i] - masks[i]));
    }
    relativeError = diff / juce::jmax (1.0e-9, peak);
    return juce::Result::ok();
}
