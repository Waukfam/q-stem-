// QStemGpuDiag: finds where DirectML's results start to differ from the CPU's.
//
// Runs one segment of a synthetic groove through the CPU and through a
// "candidate" (DirectML on Microsoft's software GPU, WARP, or a real GPU),
// compares the final outputs, and, given a debug model whose intermediate
// tensors are outputs (tools/make_debug_model.py), bisects to the first
// intermediate that differs and prints the nodes around it.
//
//   QStemGpuDiag --runtime onnxruntime.dll --model htdemucs.onnx
//                [--folded htdemucs_folded.onnx]
//                [--debug-model htdemucs_debug.onnx --debug-list htdemucs_debug.txt]
//                [--candidate warp|gpu|cpu] [--candidate-debug-model other.onnx]
//
// Lines starting with "DIAG:" are the results.

#include <juce_core/juce_core.h>
#include "Separation/OnnxEngine.h"
#include "Separation/StemSeparator.h"
#include "Separation/RoformerSeparator.h"

#include <cmath>
#include <iostream>
#include <map>

namespace
{
    void say (const juce::String& line)
    {
        std::cout << line << std::endl;
    }

    juce::String arg (const juce::StringArray& args, const juce::String& name, const juce::String& fallback = {})
    {
        const auto i = args.indexOf (name);
        return i >= 0 && i + 1 < args.size() ? args[i + 1] : fallback;
    }

    juce::AudioBuffer<float> groove()
    {
        // 12 s at 44.1 kHz: kick, hats, bass, chords, a vocal-ish line.
        const double sr = 44100.0, beat = 60.0 / 124.0, twoPi = juce::MathConstants<double>::twoPi;
        const int length = (int) (12.0 * sr);
        juce::AudioBuffer<float> mix (2, length);
        juce::Random random (3);
        for (int n = 0; n < length; ++n)
        {
            const auto t = n / sr;
            const auto ph = std::fmod (t, beat) / beat;
            const auto off = std::fmod (t + beat / 2.0, beat) / beat;
            const auto kick = std::sin (twoPi * (50.0 + 120.0 * std::exp (-ph * 20.0)) * t) * std::exp (-ph * 8.0);
            const auto hat = (random.nextDouble() * 2.0 - 1.0) * std::exp (-off * 40.0) * 0.15;
            const auto bass = 0.25 * std::sin (twoPi * 73.42 * t) * (std::fmod (t, beat / 2.0) < beat * 0.3 ? 1.0 : 0.0);
            const auto chords = 0.06 * (std::sin (twoPi * 293.66 * t) + std::sin (twoPi * 349.23 * t) + std::sin (twoPi * 440.0 * t));
            const auto voice = 0.12 * std::sin (twoPi * (587.33 + 15.0 * std::sin (twoPi * 5.0 * t)) * t) * (std::fmod (t, 4.0) < 2.0 ? 1.0 : 0.0);
            const auto v = (float) (0.5 * kick + hat + bass + chords + voice) * 0.8f;
            mix.setSample (0, n, v);
            mix.setSample (1, n, v * 0.97f);
        }
        return mix;
    }

    struct Diff { double relative = 0.0, peak = 0.0; bool compared = false; juce::String note; };

    Diff compare (const std::vector<float>& reference, const std::vector<float>& candidate)
    {
        Diff d;
        if (reference.empty() && candidate.empty())
            return d;   // not a float tensor
        if (reference.size() != candidate.size())
        {
            d.compared = true;
            d.relative = 1.0e9;
            d.note = "sizes differ: " + juce::String ((int) reference.size()) + " vs " + juce::String ((int) candidate.size());
            return d;
        }
        double peak = 0.0, diff = 0.0;
        bool nonFinite = false;
        for (size_t i = 0; i < reference.size(); ++i)
        {
            if (! std::isfinite (candidate[i]))  { nonFinite = true; continue; }
            peak = juce::jmax (peak, (double) std::abs (reference[i]));
            diff = juce::jmax (diff, (double) std::abs ((double) reference[i] - candidate[i]));
        }
        d.compared = true;
        d.peak = peak;
        d.relative = nonFinite ? 1.0e9 : diff / juce::jmax (1.0e-6, peak);
        if (nonFinite)
            d.note = "NaN/inf";
        return d;
    }

    bool gNoFusion = false, gNoMetacommands = false;
    int gOpt = 3;

