#pragma once

#include <functional>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>
#include <memory>
#include <vector>

/**
    Runs the exported Demucs network with ONNX Runtime.

    The runtime library (onnxruntime.dll + DirectML.dll on Windows) is loaded
    at run time from Q Stem's own install folder, not linked. That way:
      - the plugin still loads in Studio Pro if the runtime is missing (only
        separation is unavailable, with a clear message);
      - our copy is used even if the DAW or Windows has a different
        onnxruntime.dll loaded (Windows ships one for Windows ML).

    The GPU (DirectML) is tried first. If it can't be used, or a run fails on
    it, the engine falls back to the CPU and says so in getDeviceName().
*/
class OnnxEngine
{
public:
    struct ModelInfo
    {
        juce::StringArray sources;      // e.g. drums, bass, other, vocals
        double       sampleRate = 44100.0;
        int          segmentSamples = 0;
        juce::String name;
        /** A specialist (e.g. HTDemucs-FT) is only trusted for this source; empty = all. */
        juce::String onlySource;

        /** "demucs" (default) or "roformer" (Mel-Band RoFormer: masks for mel bands). */
        juce::String kind = "demucs";
        /** RoFormer only: STFT size and hop, chunk overlap (chunks per chunk length),
            and which STFT rows (frequency * 2 + channel) feed the bands, in order
            (in piece 0 only). The network comes in 'pieces' files run one after
            another; this file is number 'piece'. */
        int fftSize = 0, hop = 0, numOverlap = 2;
        std::vector<int> freqIndices;
        int pieces = 1, piece = 0;

        bool isRoformer() const noexcept { return kind == "roformer"; }
    };

    OnnxEngine();
    ~OnnxEngine();

    /** Default locations, overridable with QSTEM_ORT_LIBRARY / QSTEM_MODEL_DIR. */
    static juce::File findRuntimeLibrary();
    static juce::File findModel (const juce::String& fileName);

    struct Options
    {
        bool preferGpu = false;
        /** If the GPU can't be used, run on the CPU instead of failing. */
        bool fallBackToCpu = true;
        /** CPU threads ONNX Runtime may use (0 = its default: all cores). */
        int cpuThreads = 0;
        /** DirectML: don't use the driver's own optimised kernels
            ("metacommands"); use DirectML's generic shaders instead. Slower,
            but avoids driver bugs that return wrong numbers. */
        bool disableMetacommands = false;
        /** DirectML: run the operations one by one instead of compiling the
            whole model into a single DirectML graph ("graph fusion"). */
        bool disableGraphFusion = false;
        /** Graph optimisation: 0 none, 1 basic, 2 extended, 3 all (default). */
        int graphOptimization = 3;
        /** Diagnosis only (Windows): run DirectML on Microsoft's software GPU
            (WARP), so a machine without a graphics card can test DirectML. */
        bool useSoftwareGpu = false;
        /** Diagnosis only: accept models without Q Stem's description. */
        bool anyModel = false;
        /** Receives each step (for the diagnostic log). Called on the loading thread. */
        std::function<void (const juce::String&)> log;
    };

    juce::Result load (const juce::File& runtimeLibrary, const juce::File& model, const Options&);
    juce::Result load (const juce::File& runtimeLibrary, const juce::File& model, bool preferGpu)
    {
        Options options;
        options.preferGpu = preferGpu;
        return load (runtimeLibrary, model, options);
    }

    /** Diagnosis: runs one segment and returns the named float tensors
        (graph outputs of a debug model). No CPU fallback. */
    juce::Result runNamed (const float* mix, const float* mag, const std::vector<std::string>& names,
                           std::vector<std::vector<float>>& results);

    /** Diagnosis: runs whatever model is loaded with deterministic inputs
        (floats uniform in [0.5, 1.5) from 'seed', same on every device) and
        returns its float outputs in order (non-float outputs come back empty). */
    juce::Result runWithTestInputs (juce::uint32 seed, std::vector<std::vector<float>>& outputs,
                                    juce::StringArray& outputNames);

    /** The runtime's version, e.g. "1.24.4" (empty until loaded). */
    juce::String getRuntimeVersion() const;

    bool isLoaded() const noexcept;
    const ModelInfo& getModelInfo() const noexcept;
    juce::String getDeviceName() const;          // "GPU (DirectML)" or "CPU"
    juce::String getGpuNote() const;             // why the GPU isn't being used (empty if it is)
    bool isUsingGpu() const noexcept;
    /** The options of the last load() (to load another model the same way). */
    const Options& getLoadOptions() const noexcept;

    /** One segment through the network. 'mix' is [2, segment], 'mag' is
        [4, 2048, frames]. Outputs: spec [S, 4, 2048, frames], time [S, 2, segment].
        Thread-safe with respect to itself (call from one thread at a time). */
    juce::Result run (const float* mix, const float* mag,
                      std::vector<float>& specOut, std::vector<float>& timeOut);

    /** RoFormer pieces: input "x" of 'shape' -> output "y" (its shape in outShape).
        Same GPU-to-CPU fallback as run(). */
    juce::Result runTensor (const float* input, const std::vector<int64_t>& shape,
                            std::vector<float>& output, std::vector<int64_t>& outShape);

private:
    /** Runs 'attempt'; if it throws on the GPU, switches to the CPU for the rest
        of the session and tries once more. */
    juce::Result runWithFallback (const std::function<juce::Result()>& attempt);

    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OnnxEngine)
};
