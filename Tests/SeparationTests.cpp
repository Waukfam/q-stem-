#include <juce_core/juce_core.h>
#include "Separation/DemucsSpectrogram.h"
#include "Separation/StemSeparator.h"
#include "Separation/RoformerSeparator.h"
#include "Engine/PreviewSource.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include "IO/StemExporter.h"
#include "IO/TagIO.h"
#include "Separation/SeparationSafety.h"
#include "Separation/GpuPowerCap.h"
#include <cstdlib>
#include <cmath>
#include <vector>

namespace
{
    /** Same deterministic test signal as the NumPy reference values below. */
    std::vector<float> testSignal (int length)
    {
        std::vector<float> x ((size_t) length);
        const auto twoPi = juce::MathConstants<double>::twoPi;
        for (int n = 0; n < length; ++n)
        {
            const auto t = n / 44100.0;
            x[(size_t) n] = (float) (0.5 * std::sin (twoPi * 440.0 * t)
                                     + 0.25 * std::sin (twoPi * 1234.5 * t + 0.3)
                                     + 0.1 * std::sin (twoPi * 7000.25 * t));
        }
        return x;
    }
}

class DemucsSpectrogramTests final : public juce::UnitTest
{
public:
    DemucsSpectrogramTests() : juce::UnitTest ("Demucs spectrogram", "Q Stem") {}

    void runTest() override
    {
        // Reference values from tools/export_htdemucs_onnx.py (demucs_stft /
        // demucs_istft), which is itself checked against PyTorch.
        struct Bin { int bin, frame; float re, im; };

        for (auto length : { 343980, 20000 })
        {
            beginTest ("STFT matches the NumPy/PyTorch reference, length " + juce::String (length));

            const auto x = testSignal (length);
            const auto frames = DemucsSpectrogram::numFrames (length);
            expectEquals (frames, length == 343980 ? 336 : 20);

            std::vector<float> re ((size_t) (DemucsSpectrogram::numBins * frames)), im (re.size());
            DemucsSpectrogram spec;
            spec.forward (x.data(), length, re.data(), im.data());

            const std::vector<Bin> reference = length == 343980
                ? std::vector<Bin> { { 20, 0, -0.319803f, -0.003863f }, { 20, 5, -0.000109f, 0.000039f },
                                     { 41, 100, 7.703422f, 1.792932f }, { 115, 7, -0.820892f, 3.618843f },
                                     { 650, 12, -1.422911f, -0.654282f }, { 2047, 1, -0.000148f, -0.000148f },
                                     { 0, 4, 0.000004f, 0.000000f } }
                : std::vector<Bin> { { 20, 0, -0.319803f, -0.003863f }, { 41, 3, 7.897418f, 0.433632f },
                                     { 115, 7, -0.820892f, 3.618843f }, { 650, 12, -1.422911f, -0.654282f } };

            for (const auto& r : reference)
            {
                const auto i = (size_t) r.bin * (size_t) frames + (size_t) r.frame;
                expectWithinAbsoluteError (re[i], r.re, 2.0e-3f, "re bin " + juce::String (r.bin) + " frame " + juce::String (r.frame));
                expectWithinAbsoluteError (im[i], r.im, 2.0e-3f, "im bin " + juce::String (r.bin) + " frame " + juce::String (r.frame));
            }

            beginTest ("Inverse STFT matches the reference, length " + juce::String (length));

            std::vector<float> y ((size_t) length, 0.0f);
            spec.inverseAdd (re.data(), im.data(), length, y.data());

            // Demucs's STFT drops edge frames, so only the middle reconstructs
            // perfectly; the edges must match Demucs's own (imperfect) values.
            float middleError = 0.0f;
            for (int n = 3000; n < length - 3000; ++n)
                middleError = juce::jmax (middleError, std::abs (y[(size_t) n] - x[(size_t) n]));
            expectLessThan (middleError, 1.0e-4f, "round trip in the middle");

            const float edge343980[] = { 0.234328f, 0.088483f, 0.013054f, 0.233128f, -0.228172f };
            const float edge20000[]  = { 0.234328f, 0.088483f, 0.013054f, -0.425168f, 0.043324f };
            const auto* edge = length == 343980 ? edge343980 : edge20000;
            const int positions[] = { 10, 500, 1500, length - 1500, length - 10 };
            for (int i = 0; i < 5; ++i)
                expectWithinAbsoluteError (y[(size_t) positions[i]], edge[i], 1.0e-3f, "edge sample " + juce::String (positions[i]));
        }
    }
};

static DemucsSpectrogramTests demucsSpectrogramTests;

//==============================================================================
class StemSeparatorTests final : public juce::UnitTest
{
public:
    StemSeparatorTests() : juce::UnitTest ("Stem separation", "Q Stem") {}

    void runTest() override
    {
        beginTest ("Resampling is accurate and aligned");
        {
            for (auto rates : { std::pair<double, double> { 48000.0, 44100.0 }, { 44100.0, 48000.0 }, { 96000.0, 44100.0 } })
            {
                const auto [from, to] = rates;
                const int inLength = (int) from * 2;
                juce::AudioBuffer<float> in (1, inLength);
                for (int n = 0; n < inLength; ++n)
                    in.setSample (0, n, (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * n / from));

                const auto outLength = (int) std::llround (inLength * to / from);
                const auto out = StemSeparator::resample (in, from, to, outLength);
                expectEquals (out.getNumSamples(), outLength);

                float maxError = 0.0f;
                for (int k = 2000; k < outLength - 2000; ++k)
                    maxError = juce::jmax (maxError, std::abs (out.getSample (0, k)
                                                               - (float) std::sin (juce::MathConstants<double>::twoPi * 1000.0 * k / to)));
                logMessage ("  " + juce::String (from, 0) + " -> " + juce::String (to, 0) + " max error " + juce::String (maxError, 6));
                expectLessThan (maxError, 2.0e-3f, "resampling error too large");
            }
        }

        // The full pipeline against PyTorch's demucs.apply_model, using a tiny
        // random-weight HTDemucs with the real model's shapes. Needs the ONNX
        // Runtime library (QSTEM_ORT_LIBRARY); CI always provides it.
        beginTest ("Separation matches Demucs (PyTorch) on the tiny test model");
        {
            const auto runtime = OnnxEngine::findRuntimeLibrary();
            if (! runtime.existsAsFile())
            {
                logMessage ("  SKIPPED: no ONNX Runtime at " + runtime.getFullPathName() + " (set QSTEM_ORT_LIBRARY)");
                return;
            }

            const auto dataDir = juce::File (QSTEM_TEST_DATA_DIR);
            OnnxEngine engine;
            const auto loaded = engine.load (runtime, dataDir.getChildFile ("htdemucs_tiny_random.onnx"), false);
            expect (loaded.wasOk(), loaded.getErrorMessage());
            if (loaded.failed())
                return;

            expectEquals (engine.getModelInfo().sources.joinIntoString (","), juce::String ("drums,bass,other,vocals"));
            expectEquals (engine.getModelInfo().segmentSamples, 343980);

            // Same signal as the reference script.
            const int length = 882000;
            juce::AudioBuffer<float> mix (2, length);
            const auto twoPi = juce::MathConstants<double>::twoPi;
            for (int n = 0; n < length; ++n)
            {
                const auto t = n / 44100.0;
                const auto gate = std::fmod (t, 0.5) < 0.1 ? 1.0 : 0.0;
                mix.setSample (0, n, (float) (0.4 * std::sin (twoPi * 110.0 * t) + 0.2 * std::sin (twoPi * 523.25 * t)
                                              + 0.1 * std::sin (twoPi * 3000.0 * t) * gate));
                mix.setSample (1, n, (float) (0.4 * std::sin (twoPi * 110.0 * t + 0.5) + 0.2 * std::sin (twoPi * 659.25 * t)
                                              + 0.1 * std::sin (twoPi * 3000.0 * t + 1.0) * gate));
            }

            StemSeparator::Stems stems;
            int progressCalls = 0;
            const auto result = StemSeparator::separate (engine, mix, 44100.0, stems, [&] (float) { ++progressCalls; });
            expect (result.wasOk(), result.getErrorMessage());
            if (result.failed())
                return;

            logMessage ("  " + juce::String (stems.segments) + " segments in " + juce::String (stems.processingSeconds, 2)
                        + " s on " + stems.device);
            expectEquals (stems.segments, 4);
            expectEquals (progressCalls, 4);
            expectEquals ((int) stems.audio.size(), 4);

            juce::MemoryBlock referenceData;
            expect (dataDir.getChildFile ("tiny_reference_every50.f32").loadFileAsData (referenceData));
            const auto* reference = static_cast<const float*> (referenceData.getData());
            const int every = 50, points = length / every;   // [4][2][points]

            float maxRef = 0.0f, maxError = 0.0f;
            for (int s = 0; s < 4; ++s)
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < points; ++i)
                    {
                        const auto r = reference[((size_t) s * 2 + (size_t) ch) * (size_t) points + (size_t) i];
                        const auto v = stems.audio[(size_t) s].getSample (ch, i * every);
                        maxRef = juce::jmax (maxRef, std::abs (r));
                        maxError = juce::jmax (maxError, std::abs (v - r));
                    }

            logMessage ("  max error " + juce::String (maxError, 7) + " (reference peak " + juce::String (maxRef, 4) + ")");
            expectLessThan (maxError / maxRef, 2.0e-3f, "C++ separation differs from Demucs");

            // Quick (10% overlap) and High (2 shifted passes, averaged) against
            // PyTorch's apply_model with the same settings.
            auto compareWith = [&] (const char* qualityName, const StemSeparator::Options& options, int expectedSegments)
            {
                const juce::String qName (qualityName);
                beginTest ("Matches Demucs in " + qName + " quality");
                StemSeparator::Stems q;
                int segmentCalls = 0;
                auto opts = options;
                opts.onSegment = [&] (int, int, double) { ++segmentCalls; };
                const auto r = StemSeparator::separate (engine, mix, 44100.0, q, {}, {}, opts);
                expect (r.wasOk(), r.getErrorMessage());
                if (r.failed())
                    return;
                expectEquals (q.segments, expectedSegments);
                expectEquals (segmentCalls, expectedSegments);

                juce::MemoryBlock data;
                expect (dataDir.getChildFile ("tiny_reference_" + qName + "_every50.f32").loadFileAsData (data));
                const auto* ref = static_cast<const float*> (data.getData());
                float peak = 0.0f, err = 0.0f;
                for (int s = 0; s < 4; ++s)
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < points; ++i)
                        {
                            const auto r0 = ref[((size_t) s * 2 + (size_t) ch) * (size_t) points + (size_t) i];
                            peak = juce::jmax (peak, std::abs (r0));
                            err = juce::jmax (err, std::abs (q.audio[(size_t) s].getSample (ch, i * every) - r0));
                        }
                logMessage ("  " + qName + ": max error " + juce::String (err, 7) + " (peak " + juce::String (peak, 4) + ")");
                expectLessThan (err / peak, 2.0e-3f, "C++ " + qName + " quality differs from Demucs");
            };
            // 20 s: Quick = stride 7.02 s -> 3 segments; High = 2 passes of 20.5 s / 5.85 s -> 4 each.
            compareWith ("quick", StemSeparator::Options::forQuality (StemSeparator::Quality::quick), 3);
            compareWith ("high", StemSeparator::Options::forQuality (StemSeparator::Quality::high), 8);