    OnnxEngine::Options optionsFor (const juce::String& kind)
    {
        OnnxEngine::Options o;
        o.disableGraphFusion = gNoFusion;
        o.disableMetacommands = gNoMetacommands;
        o.graphOptimization = gOpt;
        o.preferGpu = kind != "cpu";
        o.fallBackToCpu = false;
        o.useSoftwareGpu = kind == "warp";
        o.log = [] (const juce::String& line) { say ("    " + line); };
        return o;
    }

    juce::Result load (OnnxEngine& engine, const juce::File& runtime, const juce::File& model, const juce::String& kind)
    {
        OnnxEngine::Options o;
        o.disableGraphFusion = gNoFusion;
        o.disableMetacommands = gNoMetacommands;
        o.graphOptimization = gOpt;
        o.preferGpu = kind != "cpu";
        o.fallBackToCpu = false;
        o.useSoftwareGpu = kind == "warp";
        o.log = [] (const juce::String& line) { say ("    " + line); };
        return engine.load (runtime, model, o);
    }
}

int main (int argc, char** argv)
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));

    const juce::File runtime (arg (args, "--runtime"));
    const juce::File model (arg (args, "--model"));
    gNoFusion = args.contains ("--no-fusion");
    gNoMetacommands = args.contains ("--no-metacommands");
    gOpt = arg (args, "--opt", "3").getIntValue();
    const juce::File folded (arg (args, "--folded"));
    const juce::File debugModel (arg (args, "--debug-model"));
    const juce::File debugList (arg (args, "--debug-list"));
    const juce::File candidateDebugModel (arg (args, "--candidate-debug-model", debugModel.getFullPathName()));
    const auto candidateKind = arg (args, "--candidate", "warp");
    const auto threshold = arg (args, "--threshold", "0.01").getDoubleValue();

    // ---- Op zoo: every distinct single operation, CPU vs candidate.
    if (const juce::File zoo (arg (args, "--zoo")); zoo.isDirectory() && runtime.existsAsFile())
    {
        const auto lines = juce::StringArray::fromLines (zoo.getChildFile ("list.txt").loadFileAsString());
        say ("Op zoo: " + juce::String (lines.size()) + " single-op models, candidate " + candidateKind);
        int tested = 0, wrong = 0, failed = 0;
        juce::StringArray wrongOps;

        for (const auto& line : lines)
        {
            const auto parts = juce::StringArray::fromTokens (line, "\t", {});
            if (parts.size() < 3)
                continue;
            const auto file = zoo.getChildFile (parts[0]);

            auto loadAny = [&] (OnnxEngine& e, const juce::String& kind)
            {
                OnnxEngine::Options o;
                o.preferGpu = kind != "cpu";
                o.fallBackToCpu = false;
                o.useSoftwareGpu = kind == "warp";
                o.anyModel = true;
                o.graphOptimization = arg (args, "--opt", "3").getIntValue();
                return e.load (runtime, file, o);
            };

            OnnxEngine reference, candidate;
            std::vector<std::vector<float>> a, b;
            juce::StringArray names;
            auto r = loadAny (reference, "cpu");
            if (r.wasOk()) r = reference.runWithTestInputs (1234, a, names);
            if (r.failed())
            {
                say ("  skip " + parts[0] + ": CPU: " + r.getErrorMessage().substring (0, 160));
                continue;
            }
            r = loadAny (candidate, candidateKind);
            if (r.wasOk()) r = candidate.runWithTestInputs (1234, b, names);
            ++tested;
            if (r.failed())
            {
                ++failed;
                say ("DIAG: op " + parts[1] + " (" + parts[2] + ") FAILED to run on " + candidateKind + ": "
                     + r.getErrorMessage().substring (0, 200) + "  inputs " + parts[3]);
                continue;
            }

            double worst = 0.0;
            juce::String note;
            for (size_t k = 0; k < a.size() && k < b.size(); ++k)
            {
                const auto d = compare (a[k], b[k]);
                if (d.compared && d.relative > worst)
                {
                    worst = d.relative;
                    note = d.note;
                }
            }
            if (worst > threshold)
            {
                ++wrong;
                wrongOps.addIfNotAlreadyThere (parts[1]);
                say ("DIAG: op " + parts[1] + " WRONG on " + candidateKind + ": difference " + juce::String (worst, 6)
                     + (note.isNotEmpty() ? " " + note : juce::String()) + "  node " + parts[2] + "  inputs " + parts[3]
                     + "  file " + parts[0]);
            }
        }

        say ("DIAG: op zoo summary: " + juce::String (tested) + " tested, " + juce::String (wrong) + " wrong, "
             + juce::String (failed) + " failed to run" + (wrongOps.isEmpty() ? juce::String() : "; wrong ops: " + wrongOps.joinIntoString (", ")));
        if (! model.existsAsFile())
            return 0;
    }

    if (! runtime.existsAsFile() || ! model.existsAsFile())
    {
        say ("usage: QStemGpuDiag --runtime <onnxruntime> --model <htdemucs.onnx> [--folded f] [--debug-model m --debug-list l] [--candidate warp|gpu|cpu]");
        return 2;
    }

    say ("Candidate: " + candidateKind + ", threshold " + juce::String (threshold));

    // ---- Inputs: one segment from the middle of a synthetic groove.
    OnnxEngine cpu;
    if (auto r = load (cpu, runtime, model, "cpu"); r.failed())
    {
        say ("DIAG: CPU engine failed: " + r.getErrorMessage());
        return 1;
    }
    const auto mix = groove();

    // ---- RoFormer vocal model ("Best"): one 8 s chunk on the candidate vs the CPU.
    if (cpu.getModelInfo().isRoformer())
    {
        const auto label = arg (args, "--label", "RoFormer vocal model");
        RoformerSeparator::Probe rp;
        RoformerSeparator::Model cpuModel, candidate;
        if (auto r = cpuModel.load (runtime, model, optionsFor ("cpu")); r.failed())       { say ("DIAG: " + label + ": CPU load failed: " + r.getErrorMessage()); return 1; }
        if (auto r = rp.prepare (cpuModel, mix, 44100.0); r.failed())                     { say ("DIAG: " + label + ": " + r.getErrorMessage()); return 1; }
        if (auto r = rp.reference (cpuModel); r.failed())                                 { say ("DIAG: " + label + ": CPU run failed: " + r.getErrorMessage()); return 1; }
        if (auto r = candidate.load (runtime, model, optionsFor (candidateKind)); r.failed()) { say ("DIAG: " + label + ": candidate load failed: " + r.getErrorMessage()); return 1; }
        say ("    " + juce::String (candidate.numPieces()) + " pieces");
        double difference = 0.0;
        const auto started = juce::Time::getMillisecondCounterHiRes();
        if (auto r = rp.check (candidate, difference); r.failed())               { say ("DIAG: " + label + ": candidate run failed: " + r.getErrorMessage()); return 1; }
        say ("DIAG: " + label + (gNoFusion ? " [fusion off" : " [fusion on") + ", opt " + juce::String (gOpt) + "]: " + candidateKind
             + " vs CPU mask difference " + juce::String (difference * 100.0, 6) + "% of full scale -> "
             + (difference <= 0.02 ? "CORRECT" : "WRONG") + " (" + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s)");
        return 0;
    }

    StemSeparator::Probe probe;
    if (auto r = probe.prepare (cpu, mix, 44100.0); r.failed())   { say ("DIAG: prepare failed: " + r.getErrorMessage()); return 1; }
    if (auto r = probe.reference (cpu); r.failed())                { say ("DIAG: CPU run failed: " + r.getErrorMessage()); return 1; }

    // ---- Final outputs, for the model and (optionally) its folded version.
    auto finalCheck = [&] (const juce::File& file, const juce::String& label)
    {
        say ("Final outputs, " + label + " (" + file.getFileName() + "), graph fusion " + (gNoFusion ? "off" : "on")
             + ", optimisation " + juce::String (gOpt) + ":");
        OnnxEngine reference, candidate;
        StemSeparator::Probe p;
        if (auto r = load (reference, runtime, file, "cpu"); r.failed())        { say ("DIAG: " + label + ": CPU load failed: " + r.getErrorMessage()); return; }
        if (auto r = p.prepare (reference, mix, 44100.0); r.failed())          { say ("DIAG: " + label + ": " + r.getErrorMessage()); return; }
        if (auto r = p.reference (reference); r.failed())                      { say ("DIAG: " + label + ": " + r.getErrorMessage()); return; }
        if (auto r = load (candidate, runtime, file, candidateKind); r.failed()) { say ("DIAG: " + label + ": candidate load failed: " + r.getErrorMessage()); return; }
        double difference = 0.0;
        const auto started = juce::Time::getMillisecondCounterHiRes();
        if (auto r = p.check (candidate, difference); r.failed())              { say ("DIAG: " + label + ": candidate run failed: " + r.getErrorMessage()); return; }
        say ("DIAG: " + label + (gNoFusion ? " [fusion off" : " [fusion on") + ", opt " + juce::String (gOpt) + "]: " + candidateKind + " vs CPU difference " + juce::String (difference * 100.0, 6) + "% of full scale -> "
             + (difference <= 0.02 ? "CORRECT" : "WRONG") + " (" + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s)");
    };

    finalCheck (model, arg (args, "--label", "model"));
    if (folded.existsAsFile())
        finalCheck (folded, arg (args, "--second-label", "folded model"));

    // ---- Bisection over intermediates.
    if (! debugModel.existsAsFile() || ! debugList.existsAsFile())
        return 0;

    struct Entry { std::string name; juce::String op, node; int index = 0; };
    std::vector<Entry> entries;
    for (const auto& line : juce::StringArray::fromLines (debugList.loadFileAsString()))
    {
        const auto parts = juce::StringArray::fromTokens (line, "\t", {});
        if (parts.size() >= 4)
            entries.push_back ({ parts[0].toStdString(), parts[1], parts[2], parts[3].getIntValue() });
    }
    say ("Intermediates listed: " + juce::String ((int) entries.size()));
    if (entries.empty())
        return 0;

    OnnxEngine cpuDebug, candidateDebug;
    if (auto r = load (cpuDebug, runtime, debugModel, "cpu"); r.failed())                       { say ("DIAG: debug CPU load failed: " + r.getErrorMessage()); return 1; }
    if (auto r = load (candidateDebug, runtime, candidateDebugModel, candidateKind); r.failed()) { say ("DIAG: debug candidate load failed: " + r.getErrorMessage()); return 1; }

    // Scan in execution order, a batch of tensors per run. The model has
    // parallel branches, so "bad from here on" isn't true and bisection would
    // mislead; the first differing tensor in order is the true first one (all
    // its inputs come earlier and matched).
    std::map<int, Diff> cache;
    const int batch = juce::jmax (1, arg (args, "--batch", "40").getIntValue());
    const int count = (int) entries.size();
    int firstBad = -1;

    for (int start = 0; start < count && firstBad < 0; start += batch)
    {
        const auto end = juce::jmin (count, start + batch);
        std::vector<std::string> names;
        for (int i = start; i < end; ++i)
            names.push_back (entries[(size_t) i].name);

        std::vector<std::vector<float>> a, b;
        if (auto r = cpuDebug.runNamed (probe.mixInput().data(), probe.magInput().data(), names, a); r.failed())
        {
            say ("DIAG: CPU run failed: " + r.getErrorMessage());
            return 1;
        }
        const auto started = juce::Time::getMillisecondCounterHiRes();
        if (auto r = candidateDebug.runNamed (probe.mixInput().data(), probe.magInput().data(), names, b); r.failed())
        {
            say ("DIAG: candidate run failed on tensors " + juce::String (start) + "-" + juce::String (end - 1) + ": " + r.getErrorMessage());
            return 1;
        }
        say ("  tensors " + juce::String (start) + "-" + juce::String (end - 1) + " compared ("
             + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s)");

        for (int i = start; i < end; ++i)
        {
            cache[i] = compare (a[(size_t) (i - start)], b[(size_t) (i - start)]);
            if (firstBad < 0 && cache[i].compared && cache[i].relative > threshold)
                firstBad = i;
        }
    }

    auto describe = [&] (int i)
    {
        const auto& d = cache[i];
        return "#" + juce::String (i) + " " + entries[(size_t) i].op + " " + entries[(size_t) i].node + ": "
               + (d.compared ? "difference " + juce::String (d.relative, 6) + " (CPU peak " + juce::String (d.peak, 4) + ")"
                             : juce::String ("not compared")) + (d.note.isNotEmpty() ? " " + d.note : juce::String());
    };

    if (firstBad < 0)
    {
        say ("DIAG: all " + juce::String (count) + " intermediates match (largest difference below " + juce::String (threshold) + ")");
        return 0;
    }

    say ("DIAG: first differing intermediate: " + describe (firstBad) + ", tensor " + juce::String (entries[(size_t) firstBad].name));
    say ("Before it, and the next few:");
    for (int i = juce::jmax (0, firstBad - 8); i <= juce::jmin (count - 1, firstBad + 4); ++i)
        if (cache.count (i) != 0)
            say ("  " + describe (i));

    return 0;
}
