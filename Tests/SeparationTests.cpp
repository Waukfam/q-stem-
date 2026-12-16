#include <juce_core/juce_core.h>
#include "Separation/DemucsSpectrogram.h"
#include "Separation/StemSeparator.h"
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
    }
};

static StemSeparatorTests stemSeparatorTests;