            // Fine-tuned specialists keep one stem: it must be identical to that
            // stem of a full run (same model, same segments).
            beginTest ("One-stem mode (fine-tuned specialists) matches the full run");
            {
                for (int source = 0; source < 4; ++source)
                {
                    StemSeparator::Options one;
                    one.onlySource = source;
                    StemSeparator::Stems single;
                    const auto r = StemSeparator::separate (engine, mix, 44100.0, single, {}, {}, one);
                    expect (r.wasOk(), r.getErrorMessage());
                    if (r.failed())
                        continue;
                    expectEquals ((int) single.audio.size(), 1);
                    expectEquals (single.names[0], stems.names[source]);
                    float diff = 0.0f;
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < length; ++i)
                            diff = juce::jmax (diff, std::abs (single.audio[0].getSample (ch, i) - stems.audio[(size_t) source].getSample (ch, i)));
                    expectLessThan (diff, 1.0e-6f, "one-stem result differs from the full run");
                }
                StemSeparator::Options bad;
                bad.onlySource = 4;
                StemSeparator::Stems none;
                expect (StemSeparator::separate (engine, mix, 44100.0, none, {}, {}, bad).failed(), "out-of-range stem accepted");
                expect (! engine.getModelInfo().onlySource.isNotEmpty(), "the standard model isn't a specialist");
            }

            beginTest ("GPU accuracy check: two healthy engines agree");
            {
                OnnxEngine other;
                OnnxEngine::Options o;
                o.cpuThreads = 1;
                expect (other.load (runtime, dataDir.getChildFile ("htdemucs_tiny_random.onnx"), o).wasOk());
                double difference = 1.0;
                expect (StemSeparator::compareEngines (engine, other, mix, 44100.0, difference).wasOk());
                logMessage ("  difference between two CPU engines: " + juce::String (difference, 9));
                expectLessThan (difference, 1.0e-4);
            }

            beginTest ("Gentle pacing rests between segments");
            {
                StemSeparator::Options gentle;
                gentle.pauseRatio = 1.0;
                double modelSeconds = 0.0;
                gentle.onSegment = [&] (int, int, double seconds) { modelSeconds += seconds; };
                StemSeparator::Stems paced;
                const auto r = StemSeparator::separate (engine, mix, 44100.0, paced, {}, {}, gentle);
                expect (r.wasOk());
                logMessage ("  paced: " + juce::String (paced.processingSeconds, 2) + " s total, "
                            + juce::String (modelSeconds, 2) + " s of it running the model");
                // Rests as long as it works: at least ~2x the model time overall.
                expectGreaterThan (paced.processingSeconds, modelSeconds * 1.9);
            }

            beginTest ("48 kHz tracks come back at 48 kHz, same length");
            const auto mix48 = StemSeparator::resample (mix, 44100.0, 48000.0, 960000);
            StemSeparator::Stems stems48;
            expect (StemSeparator::separate (engine, mix48, 48000.0, stems48).wasOk());
            expectEquals (stems48.audio[0].getNumSamples(), 960000);
            expectEquals (stems48.sampleRate, 48000.0);

            beginTest ("Separation can be cancelled");
            StemSeparator::Stems cancelled;
            int calls = 0;
            const auto stopped = StemSeparator::separate (engine, mix, 44100.0, cancelled, {}, [&] { return ++calls > 1; });
            expect (stopped.failed());
        }

        // The real HTDemucs model that ships in the installer (CI exports it
        // and sets QSTEM_REAL_MODEL). Checks it loads in the bundled runtime
        // and behaves like a separator: the four stems add back up to the mix.
        beginTest ("The shipped model separates a groove (stems sum to the mix)");
        {
            const juce::File model (juce::SystemStats::getEnvironmentVariable ("QSTEM_REAL_MODEL", {}));
            const auto runtime = OnnxEngine::findRuntimeLibrary();
            if (! model.existsAsFile() || ! runtime.existsAsFile())
            {
                logMessage ("  SKIPPED: set QSTEM_REAL_MODEL and QSTEM_ORT_LIBRARY to run this");
                return;
            }

            OnnxEngine engine;
            const auto loaded = engine.load (runtime, model, false);
            expect (loaded.wasOk(), loaded.getErrorMessage());
            if (loaded.failed())
                return;

            expectEquals (engine.getModelInfo().sources.joinIntoString (","), juce::String ("drums,bass,other,vocals"));

            // 12 s at 48 kHz (so resampling is exercised too): kick, hats, bass, chords.
            const double sr = 48000.0;
            const int length = (int) (12.0 * sr);
            juce::AudioBuffer<float> mix (2, length);
            juce::Random random (3);
            const auto twoPi = juce::MathConstants<double>::twoPi;
            const double beat = 60.0 / 124.0;
            for (int n = 0; n < length; ++n)
            {
                const auto t = n / sr;
                const auto ph = std::fmod (t, beat) / beat;
                const auto offPh = std::fmod (t + beat / 2.0, beat) / beat;
                const auto kick = std::sin (twoPi * (50.0 + 120.0 * std::exp (-ph * 20.0)) * t) * std::exp (-ph * 8.0);
                const auto hat = (random.nextDouble() * 2.0 - 1.0) * std::exp (-offPh * 40.0) * 0.15;
                const auto bass = 0.25 * std::sin (twoPi * 73.42 * t) * (std::fmod (t, beat / 2.0) < beat * 0.3 ? 1.0 : 0.0);
                const auto chords = 0.06 * (std::sin (twoPi * 293.66 * t) + std::sin (twoPi * 349.23 * t) + std::sin (twoPi * 440.0 * t));
                const auto v = (float) (0.5 * kick + hat + bass + chords) * 0.8f;
                mix.setSample (0, n, v);
                mix.setSample (1, n, v);
            }

            StemSeparator::Stems stems;
            const auto result = StemSeparator::separate (engine, mix, sr, stems);
            expect (result.wasOk(), result.getErrorMessage());
            if (result.failed())
                return;

            logMessage ("  " + juce::String (stems.segments) + " segments in " + juce::String (stems.processingSeconds, 1)
                        + " s on " + stems.device + " ("
                        + juce::String (juce::roundToInt (stems.processingSeconds / (length / sr) * 240.0)) + " s per 4-minute track at this speed)");

            double mixEnergy = 0.0, errorEnergy = 0.0;
            std::array<double, 4> stemEnergy {};
            for (int ch = 0; ch < 2; ++ch)
                for (int n = 0; n < length; ++n)
                {
                    double sum = 0.0;
                    for (size_t s = 0; s < 4; ++s)
                    {
                        const auto v = (double) stems.audio[s].getSample (ch, n);
                        sum += v;
                        stemEnergy[s] += v * v;
                    }
                    const auto m = (double) mix.getSample (ch, n);
                    mixEnergy += m * m;
                    errorEnergy += (sum - m) * (sum - m);
                }

            const auto snr = 10.0 * std::log10 (mixEnergy / juce::jmax (1.0e-12, errorEnergy));
            logMessage ("  stems sum to the mix within " + juce::String (snr, 1) + " dB; energy share drums/bass/other/vocals: "
                        + juce::String (stemEnergy[0] / mixEnergy, 2) + " / " + juce::String (stemEnergy[1] / mixEnergy, 2) + " / "
                        + juce::String (stemEnergy[2] / mixEnergy, 2) + " / " + juce::String (stemEnergy[3] / mixEnergy, 2));
            expectGreaterThan (snr, 12.0, "stems don't add up to the original");
            // A drum-and-bass-heavy groove with no singing: drums carry the most
            // energy, and vocals carry almost none.
            expectGreaterThan (stemEnergy[0], stemEnergy[3] * 4.0, "drums should dominate vocals on an instrumental groove");
        }
    }
};

static StemSeparatorTests stemSeparatorTests;

//==============================================================================
class RoformerTests final : public juce::UnitTest
{
public:
    RoformerTests() : juce::UnitTest ("RoFormer vocals (Best quality)", "Q Stem") {}

    void runTest() override
    {
        // STFT -> inverse STFT gives the signal back (torch.stft/istft, center=True).
        beginTest ("STFT round trip");
        {
            RoformerSeparator::Stft stft (2048, 441);
            const int length = 441 * 200;
            std::vector<float> x ((size_t) length), spec, back;
            juce::Random random (5);
            for (auto& v : x)
                v = random.nextFloat() * 2.0f - 1.0f;
            stft.forward (x.data(), length, spec);
            expectEquals (stft.numFrames (length), 201);
            expectEquals ((int) spec.size(), 201 * 1025 * 2);

            // Bin 3 of frame 100 against a direct DFT of that windowed frame.
            {
                const int t = 100, k = 3, start = t * 441 - 1024;
                double re = 0.0, im = 0.0;
                for (int n = 0; n < 2048; ++n)
                {
                    const auto w = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * n / 2048.0);
                    const auto a = -juce::MathConstants<double>::twoPi * k * n / 2048.0;
                    re += x[(size_t) (start + n)] * w * std::cos (a);
                    im += x[(size_t) (start + n)] * w * std::sin (a);
                }
                const auto at = ((size_t) t * 1025 + k) * 2;
                expectWithinAbsoluteError ((double) spec[at], re, 1.0e-3);
                expectWithinAbsoluteError ((double) spec[at + 1], im, 1.0e-3);
            }

            stft.inverse (spec, 201, back);
            expectEquals ((int) back.size(), length);
            float maxError = 0.0f;
            for (int i = 0; i < length; ++i)
                maxError = juce::jmax (maxError, std::abs (back[(size_t) i] - x[(size_t) i]));
            logMessage ("  round trip max error " + juce::String (maxError, 8));
            expectLessThan (maxError, 1.0e-5f);
        }

        // The whole vocal pipeline against Kim's demix_track + MelBandRoformer
        // in PyTorch, on a tiny random-weight model with the real model's
        // bands, STFT and chunking (tools/export_roformer_onnx.py --tiny).
        beginTest ("Vocals match Mel-Band RoFormer (PyTorch) on the tiny test model");
        {
            const auto runtime = OnnxEngine::findRuntimeLibrary();
            if (! runtime.existsAsFile())
            {
                logMessage ("  SKIPPED: no ONNX Runtime at " + runtime.getFullPathName() + " (set QSTEM_ORT_LIBRARY)");
                return;
            }

            const auto dataDir = juce::File (QSTEM_TEST_DATA_DIR);
            OnnxEngine::Options cpuOnly;
            RoformerSeparator::Model engine;
            const auto loaded = engine.load (runtime, dataDir.getChildFile ("roformer_tiny_random.onnx"), cpuOnly);
            expect (loaded.wasOk(), loaded.getErrorMessage());
            if (loaded.failed())
                return;

            const auto& info = engine.getModelInfo();
            expect (info.isRoformer());
            expectEquals (engine.numPieces(), 4, "band split, time + freq transformer (1 layer), mask");
            expectEquals (info.pieces, 4);
            expectEquals (info.segmentSamples, 352800);
            expectEquals (info.fftSize, 2048);
            expectEquals (info.hop, 441);
            expectEquals ((int) info.freqIndices.size(), 3958);

            const int length = 882000;
            juce::AudioBuffer<float> mix (2, length);
            const auto twoPi = juce::MathConstants<double>::twoPi;
            juce::uint64 lcg[2] = { 1, 2 };   // same noise floor as the reference script
            for (int n = 0; n < length; ++n)
            {
                double noise[2];
                for (int ch = 0; ch < 2; ++ch)
                {
                    lcg[ch] = (1103515245ull * lcg[ch] + 12345ull) % 2147483648ull;
                    noise[ch] = (double) lcg[ch] / 1073741824.0 - 1.0;
                }
                const auto t = n / 44100.0;
                const auto gate = std::fmod (t, 0.5) < 0.1 ? 1.0 : 0.0;
                mix.setSample (0, n, (float) (0.4 * std::sin (twoPi * 110.0 * t) + 0.2 * std::sin (twoPi * 523.25 * t)
                                              + 0.1 * std::sin (twoPi * 3000.0 * t) * gate + 0.05 * noise[0]));
                mix.setSample (1, n, (float) (0.4 * std::sin (twoPi * 110.0 * t + 0.5) + 0.2 * std::sin (twoPi * 659.25 * t)
                                              + 0.1 * std::sin (twoPi * 3000.0 * t + 1.0) * gate + 0.05 * noise[1]));
            }

            juce::AudioBuffer<float> vocals;
            int chunks = 0, progressCalls = 0, firstChunkPieces = 0;
            RoformerSeparator::Options options;
            options.onChunk = [&] (int, int, double) { ++chunks; };
            options.onFirstChunkPiece = [&] (int, double) { ++firstChunkPieces; };
            options.minRestMs = 2.0;   // rests between pieces (as on the GPU) mustn't change the result
            const auto started = juce::Time::getMillisecondCounterHiRes();
            const auto result = RoformerSeparator::separateVocals (engine, mix, 44100.0, vocals,
                                                                   [&] (float) { ++progressCalls; }, {}, options);
            expect (result.wasOk(), result.getErrorMessage());
            if (result.failed())
                return;
            logMessage ("  " + juce::String (chunks) + " chunks in "
                        + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 2) + " s");
            expectEquals (chunks, 7);    // (20 s + 2 x 4 s padding) / 4 s steps
            expectEquals (progressCalls, 7);
            expectEquals (firstChunkPieces, 4);
            expectEquals (vocals.getNumSamples(), length);

            juce::MemoryBlock referenceData;
            expect (dataDir.getChildFile ("roformer_tiny_reference_every50.f32").loadFileAsData (referenceData));
            const auto* reference = static_cast<const float*> (referenceData.getData());
            const int every = 50, points = length / every;
            expectEquals ((int) referenceData.getSize(), 2 * points * 4);

            float maxRef = 0.0f, maxError = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < points; ++i)
                {
                    const auto r = reference[(size_t) ch * (size_t) points + (size_t) i];
                    const auto v = vocals.getSample (ch, i * every);
                    maxRef = juce::jmax (maxRef, std::abs (r));
                    maxError = juce::jmax (maxError, std::abs (v - r));
                }
            logMessage ("  max error " + juce::String (maxError, 7) + " (reference peak " + juce::String (maxRef, 4) + ")");
            expectGreaterThan (maxRef, 1.0e-3f, "the reference is silent");
            // float16-stored weights: ~2e-4 of full scale against float32 PyTorch.
            expectLessThan (maxError / maxRef, 2.0e-3f, "C++ vocals differ from PyTorch");

            // The probe used to check a GPU against the CPU: identical engines agree.
            RoformerSeparator::Probe probe;
            RoformerSeparator::Model second;
            expect (second.load (runtime, dataDir.getChildFile ("roformer_tiny_random.onnx"), cpuOnly).wasOk());
            double difference = 1.0;
            expect (probe.prepare (engine, mix, 44100.0).wasOk());
            expect (probe.reference (engine).wasOk());
            expect (probe.check (second, difference).wasOk());
            expectLessThan (difference, 1.0e-5);

            // A Demucs model isn't accepted as the vocal model, and a missing piece is reported.
            RoformerSeparator::Model demucs;
            expect (demucs.load (runtime, dataDir.getChildFile ("htdemucs_tiny_random.onnx"), cpuOnly).failed());
            expect (RoformerSeparator::separateVocals (demucs, mix, 44100.0, vocals).failed());

            const auto temp = juce::File::createTempFile ("roformer");
            temp.createDirectory();
            dataDir.getChildFile ("roformer_tiny_random.onnx").copyFileTo (temp.getChildFile ("v.onnx"));
            dataDir.getChildFile ("roformer_tiny_random.p01.onnx").copyFileTo (temp.getChildFile ("v.p01.onnx"));
            RoformerSeparator::Model partial;
            const auto missing = partial.load (runtime, temp.getChildFile ("v.onnx"), cpuOnly);
            expect (missing.failed() && missing.getErrorMessage().contains ("piece 2"), missing.getErrorMessage());
            temp.deleteRecursively();
        }
    }
};

static RoformerTests roformerTests;

//==============================================================================
class StemPreviewAndExportTests final : public juce::UnitTest
{
public:
    StemPreviewAndExportTests() : juce::UnitTest ("Stem preview and export", "Q Stem") {}

    static juce::AudioBuffer<float> constant (float value, int length)
    {
        juce::AudioBuffer<float> b (2, length);
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (b.getWritePointer (ch), value, length);
        return b;
    }

    /** Renders two blocks; returns the last sample of the second (after any ramp). */
    static float render (PreviewSource& source, juce::int64 at = 0)
    {
        juce::AudioBuffer<float> out (2, 256);
        source.setNextReadPosition (at);
        for (int i = 0; i < 2; ++i)
            source.getNextAudioBlock (juce::AudioSourceChannelInfo (out));
        return out.getSample (1, 255);
    }

    void runTest() override
    {
        beginTest ("Preview plays the original until a stem is muted or soloed");
        {
            const int length = 4096;
            auto mix = std::make_shared<juce::AudioBuffer<float>> (constant (0.5f, length));
            PreviewSource source (mix);
            expectWithinAbsoluteError (render (source), 0.5f, 1.0e-6f);

            auto stems = std::make_shared<PreviewSource::StemAudio>();
            stems->push_back (constant (0.1f, length));
            stems->push_back (constant (0.2f, length));
            stems->push_back (constant (0.3f, length));
            source.setStems (stems);

            std::array<bool, PreviewSource::maxStems> audible {};
            source.setAudible (true, audible);
            expectWithinAbsoluteError (render (source), 0.5f, 1.0e-6f);

            audible[1] = true;   // solo stem 1
            source.setAudible (false, audible);
            expectWithinAbsoluteError (render (source), 0.2f, 1.0e-6f);

            audible[0] = audible[2] = true;   // everything but... all three
            source.setAudible (false, audible);
            expectWithinAbsoluteError (render (source), 0.6f, 1.0e-6f);

            beginTest ("Switching is ramped (no clicks)");
            audible.fill (false);
            audible[2] = true;
            source.setAudible (false, audible);
            juce::AudioBuffer<float> out (2, 256);
            source.setNextReadPosition (0);
            source.getNextAudioBlock (juce::AudioSourceChannelInfo (out));
            // From 0.6 to 0.3 across the block: first sample near 0.6, last near 0.3.
            expectWithinAbsoluteError (out.getSample (0, 0), 0.6f, 0.01f);
            expectWithinAbsoluteError (out.getSample (0, 255), 0.3f, 0.01f);
            float maxStep = 0.0f;
            for (int i = 1; i < 256; ++i)
                maxStep = juce::jmax (maxStep, std::abs (out.getSample (0, i) - out.getSample (0, i - 1)));
            expectLessThan (maxStep, 0.01f);

            beginTest ("Stem volumes and meters");
            {
                std::array<float, PreviewSource::maxStems> gains {}, meters {};
                gains[0] = 2.0f;  gains[1] = 0.5f;  gains[2] = 0.0f;   // +6 dB, -6 dB, -inf
                meters = gains;
                source.setGains (false, gains, meters);
                render (source);                                        // ramp to the new gains
                expectWithinAbsoluteError (render (source), 0.1f * 2.0f + 0.2f * 0.5f, 1.0e-5f);
                source.takeStemPeak (0); source.takeStemPeak (1); source.takeStemPeak (2);
                render (source);
                expectWithinAbsoluteError (source.takeStemPeak (0), 0.2f, 1.0e-5f);
                expectWithinAbsoluteError (source.takeStemPeak (1), 0.1f, 1.0e-5f);
                expectWithinAbsoluteError (source.takeStemPeak (2), 0.0f, 1.0e-6f);
                expectEquals (source.takeStemPeak (0), 0.0f, "peak is reset after reading");

                // Original playing (untouched stems): meters still show the stems at unity.
                gains.fill (0.0f);
                meters.fill (1.0f);
                source.setGains (true, gains, meters);
                render (source);
                expectWithinAbsoluteError (render (source), 0.5f, 1.0e-5f);
                expectWithinAbsoluteError (source.takeStemPeak (2), 0.3f, 1.0e-5f);

                source.setAudible (false, audible);   // back to "stem 2 only" for the next test
                render (source);
            }

            beginTest ("Preview stops cleanly at the end of the track");
            juce::AudioBuffer<float> tail (2, 256);
            tail.clear();
            source.setNextReadPosition (length - 100);
            source.getNextAudioBlock (juce::AudioSourceChannelInfo (tail));
            expectWithinAbsoluteError (tail.getSample (0, 99), 0.3f, 1.0e-6f);
            expectEquals (tail.getSample (0, 100), 0.0f);
            expectEquals (source.getNextReadPosition(), (juce::int64) length + 156);
        }

        beginTest ("Stems are saved as 24-bit WAVs that load back sample-exact");
        {
            juce::TemporaryFile tempDir;
            const auto root = tempDir.getFile();
            root.createDirectory();
            const auto track = root.getChildFile (juce::String::fromUTF8 ("Caf\xc3\xa9 Groove (Club Mix).mp3"));
            const auto folder = StemExporter::folderFor (root, track);
            expectEquals (folder.getFileName(), juce::String::fromUTF8 ("Caf\xc3\xa9 Groove (Club Mix)"));

            const int length = 48000;
            std::vector<juce::AudioBuffer<float>> stems;
            juce::Random random (7);
            for (int s = 0; s < 4; ++s)
            {
                juce::AudioBuffer<float> b (2, length);
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 0; n < length; ++n)
                        b.setSample (ch, n, (random.nextFloat() * 2.0f - 1.0f) * 0.8f);
                stems.push_back (std::move (b));
            }

            const juce::StringArray names { "drums", "bass", "other", "vocals" };
            StemExporter::Result saved;
            const auto result = StemExporter::save (stems, names, 48000.0, folder, track.getFileNameWithoutExtension(), saved);
            expect (result.wasOk(), result.getErrorMessage());
            expectEquals (saved.files.size(), 4);
            expect (! saved.usedFloat);
            expectEquals (saved.files[3].getFileName(), juce::String::fromUTF8 ("Caf\xc3\xa9 Groove (Club Mix) - Vocals.wav"));

            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            for (int s = 0; s < 4; ++s)
            {
                std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (saved.files[s]));
                expect (reader != nullptr);
                if (reader == nullptr)
                    continue;
                expectEquals ((int) reader->bitsPerSample, 24);
                expectEquals (reader->sampleRate, 48000.0);
                expectEquals ((int) reader->lengthInSamples, length);

                juce::AudioBuffer<float> back (2, length);
                reader->read (&back, 0, length, 0, true, true);
                float maxError = 0.0f;
                for (int ch = 0; ch < 2; ++ch)
                    for (int n = 0; n < length; ++n)
                        maxError = juce::jmax (maxError, std::abs (back.getSample (ch, n) - stems[(size_t) s].getSample (ch, n)));
                expectLessThan (maxError, 1.0e-6f);   // 24-bit quantisation only
            }

            // Leaves no temporary files behind.
            expectEquals (folder.getNumberOfChildFiles (juce::File::findFiles), 4);

            beginTest ("Stems carry the BPM and key tags");
            expect (TagIO::write (saved.files[0], 124.0, MusicalKey (2, MusicalKey::Mode::minor), TagIO::KeyNotation::standard).wasOk());
            const auto tags = TagIO::read (saved.files[0]);
            expect (tags.bpm.has_value() && std::abs (*tags.bpm - 124.0) < 0.01);
            expect (tags.key.has_value() && tags.key->pitchClass == 2 && tags.key->isMinor());

            beginTest ("Saving again replaces the stems");
            StemExporter::Result again;
            expect (StemExporter::save (stems, names, 48000.0, folder, track.getFileNameWithoutExtension(), again).wasOk());
            expect (again.files[0] == saved.files[0]);
            expectEquals (folder.getNumberOfChildFiles (juce::File::findFiles), 4);

            beginTest ("Stems that would clip are saved as 32-bit float");
            stems[1].setSample (0, 100, 1.4f);
            StemExporter::Result loud;
            expect (StemExporter::save (stems, names, 48000.0, folder, "Loud", loud).wasOk());
            expect (loud.usedFloat);
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (loud.files[1]));
            expect (reader != nullptr && reader->usesFloatingPointData);
            if (reader != nullptr)
            {
                juce::AudioBuffer<float> back (2, 200);
                reader->read (&back, 0, 200, 0, true, true);
                expectEquals (back.getSample (0, 100), 1.4f);
            }

            beginTest ("16-bit stems with dither load back as 16-bit");
            stems[1].setSample (0, 100, 0.5f);   // undo the loud sample
            StemExporter::Result sixteen;
            StemExporter::Options o16;
            o16.bits = 16;
            expect (StemExporter::save (stems, names, 48000.0, folder, "Sixteen", sixteen, o16).wasOk());
            expect (! sixteen.usedFloat);
            std::unique_ptr<juce::AudioFormatReader> r16 (formats.createReaderFor (sixteen.files[0]));
            expect (r16 != nullptr && r16->bitsPerSample == 16);
            if (r16 != nullptr)
            {
                juce::AudioBuffer<float> back (2, 1000);
                r16->read (&back, 0, 1000, 0, true, true);
                float maxError = 0.0f;
                for (int n = 0; n < 1000; ++n)
                    maxError = juce::jmax (maxError, std::abs (back.getSample (0, n) - stems[0].getSample (0, n)));
                expectLessThan (maxError, 2.0f / 32768.0f);   // rounding + TPDF: within 2 steps
            }

            beginTest ("BPM and key in the file names");
            {
                StemExporter::Options named;
                named.nameSuffix = "124 BPM - 8A";
                StemExporter::Result r;
                expect (StemExporter::save (stems, names, 48000.0, folder, "Named", r, named).wasOk());
                expectEquals (r.files[3].getFileName(), juce::String ("Named - Vocals - 124 BPM - 8A.wav"));
                expectEquals (StemExporter::fileNameFor ("Track", "bass", "F#m - 128 BPM", ".flac"),
                              juce::String ("Track - Bass - F#m - 128 BPM.flac"));
            }

            // Every format loads back with the right length; lossless ones sample-exact to the bit depth.
            auto checkFormat = [&] (StemExporter::Format format, int bits, float tolerance)
            {
                StemExporter::Options o;
                o.format = format;
                o.bits = bits;
                o.dither = StemExporter::Dither::off;
                StemExporter::Result r;
                const auto name = "Fmt" + StemExporter::formatName (format) + juce::String (bits);
                const auto saveResult = StemExporter::save (stems, names, 48000.0, folder, name, r, o);
                expect (saveResult.wasOk(), saveResult.getErrorMessage());
                if (saveResult.failed())
                    return;
                expect (r.files[0].hasFileExtension (StemExporter::extensionFor (format)), r.files[0].getFileName());
                std::unique_ptr<juce::AudioFormatReader> rd (formats.createReaderFor (r.files[0]));
                expect (rd != nullptr, "can't read back " + r.files[0].getFileName());
                if (rd == nullptr)
                    return;
                if (format != StemExporter::Format::mp3)
                {
                    expectEquals ((int) rd->lengthInSamples, length);
                    expectEquals ((int) rd->bitsPerSample, r.bits);
                    juce::AudioBuffer<float> back (2, length);
                    rd->read (&back, 0, length, 0, true, true);
                    float err = 0.0f;
                    for (int ch = 0; ch < 2; ++ch)
                        for (int n = 0; n < length; ++n)
                            err = juce::jmax (err, std::abs (back.getSample (ch, n) - stems[0].getSample (ch, n)));
                    expectLessThan (err, tolerance, StemExporter::formatName (format) + " differs");
                }
                else
                {
                    // MP3 frames + decoder delay: roughly the same length.
                    expectWithinAbsoluteError ((double) rd->lengthInSamples, (double) length, 4000.0);
                }
            };
            beginTest ("AIFF 16/24-bit and FLAC 16/24-bit load back");
            checkFormat (StemExporter::Format::aiff, 24, 1.0e-6f);
            checkFormat (StemExporter::Format::aiff, 16, 1.0f / 32768.0f);
            checkFormat (StemExporter::Format::flac, 24, 1.0e-6f);
            checkFormat (StemExporter::Format::flac, 16, 1.0f / 32768.0f);
            checkFormat (StemExporter::Format::aiff, 32, 1.0e-6f);   // no float AIFF: written as 24-bit
            if (StemExporter::hasMp3())
            {
                beginTest ("MP3 320 kbps stems");
                checkFormat (StemExporter::Format::mp3, 24, 1.0f);
            }
            else
            {
                StemExporter::Options mp3;
                mp3.format = StemExporter::Format::mp3;
                StemExporter::Result r;
                expect (StemExporter::save (stems, names, 48000.0, folder, "NoMp3", r, mp3).failed());
            }

            beginTest ("Clipping stems: FLAC falls back to 32-bit float WAV, or all stems are lowered equally");
            {
                stems[1].setSample (0, 100, 1.4f);
                StemExporter::Options flac;
                flac.format = StemExporter::Format::flac;
                StemExporter::Result asFloat;
                expect (StemExporter::save (stems, names, 48000.0, folder, "LoudFlac", asFloat, flac).wasOk());
                expect (asFloat.usedFloat && asFloat.format == StemExporter::Format::wav && asFloat.files[0].hasFileExtension (".wav"));

                flac.whenClipping = StemExporter::WhenClipping::lowerAll;
                StemExporter::Result lowered;
                expect (StemExporter::save (stems, names, 48000.0, folder, "LoudFlacLowered", lowered, flac).wasOk());
                expect (! lowered.usedFloat && lowered.format == StemExporter::Format::flac);
                logMessage ("  lowered by " + juce::String (lowered.loweredDb, 2) + " dB");
                expectWithinAbsoluteError (lowered.loweredDb, (double) juce::Decibels::gainToDecibels (1.4f / 0.98f), 0.01);
                std::unique_ptr<juce::AudioFormatReader> rd (formats.createReaderFor (lowered.files[1]));
                expect (rd != nullptr);
                if (rd != nullptr)
                {
                    juce::AudioBuffer<float> back (2, 200);
                    rd->read (&back, 0, 200, 0, true, true);
                    expectWithinAbsoluteError (back.getSample (0, 100), 0.98f, 1.0e-4f);
                    // Other stems lowered by the same amount.
                    std::unique_ptr<juce::AudioFormatReader> rd0 (formats.createReaderFor (lowered.files[0]));
                    juce::AudioBuffer<float> back0 (2, 200);
                    rd0->read (&back0, 0, 200, 0, true, true);
                    expectWithinAbsoluteError (back0.getSample (1, 50), stems[0].getSample (1, 50) * 0.98f / 1.4f, 1.0e-4f);
                }
                stems[1].setSample (0, 100, 0.5f);
            }

            root.deleteRecursively();
        }

        beginTest ("Dither keeps detail quieter than one 16-bit step (without it, it's lost)");
        {
            // A 1 kHz tone at a third of one 16-bit step: rounding alone turns it to silence.
            const int n = 48000;
            std::vector<float> tone ((size_t) n);
            for (int i = 0; i < n; ++i)
                tone[(size_t) i] = (float) (0.33 / 32768.0 * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * i / 48000.0));

            auto correlation = [&] (StemExporter::Dither d)
            {
                std::vector<int> q ((size_t) n);
                StemExporter::quantise (tone.data(), n, 16, d, 1234, q.data());
                double dot = 0.0, energy = 0.0;
                for (int i = 0; i < n; ++i)
                {
                    dot += q[(size_t) i] * (double) tone[(size_t) i] * 32768.0;
                    energy += (double) tone[(size_t) i] * tone[(size_t) i] * 32768.0 * 32768.0;
                }
                return dot / energy;   // 1.0 = tone fully preserved on average
            };

            const auto off = correlation (StemExporter::Dither::off);
            const auto tpdf = correlation (StemExporter::Dither::tpdf);
            logMessage ("  tone kept: no dither " + juce::String (off, 3) + ", TPDF " + juce::String (tpdf, 3));
            expectLessThan (std::abs (off), 0.01);          // gone
            expectWithinAbsoluteError (tpdf, 1.0, 0.1);     // there, under smooth noise
        }

        beginTest ("Noise shaping moves the noise up, away from the low and mid range");
        {
            const int n = 1 << 16;
            std::vector<float> signal ((size_t) n);
            juce::Random random (9);
            for (auto& x : signal)
                x = (random.nextFloat() * 2.0f - 1.0f) * 0.5f;

            auto lowFrequencyNoise = [&] (StemExporter::Dither d)
            {
                std::vector<int> q ((size_t) n);
                StemExporter::quantise (signal.data(), n, 16, d, 77, q.data());
                // Error, smoothed over 16 samples = what's below ~1.5 kHz at 48 kHz.
                double low = 0.0, sum = 0.0;
                std::vector<double> err ((size_t) n);
                for (int i = 0; i < n; ++i)
                    err[(size_t) i] = q[(size_t) i] - (double) signal[(size_t) i] * 32768.0;
                for (int i = 0; i < n; ++i)
                {
                    sum += err[(size_t) i] - (i >= 16 ? err[(size_t) (i - 16)] : 0.0);
                    low += (sum / 16.0) * (sum / 16.0);
                }
                return low / n;
            };

            const auto flat = lowFrequencyNoise (StemExporter::Dither::tpdf);
            const auto shaped = lowFrequencyNoise (StemExporter::Dither::shaped);
            logMessage ("  low-frequency noise: TPDF " + juce::String (flat, 4) + ", shaped " + juce::String (shaped, 4));
            expectLessThan (shaped, flat * 0.25);
        }
    }
};

static StemPreviewAndExportTests stemPreviewAndExportTests;

//==============================================================================
class SeparationSafetyTests final : public juce::UnitTest
{
public:
    SeparationSafetyTests() : juce::UnitTest ("Separation safety (crash guard, log)", "Q Stem") {}

    static void setEnv (const char* name, const juce::String& value)
    {
       #if defined (_WIN32)
        _putenv_s (name, value.toRawUTF8());
       #else
        if (value.isEmpty())
            unsetenv (name);
        else
            setenv (name, value.toRawUTF8(), 1);
       #endif
    }

    static void writeMarker (const juce::File& folder, int pid, double boot)
    {
        folder.getChildFile ("Running").createDirectory();
        juce::XmlElement xml ("GpuWork");
        xml.setAttribute ("pid", pid);
        xml.setAttribute ("boot", boot);
        xml.setAttribute ("started", "earlier");
        xml.setAttribute ("step", "loading the model onto the GPU");
        xml.writeTo (folder.getChildFile ("Running").getChildFile ("gpu-" + juce::String (pid) + ".marker"));
    }

    void runTest() override
    {
        using namespace SeparationSafety;

        juce::TemporaryFile temp;
        const auto dir = temp.getFile();
        dir.createDirectory();
        setEnv ("QSTEM_SETTINGS_DIR", dir.getFullPathName());

        beginTest ("CPU (full) is the default, and the choice is remembered");
        expect (getProcessor() == Processor::cpuFull);
        setProcessor (Processor::cpuLight);
        expect (getProcessor() == Processor::cpuLight);
        setProcessor (Processor::gpu);
        expect (getProcessor() == Processor::gpu);

        beginTest ("CPU (full) uses every physical core, light about half");
        const auto cores = juce::SystemStats::getNumPhysicalCpus();
        expectEquals (cpuThreads (Processor::cpuFull), juce::jlimit (1, 16, cores));
        expect (cpuThreads (Processor::cpuLight) >= 1 && cpuThreads (Processor::cpuLight) <= juce::jmax (1, cores / 2));

        beginTest ("v0.2.1's saved \"cpu\" setting means CPU (full)");
        dir.getChildFile ("Separation.settings").replaceWithText ("<QStemSeparation processor=\"cpu\"/>");
        expect (getProcessor() == Processor::cpuFull);
        setProcessor (Processor::gpu);

        beginTest ("Our own GPU run in progress is not mistaken for a crash");
        markGpuWorkStarted ("separating on the GPU");
        expect (! checkForGpuCrash());
        expect (getProcessor() == Processor::gpu);
        markGpuWorkFinished();
        expectEquals (dir.getChildFile ("Running").getNumberOfChildFiles (juce::File::findFiles), 0);

        beginTest ("The log is on disk line by line, with the system details");
        beginLog ("test.wav on GPU (fast)");
        log ("Creating the DirectML (GPU) session");
        const auto text = logFile().loadFileAsString();
        expect (text.contains ("CPU: ") && text.contains ("RAM: "));
        expect (text.contains ("Creating the DirectML (GPU) session"));

        beginTest ("A GPU run from a Q Stem that's gone switches to CPU and keeps its log");
        writeMarker (dir, 0x7ffffff0, juce::Time::currentTimeMillis() / 1000.0 - 3600.0);
        expect (! gpuHasFailedBefore());
        expect (checkForGpuCrash());
        expect (getProcessor() == Processor::cpuFull);
        expect (gpuHasFailedBefore());   // choosing GPU again will ask first
        expect (getCrashNotice().contains ("loading the model onto the GPU"));
        expect (crashLogFile().loadFileAsString().contains ("Creating the DirectML (GPU) session"));
        expectEquals (dir.getChildFile ("Running").getNumberOfChildFiles (juce::File::findFiles), 0);
        expect (! checkForGpuCrash());   // handled once

        beginTest ("A marker from before a PC restart counts as a crash, even with a live process id");
        clearCrashNotice();
        setProcessor (Processor::gpu);
        // This process is alive, but the marker's boot time is a day off.
        markGpuWorkStarted ("separating on the GPU");
        auto marker = dir.getChildFile ("Running").findChildFiles (juce::File::findFiles, false, "gpu-*.marker")[0];
        auto xml = juce::parseXML (marker);
        xml->setAttribute ("boot", xml->getDoubleAttribute ("boot") - 86400.0);
        xml->writeTo (marker);
        expect (checkForGpuCrash());
        expect (getProcessor() == Processor::cpuFull);
        expect (getCrashNotice().contains ("the PC restarted"));

        beginTest ("A completed GPU run clears the GPU warning");
        noteGpuRunCompleted();
        expect (! gpuHasFailedBefore());

        beginTest ("QSTEM_PROCESSOR overrides the setting (for testing)");
        setEnv ("QSTEM_PROCESSOR", "gpu");
        expect (getProcessor() == Processor::gpu);
        setEnv ("QSTEM_PROCESSOR", "cpu-light");
        expect (getProcessor() == Processor::cpuLight);
        setEnv ("QSTEM_PROCESSOR", {});

        setEnv ("QSTEM_SETTINGS_DIR", {});
        dir.deleteRecursively();
    }
};

static SeparationSafetyTests separationSafetyTests;

//==============================================================================
class GpuPowerCapTests final : public juce::UnitTest
{
public:
    GpuPowerCapTests() : juce::UnitTest ("GPU (gentle) power cap", "Q Stem") {}

    /** A pretend RX 5600 XT. */
    struct FakeGpu final : public GpuPowerCap::Backend
    {
        GpuPowerCap::Tuning state;
        GpuPowerCap::Ranges ranges;
        juce::StringArray calls;
        bool failApply = false, supported = true;
        bool savedOnDiskWhenCapped = false;

        FakeGpu()
        {
            state.atFactory = true;  state.hasGfx = true;  state.hasPower = true;
            state.minFreq = 800;  state.maxFreq = 1750;  state.voltage = 1120;  state.powerLimit = 0;
            ranges.minFreqLow = 500;  ranges.minFreqHigh = 2000;
            ranges.maxFreqLow = 800;  ranges.maxFreqHigh = 2000;
            ranges.voltageLow = 750;  ranges.voltageHigh = 1200;
            ranges.powerLow = -20;    ranges.powerHigh = 20;
        }

        juce::Result open() override                { calls.add ("open"); return juce::Result::ok(); }
        juce::String gpuName() override             { return "Fake RX 5600 XT"; }
        juce::Result read (GpuPowerCap::Tuning& t, GpuPowerCap::Ranges& r) override
        {
            t = state;
            if (! supported)
                t.hasGfx = t.hasPower = false;
            r = ranges;
            return juce::Result::ok();
        }
        juce::Result apply (const GpuPowerCap::Tuning& t) override
        {
            calls.add ("apply " + juce::String (t.maxFreq) + " MHz " + juce::String (t.powerLimit) + "%");
            if (t.maxFreq < state.maxFreq)
                savedOnDiskWhenCapped = GpuPowerCap::detail::hasRecovery();
            if (failApply)
                return juce::Result::fail ("value out of range");
            state.minFreq = t.minFreq;  state.maxFreq = t.maxFreq;  state.voltage = t.voltage;  state.powerLimit = t.powerLimit;
            state.atFactory = false;
            return juce::Result::ok();
        }
        juce::Result resetToFactory() override
        {
            calls.add ("reset");
            state = FakeGpu().state;
            return juce::Result::ok();
        }
        double watts() override         { return state.maxFreq < 1000 ? 55.0 : 150.0; }
        int clockMHz() override         { return state.maxFreq; }
        double temperature() override   { return 50.0; }
    };

    void runTest() override
    {
        using namespace GpuPowerCap;
        juce::TemporaryFile temp;
        const auto dir = temp.getFile();
        dir.createDirectory();
        SeparationSafetyTests::setEnv ("QSTEM_SETTINGS_DIR", dir.getFullPathName());
        juce::StringArray logLines;
        auto log = [&] (const juce::String& line) { logLines.add (line); };

        beginTest ("The strongest cap: lowest max clock and power limit, safe voltage");
        {
            FakeGpu gpu;
            const auto cap = capFor (gpu.state, gpu.ranges, 0);
            expectEquals (cap.maxFreq, 800);
            expectEquals (cap.powerLimit, -20);
            expect (cap.minFreq <= cap.maxFreq - 100);
            expect (cap.voltage >= 750 && cap.voltage < 1120);
            const auto milder = capFor (gpu.state, gpu.ranges, 2);
            expect (milder.maxFreq > cap.maxFreq && milder.maxFreq < 1750);
            expect (milder.powerLimit > cap.powerLimit && milder.powerLimit <= 0);
        }

        beginTest ("A card that reports empty clock ranges only gets its power limit lowered");
        {
            FakeGpu gpu;
            gpu.ranges.maxFreqLow = gpu.ranges.maxFreqHigh = 0;
            gpu.ranges.voltageLow = gpu.ranges.voltageHigh = 0;
            const auto cap = capFor (gpu.state, gpu.ranges, 0);
            expect (! cap.hasGfx);
            expect (cap.hasPower);
            expectEquals (cap.powerLimit, -20);
        }

        beginTest ("Settings are on disk before the cap, and restored after (factory -> reset)");
        {
            FakeGpu gpu;
            {
                ScopedCap cap (gpu, log);
                expect (cap.begin (0).wasOk());
                expect (gpu.savedOnDiskWhenCapped);
                expectEquals (gpu.state.maxFreq, 800);
                expect (cap.readings().contains ("55 W"));
            }   // destructor restores
            expect (gpu.calls.contains ("reset"));
            expectEquals (gpu.state.maxFreq, 1750);
            expect (! detail::hasRecovery());
        }

        beginTest ("Custom settings are put back exactly");
        {
            FakeGpu gpu;
            gpu.state.atFactory = false;
            gpu.state.maxFreq = 1600;  gpu.state.voltage = 1050;  gpu.state.powerLimit = -5;
            ScopedCap cap (gpu, log);
            expect (cap.begin (0).wasOk());
            cap.end();
            expectEquals (gpu.state.maxFreq, 1600);
            expectEquals (gpu.state.voltage, 1050);
            expectEquals (gpu.state.powerLimit, -5);
            expect (! gpu.calls.contains ("reset"));
        }

        beginTest ("If the cap can't be applied, the card is left as it was and the GPU isn't used");
        {
            FakeGpu gpu;
            gpu.failApply = true;
            ScopedCap cap (gpu, log);
            expect (cap.begin (0).failed());
            expect (! cap.isActive());
            expect (! detail::hasRecovery());
        }

        beginTest ("A card without tuning controls is refused");
        {
            FakeGpu gpu;
            gpu.supported = false;
            ScopedCap cap (gpu, log);
            expect (cap.begin (0).failed());
            expect (gpu.calls.size() == 1);   // only "open", nothing applied
        }

        beginTest ("After a crash mid-run, the next launch restores the card");
        {
            FakeGpu gpu;
            gpu.state.atFactory = false;
            gpu.state.maxFreq = 1600;
            // A run from a process that's gone, settings still capped.
            Tuning saved = gpu.state;
            detail::saveForRecovery (saved);
            SeparationSafety::setSetting ("gpuTuningOwner", "2147483600,1000.0");
            gpu.state.maxFreq = 800;
            gpu.state.powerLimit = -20;

            expect (recoverIfNeeded (gpu, log));
            expectEquals (gpu.state.maxFreq, 1600);
            expectEquals (gpu.state.powerLimit, 0);
            expect (! detail::hasRecovery());
            expect (! recoverIfNeeded (gpu, log));   // once only
        }

        beginTest ("A run in progress in this process is left alone");
        {
            FakeGpu gpu;
            ScopedCap cap (gpu, log);
            expect (cap.begin (0).wasOk());
            FakeGpu other;
            expect (! recoverIfNeeded (other, log));
            ScopedCap second (other, log);
            expect (second.begin (0).failed());   // "another Q Stem is using GPU (gentle)"
            cap.end();
            expect (! detail::hasRecovery());
        }

        SeparationSafetyTests::setEnv ("QSTEM_SETTINGS_DIR", {});
        dir.deleteRecursively();
    }
};

static GpuPowerCapTests gpuPowerCapTests;

//==============================================================================
/** The app's real playback chain: AudioTransportSource -> PreviewSource,
    set up exactly as TrackSession does it. */
class PlaybackChainTests final : public juce::UnitTest
{
public:
    PlaybackChainTests() : juce::UnitTest ("Playback chain", "Q Stem") {}

    void runTest() override
    {
        for (const auto deviceRate : { 44100.0, 48000.0 })
        {
            beginTest ("A 44.1 kHz track plays through a " + juce::String (deviceRate, 0) + " Hz device");

            const int length = 44100 * 5;
            auto mix = std::make_shared<juce::AudioBuffer<float>> (2, length);
            for (int n = 0; n < length; ++n)
                for (int ch = 0; ch < 2; ++ch)
                    mix->setSample (ch, n, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * n / 44100.0));

            juce::AudioTransportSource transport;
            transport.prepareToPlay (512, deviceRate);            // device starts first (processor prepareToPlay)
            auto source = std::make_unique<PreviewSource> (mix);
            transport.setSource (source.get(), 0, nullptr, 44100.0, 2);   // then a track is loaded
            transport.setGain (1.0f);
            transport.start();
            expect (transport.isPlaying());

            juce::AudioBuffer<float> block (2, 512);
            double energy = 0.0;
            for (int i = 0; i < 100; ++i)
            {
                block.clear();
                juce::AudioSourceChannelInfo info (&block, 0, 512);
                transport.getNextAudioBlock (info);
                energy += block.getRMSLevel (0, 0, 512);
            }

            logMessage ("  position " + juce::String (transport.getCurrentPosition(), 3) + " s, mean RMS " + juce::String (energy / 100.0, 3));
            expectGreaterThan (energy / 100.0, 0.2, "no sound");
            expectWithinAbsoluteError (transport.getCurrentPosition(), 100.0 * 512.0 / deviceRate, 0.05);

            transport.setSource (nullptr);
        }
    }
};

static PlaybackChainTests playbackChainTests;

//==============================================================================
// "Send to clip" (ARA): what a clip plays, and how it's kept in the song.
#include "ARA/ClipStems.h"

class ClipStemsTests final : public juce::UnitTest
{
public:
    ClipStemsTests() : juce::UnitTest ("Send stems to a clip", "Q Stem") {}

    void runTest() override
    {
        auto stems = std::make_shared<ClipStems::Stems>();
        for (int s = 0; s < 4; ++s)
        {
            juce::AudioBuffer<float> b (2, 1000);
            for (int i = 0; i < 1000; ++i)
            {
                b.setSample (0, i, 0.1f * (float) (s + 1));    // stem s: 0.1, 0.2, 0.3, 0.4 (left)
                b.setSample (1, i, -0.1f * (float) (s + 1));   // and negative (right)
            }
            stems->push_back (std::move (b));
        }

        ClipStems clip;
        clip.stems = stems;
        clip.start = 500;             // stems begin 500 samples into the clip
        clip.sampleRate = 44100.0;
        clip.gains = { 0.0f, 0.0f, 0.0f, 1.0f };   // "vocals only"

        beginTest ("Renders the chosen stems where they are, leaves the rest alone");
        {
            juce::AudioBuffer<float> out (2, 256);
            out.clear();
            // clip samples 400..655: the first 100 are before the stems
            const auto part = clip.render (400, 256, out, 0);
            expectEquals ((int) part.getStart(), 500);
            expectEquals ((int) part.getLength(), 156);
            expectEquals (out.getSample (0, 99), 0.0f, "before the stems: untouched");
            expectWithinAbsoluteError (out.getSample (0, 100), 0.4f, 1.0e-6f);
            expectWithinAbsoluteError (out.getSample (1, 255), -0.4f, 1.0e-6f);
        }

        beginTest ("No vocals = the other three summed; mono output sums the sides");
        {
            clip.gains = { 1.0f, 1.0f, 1.0f, 0.0f };
            juce::AudioBuffer<float> out (2, 10);
            out.clear();
            expectEquals ((int) clip.render (600, 10, out, 0).getLength(), 10);
            expectWithinAbsoluteError (out.getSample (0, 5), 0.6f, 1.0e-6f);
            juce::AudioBuffer<float> mono (1, 10);
            mono.clear();
            clip.render (600, 10, mono, 0);
            expectWithinAbsoluteError (mono.getSample (0, 5), 0.0f, 1.0e-6f);   // +0.6 and -0.6 halved
            juce::AudioBuffer<float> after (2, 10);
            after.clear();
            expect (clip.render (1600, 10, after, 0).isEmpty(), "past the end: nothing");
        }

        beginTest ("Store: find / replace / remove");
        ClipStemsStore store;
        struct Counter final : ClipStemsStore::Listener
        {
            int calls = 0;
            std::string last;
            void clipStemsChanged (const std::string& id) override { ++calls; last = id; }
        } counter;
        store.addListener (&counter);
        {
            store.set ("clip-A", std::make_shared<ClipStems> (clip));
            expect (store.find ("clip-A") != nullptr);
            expect (store.find ("clip-B") == nullptr);
            store.remove ("clip-A");
            expect (store.find ("clip-A") == nullptr);
            store.noteRestoreFailure ("clip-C", "Vocals", "missing file");
            expectEquals (counter.calls, 3, "editors hear about set, remove and failed restores");
            expectEquals (juce::String (counter.last), juce::String ("clip-C"));
            expect (store.restoreFailure ("clip-C").contains ("missing file"));
            store.set ("clip-C", std::make_shared<ClipStems> (clip));
            expect (store.restoreFailure ("clip-C").isEmpty(), "a later send clears the failure");
            store.remove ("clip-C");
        }
        store.removeListener (&counter);

        beginTest ("Song archive: written, read back, stems reloaded from files (and turned back up)");
        {
            juce::TemporaryFile folderTemp;
            const auto folder = folderTemp.getFile();
            folder.createDirectory();
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            juce::WavAudioFormat wav;
            ClipStems saved = clip;
            saved.loweredDb = 6.0;   // the files were saved 6 dB down
            for (int s = 0; s < 4; ++s)
            {
                const auto file = folder.getChildFile ("Stem " + juce::String (s) + ".wav");
                juce::AudioBuffer<float> quieter;
                quieter.makeCopyOf ((*stems)[(size_t) s]);
                quieter.applyGain (juce::Decibels::decibelsToGain (-6.0f));
                std::unique_ptr<juce::OutputStream> os (new juce::FileOutputStream (file));
                auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (44100.0).withNumChannels (2)
                                                      .withBitsPerSample (32)
                                                      .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
                w->writeFromAudioSampleBuffer (quieter, 0, quieter.getNumSamples());
                saved.files.add (file.getFullPathName());
            }
            saved.label = "No vocals";
            store.set ("clip-A", std::make_shared<ClipStems> (saved));
            store.set ("clip-B", std::make_shared<ClipStems> (clip));

            juce::MemoryOutputStream archive;
            const std::vector<std::string> only { "clip-A" };
            store.write (archive, &only);

            juce::MemoryInputStream in (archive.getData(), archive.getDataSize(), false);
            std::vector<ClipStemsStore::Archived> entries;
            expect (ClipStemsStore::read (in, entries));
            expectEquals ((int) entries.size(), 1, "only the clips asked for");
            expectEquals (juce::String (entries[0].modificationID), juce::String ("clip-A"));
            expectEquals (entries[0].label, juce::String ("No vocals"));
            expectEquals ((int) entries[0].start, 500);
            expectEquals (entries[0].files.size(), 4);

            ClipStems restored;
            const auto loaded = ClipStemsStore::load (entries[0], restored);
            expect (loaded.wasOk(), loaded.getErrorMessage());
            juce::AudioBuffer<float> out (2, 10);
            out.clear();
            restored.render (600, 10, out, 0);
            expectWithinAbsoluteError (out.getSample (0, 3), 0.6f, 1.0e-5f, "same level as before saving");

            // Missing file / MP3: refused (the clip then plays its original).
            auto broken = entries[0];
            broken.files.set (2, folder.getChildFile ("gone.wav").getFullPathName());
            ClipStems none;
            expect (ClipStemsStore::load (broken, none).failed());
            broken.files.set (2, folder.getChildFile ("stem.mp3").getFullPathName());
            expect (ClipStemsStore::load (broken, none).failed());

            // Empty archive (v0.4.0 songs) reads as "nothing".
            juce::MemoryInputStream empty (nullptr, 0, false);
            expect (ClipStemsStore::read (empty, entries) && entries.empty());
            folder.deleteRecursively();
        }
    }
};

static ClipStemsTests clipStemsTests;
