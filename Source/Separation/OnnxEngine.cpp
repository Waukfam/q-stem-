#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#else
 #include <dlfcn.h>
#endif

#include "OnnxEngine.h"

#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#undef ORT_API_MANUAL_INIT

#if defined (_WIN32)
 #include <dml_provider_factory.h>
 #include <d3d12.h>
 #include <dxgi1_4.h>
 #include <wrl/client.h>
 #pragma comment (lib, "d3d12.lib")
 #pragma comment (lib, "dxgi.lib")
#endif

namespace
{
    constexpr int specChannels = 4;      // L re, L im, R re, R im
    constexpr int specBins     = 2048;

    /** Loads the runtime library by full path. On Windows its folder is
        searched first for its own dependencies (DirectML.dll). */
    struct RuntimeLibrary
    {
        ~RuntimeLibrary()
        {
            // Deliberately not unloaded: ONNX Runtime keeps global state and
            // threads that must outlive any session; the OS frees it on exit.
        }

        juce::String open (const juce::File& file)
        {
           #if defined (_WIN32)
            handle = (void*) LoadLibraryExW (file.getFullPathName().toWideCharPointer(), nullptr,
                                             LOAD_WITH_ALTERED_SEARCH_PATH);
            if (handle == nullptr)
                return "Couldn't load " + file.getFullPathName() + " (Windows error " + juce::String ((int) GetLastError()) + ").";
           #else
            handle = dlopen (file.getFullPathName().toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
            if (handle == nullptr)
                return "Couldn't load " + file.getFullPathName() + ": " + juce::String (dlerror());
           #endif
            return {};
        }

        void* symbol (const char* name) const
        {
           #if defined (_WIN32)
            return (void*) GetProcAddress ((HMODULE) handle, name);
           #else
            return dlsym (handle, name);
           #endif
        }

        void* handle = nullptr;
    };

    juce::String lookup (const Ort::ModelMetadata& metadata, const char* key)
    {
        Ort::AllocatorWithDefaultOptions allocator;
        auto value = metadata.LookupCustomMetadataMapAllocated (key, allocator);
        return value != nullptr ? juce::String::fromUTF8 (value.get()) : juce::String();
    }
}

//==============================================================================
struct OnnxEngine::Impl
{
    RuntimeLibrary library;
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> session;
    juce::File modelFile;
    ModelInfo info;
    OnnxEngine::Options loadOptions;
    bool usingGpu = false;
    juce::String deviceNote;   // e.g. why the GPU isn't being used
    juce::String runtimeVersion;
    int cpuThreads = 0;
    bool disableMetacommands = false;
    bool disableGraphFusion = false;
    int graphOptimization = 3;
    bool useSoftwareGpu = false;
    juce::File runtimeFile;
    std::function<void (const juce::String&)> log;

    void note (const juce::String& line) const
    {
        if (log)
            log (line);
    }

    std::unique_ptr<Ort::Session> createSession (bool gpu, juce::String& error)
    {
        try
        {
            Ort::SessionOptions options;
            options.SetGraphOptimizationLevel (graphOptimization <= 0 ? GraphOptimizationLevel::ORT_DISABLE_ALL
                                               : graphOptimization == 1 ? GraphOptimizationLevel::ORT_ENABLE_BASIC
                                               : graphOptimization == 2 ? GraphOptimizationLevel::ORT_ENABLE_EXTENDED
                                                                        : GraphOptimizationLevel::ORT_ENABLE_ALL);

            // Power: a fixed, modest number of CPU threads, and no spinning
            // (ONNX Runtime otherwise keeps idle threads busy-waiting at 100%).
            if (cpuThreads > 0)
                options.SetIntraOpNumThreads (cpuThreads);
            options.SetInterOpNumThreads (1);
            options.AddConfigEntry ("session.intra_op.allow_spinning", "0");
            options.AddConfigEntry ("session.inter_op.allow_spinning", "0");
            options.AddConfigEntry ("session.set_denormal_as_zero", "1");

            if (gpu)
            {
               #if defined (_WIN32)
                // DirectML requires these two settings.
                options.DisableMemPattern();
                options.SetExecutionMode (ExecutionMode::ORT_SEQUENTIAL);

                // DirectML compiles the whole model into one graph unless told not to
                // (this ignores the optimisation level). Some drivers/builds get that
                // single huge graph wrong, so it can be switched off.
                if (disableGraphFusion)
                    options.AddConfigEntry ("ep.dml.disable_graph_fusion", "1");

                if (useSoftwareGpu)
                {
                    // Diagnosis: DirectML on WARP (Microsoft's software GPU).
                    // ONNX Runtime refuses software adapters by device id, so
                    // create the D3D12 + DirectML devices ourselves.
                    using Microsoft::WRL::ComPtr;
                    ComPtr<IDXGIFactory4> factory;
                    ComPtr<IDXGIAdapter> warp;
                    ComPtr<ID3D12Device> d3d;
                    if (FAILED (CreateDXGIFactory1 (IID_PPV_ARGS (&factory))) || FAILED (factory->EnumWarpAdapter (IID_PPV_ARGS (&warp)))
                        || FAILED (D3D12CreateDevice (warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS (&d3d))))
                        throw Ort::Exception ("Couldn't create a WARP (software) D3D12 device", ORT_FAIL);

                    // Use the DirectML.dll next to onnxruntime.dll (newer than Windows' own).
                    using CreateDevice = HRESULT (WINAPI*) (ID3D12Device*, DML_CREATE_DEVICE_FLAGS, REFIID, void**);
                    auto* dmlModule = LoadLibraryExW (runtimeFile.getSiblingFile ("DirectML.dll").getFullPathName().toWideCharPointer(),
                                                      nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
                    auto create = dmlModule != nullptr ? reinterpret_cast<CreateDevice> (reinterpret_cast<void*> (GetProcAddress (dmlModule, "DMLCreateDevice"))) : nullptr;
                    ComPtr<IDMLDevice> dmlDevice;
                    if (create == nullptr || FAILED (create (d3d.Get(), DML_CREATE_DEVICE_FLAG_NONE, IID_PPV_ARGS (&dmlDevice))))
                        throw Ort::Exception ("Couldn't create a DirectML device on WARP", ORT_FAIL);

                    D3D12_COMMAND_QUEUE_DESC queueDesc {};
                    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
                    ComPtr<ID3D12CommandQueue> queue;
                    if (FAILED (d3d->CreateCommandQueue (&queueDesc, IID_PPV_ARGS (&queue))))
                        throw Ort::Exception ("Couldn't create a D3D12 command queue on WARP", ORT_FAIL);

                    const OrtDmlApi* dml = nullptr;
                    Ort::ThrowOnError (Ort::GetApi().GetExecutionProviderApi ("DML", ORT_API_VERSION, reinterpret_cast<const void**> (&dml)));
                    if (dml == nullptr)
                        throw Ort::Exception ("DirectML isn't available in this ONNX Runtime build", ORT_FAIL);
                    Ort::ThrowOnError (dml->SessionOptionsAppendExecutionProvider_DML1 (options, dmlDevice.Get(), queue.Get()));
                }
                else if (disableMetacommands)
                {
                    // The generic API is the one that takes DirectML's options.
                    const char* keys[]   = { "device_id", "disable_metacommands" };
                    const char* values[] = { "0", "true" };
                    Ort::ThrowOnError (Ort::GetApi().SessionOptionsAppendExecutionProvider (options, "DML", keys, values, 2));
                }
                else
                {
                    const OrtDmlApi* dml = nullptr;
                    Ort::ThrowOnError (Ort::GetApi().GetExecutionProviderApi ("DML", ORT_API_VERSION,
                                                                              reinterpret_cast<const void**> (&dml)));
                    if (dml == nullptr)
                        throw Ort::Exception ("DirectML isn't available in this ONNX Runtime build", ORT_FAIL);

                    Ort::ThrowOnError (dml->SessionOptionsAppendExecutionProvider_DML (options, 0));
                }
               #else
                error = "GPU acceleration is only available on Windows (DirectML)";
                return nullptr;
               #endif
            }

            note (gpu ? "Creating the DirectML (GPU) session (driver kernels " + juce::String (disableMetacommands ? "off" : "on")
                        + ", graph fusion " + juce::String (disableGraphFusion ? "off" : "on")
                        + ", graph optimisation level " + juce::String (graphOptimization) + "): compiling the model for the graphics card..."
                      : "Creating the CPU session (" + (cpuThreads > 0 ? juce::String (cpuThreads) + (cpuThreads == 1 ? " thread" : " threads") : juce::String ("all cores")) + ")...");
            const auto started = juce::Time::getMillisecondCounterHiRes();

           #if defined (_WIN32)
            const auto path = modelFile.getFullPathName();
            auto newSession = std::make_unique<Ort::Session> (*env, path.toWideCharPointer(), options);
            note (juce::String (gpu ? "GPU" : "CPU") + " session ready in "
                  + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s");
            return newSession;
           #else
            const auto path = modelFile.getFullPathName();
            auto newSession = std::make_unique<Ort::Session> (*env, path.toRawUTF8(), options);
            note (juce::String (gpu ? "GPU" : "CPU") + " session ready in "
                  + juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s");
            return newSession;
           #endif
        }
        catch (const Ort::Exception& e)
        {
            error = juce::String::fromUTF8 (e.what());
            note ("Session failed: " + error);
            return nullptr;
        }
    }
};

OnnxEngine::OnnxEngine() : impl (std::make_unique<Impl>()) {}

OnnxEngine::~OnnxEngine()
{
    impl->session.reset();
    impl->env.reset();
}

//==============================================================================
juce::File OnnxEngine::findRuntimeLibrary()
{
    if (const auto overridePath = juce::SystemStats::getEnvironmentVariable ("QSTEM_ORT_LIBRARY", {}); overridePath.isNotEmpty())
        return juce::File (overridePath);

   #if defined (_WIN32)
    const juce::String name { "onnxruntime.dll" };
   #elif defined (__APPLE__)
    const juce::String name { "libonnxruntime.dylib" };
   #else
    const juce::String name { "libonnxruntime.so" };
   #endif

    // Standalone app: next to the .exe. Plugin: Q Stem's Program Files folder.
    const juce::File candidates[] =
    {
        juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("Runtime").getChildFile (name),
        juce::File::getSpecialLocation (juce::File::globalApplicationsDirectory).getChildFile ("Q Stem").getChildFile ("Runtime").getChildFile (name),
    };

    for (const auto& file : candidates)
        if (file.existsAsFile())
            return file;

    return candidates[1];
}

juce::File OnnxEngine::findModel (const juce::String& fileName)
{
    if (const auto dir = juce::SystemStats::getEnvironmentVariable ("QSTEM_MODEL_DIR", {}); dir.isNotEmpty())
        return juce::File (dir).getChildFile (fileName);

    const juce::File candidates[] =
    {
        juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("Models").getChildFile (fileName),
        juce::File::getSpecialLocation (juce::File::globalApplicationsDirectory).getChildFile ("Q Stem").getChildFile ("Models").getChildFile (fileName),
    };

    for (const auto& file : candidates)
        if (file.existsAsFile())
            return file;

    return candidates[1];
}

//==============================================================================
juce::Result OnnxEngine::load (const juce::File& runtimeLibrary, const juce::File& model, const Options& loadOptions)
{
    const auto preferGpu = loadOptions.preferGpu;
    impl->cpuThreads = loadOptions.cpuThreads;
    impl->disableMetacommands = loadOptions.disableMetacommands;
    impl->disableGraphFusion = loadOptions.disableGraphFusion;
    impl->loadOptions = loadOptions;
    impl->graphOptimization = loadOptions.graphOptimization;
    impl->useSoftwareGpu = loadOptions.useSoftwareGpu;
    impl->runtimeFile = runtimeLibrary;
    impl->log = loadOptions.log;
    impl->note ("Runtime: " + runtimeLibrary.getFullPathName());
    impl->note ("Model: " + model.getFullPathName() + " (" + juce::File::descriptionOfSizeInBytes (model.getSize()) + ")");

    if (! runtimeLibrary.existsAsFile())
        return juce::Result::fail ("The separation runtime is missing (" + runtimeLibrary.getFullPathName()
                                   + "). Reinstall Q Stem to restore it.");

    if (! model.existsAsFile())
        return juce::Result::fail ("The separation model is missing (" + model.getFullPathName()
                                   + "). Reinstall Q Stem to restore it.");

    if (impl->library.handle == nullptr)
    {
        if (const auto error = impl->library.open (runtimeLibrary); error.isNotEmpty())
            return juce::Result::fail (error);

        using GetApiBase = const OrtApiBase* (ORT_API_CALL*) ();
        auto getApiBase = reinterpret_cast<GetApiBase> (impl->library.symbol ("OrtGetApiBase"));
        if (getApiBase == nullptr)
            return juce::Result::fail ("The separation runtime looks damaged (no OrtGetApiBase). Reinstall Q Stem.");

        const auto* api = getApiBase()->GetApi (ORT_API_VERSION);
        if (api == nullptr)
            return juce::Result::fail ("The separation runtime is an older version than Q Stem expects ("
                                       + juce::String::fromUTF8 (getApiBase()->GetVersionString()) + "). Reinstall Q Stem.");

        Ort::InitApi (api);
        impl->runtimeVersion = juce::String::fromUTF8 (getApiBase()->GetVersionString());
        impl->note ("ONNX Runtime " + impl->runtimeVersion + " loaded");
    }

    try
    {
        if (impl->env == nullptr)
            impl->env = std::make_unique<Ort::Env> (ORT_LOGGING_LEVEL_WARNING, "QStem");
    }
    catch (const Ort::Exception& e)
    {
        return juce::Result::fail ("The separation runtime couldn't start: " + juce::String::fromUTF8 (e.what()));
    }

    impl->modelFile = model;
    impl->session.reset();
    impl->usingGpu = false;
    impl->deviceNote.clear();

    juce::String error;
    if (preferGpu)
    {
        impl->session = impl->createSession (true, error);
        impl->usingGpu = impl->session != nullptr;
        if (! impl->usingGpu)
            impl->deviceNote = error;
    }

    if (impl->session == nullptr && preferGpu && ! loadOptions.fallBackToCpu)
        return juce::Result::fail ("The GPU couldn't be used: " + impl->deviceNote);

    if (impl->session == nullptr)
    {
        juce::String cpuError;
        impl->session = impl->createSession (false, cpuError);
        if (impl->session == nullptr)
            return juce::Result::fail ("The separation model couldn't be loaded: " + cpuError);
    }

    if (loadOptions.anyModel)
        return juce::Result::ok();

    // Model description written by tools/export_htdemucs_onnx.py.
    try
    {
        const auto metadata = impl->session->GetModelMetadata();
        impl->info.sources = juce::StringArray::fromTokens (lookup (metadata, "qstem.sources"), ",", {});
        impl->info.sampleRate = lookup (metadata, "qstem.samplerate").getDoubleValue();
        impl->info.segmentSamples = lookup (metadata, "qstem.segment_samples").getIntValue();
        impl->info.name = lookup (metadata, "qstem.model");
        impl->info.onlySource = lookup (metadata, "qstem.only_source");

        if (const auto kind = lookup (metadata, "qstem.kind"); kind.isNotEmpty())
            impl->info.kind = kind;
        if (impl->info.isRoformer())
        {
            impl->info.fftSize = lookup (metadata, "qstem.n_fft").getIntValue();
            impl->info.hop = lookup (metadata, "qstem.hop").getIntValue();
            impl->info.numOverlap = juce::jmax (2, lookup (metadata, "qstem.num_overlap").getIntValue());
            impl->info.pieces = juce::jmax (1, lookup (metadata, "qstem.pieces").getIntValue());
            impl->info.piece = lookup (metadata, "qstem.piece").getIntValue();
            impl->info.freqIndices.clear();
            for (const auto& token : juce::StringArray::fromTokens (lookup (metadata, "qstem.freq_indices"), ",", {}))
                impl->info.freqIndices.push_back (token.getIntValue());

            const auto rows = 2 * (impl->info.fftSize / 2 + 1);
            const auto badIndex = std::any_of (impl->info.freqIndices.begin(), impl->info.freqIndices.end(),
                                               [rows] (int i) { return i < 0 || i >= rows; });
            const auto needsBands = impl->info.piece == 0;   // only the first piece describes the bands
            if (impl->info.fftSize < 256 || impl->info.hop <= 0 || badIndex
                || (needsBands && impl->info.freqIndices.empty()))
                return juce::Result::fail ("The RoFormer model's description is incomplete. Reinstall Q Stem.");
        }
    }
    catch (const Ort::Exception& e)
    {
        return juce::Result::fail ("The separation model has no description: " + juce::String::fromUTF8 (e.what()));
    }

    if (impl->info.sources.isEmpty() || impl->info.segmentSamples <= 0 || impl->info.sampleRate <= 0.0)
        return juce::Result::fail ("The separation model file isn't one Q Stem recognises.");

    return juce::Result::ok();
}

bool OnnxEngine::isLoaded() const noexcept                         { return impl->session != nullptr; }
const OnnxEngine::ModelInfo& OnnxEngine::getModelInfo() const noexcept { return impl->info; }
bool OnnxEngine::isUsingGpu() const noexcept                       { return impl->usingGpu; }
const OnnxEngine::Options& OnnxEngine::getLoadOptions() const noexcept { return impl->loadOptions; }

juce::String OnnxEngine::getDeviceName() const
{
    if (impl->usingGpu)
        return "GPU (DirectML)";
    return "CPU";
}

juce::String OnnxEngine::getRuntimeVersion() const { return impl->runtimeVersion; }

juce::String OnnxEngine::getGpuNote() const
{
    return impl->usingGpu ? juce::String() : impl->deviceNote;
}

//==============================================================================
juce::Result OnnxEngine::runWithTestInputs (juce::uint32 seed, std::vector<std::vector<float>>& outputs,
                                            juce::StringArray& outputNames)
{
    if (impl->session == nullptr)
        return juce::Result::fail ("not loaded");

    try
    {
        Ort::AllocatorWithDefaultOptions allocator;
        auto memory = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);
        auto& session = *impl->session;

        std::vector<std::string> inNames, outNamesStore;
        std::vector<std::vector<float>> inData;
        std::vector<std::vector<int64_t>> inShapes;
        std::vector<Ort::Value> inputs;

        for (size_t i = 0; i < session.GetInputCount(); ++i)
        {
            inNames.push_back (session.GetInputNameAllocated (i, allocator).get());
            const auto typeInfo = session.GetInputTypeInfo (i);   // keep alive while 'info' is used
            const auto info = typeInfo.GetTensorTypeAndShapeInfo();
            if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
                return juce::Result::fail ("input " + juce::String (inNames.back()) + " isn't float");
            auto shape = info.GetShape();
            size_t count = 1;
            for (auto& d : shape)
            {
                if (d < 0) d = 1;
                count *= (size_t) d;
            }
            juce::Random random ((juce::int64) seed + (juce::int64) i * 7919);
            std::vector<float> data (count);
            for (auto& x : data)
                x = 0.5f + random.nextFloat();
            inShapes.push_back (shape);
            inData.push_back (std::move (data));
        }
        for (size_t i = 0; i < inNames.size(); ++i)
            inputs.push_back (Ort::Value::CreateTensor<float> (memory, inData[i].data(), inData[i].size(),
                                                              inShapes[i].data(), inShapes[i].size()));

        for (size_t i = 0; i < session.GetOutputCount(); ++i)
            outNamesStore.push_back (session.GetOutputNameAllocated (i, allocator).get());

        std::vector<const char*> inPtrs, outPtrs;
        for (auto& n : inNames)        inPtrs.push_back (n.c_str());
        for (auto& n : outNamesStore)  outPtrs.push_back (n.c_str());

        auto results = session.Run (Ort::RunOptions { nullptr }, inPtrs.data(), inputs.data(), inputs.size(),
                                    outPtrs.data(), outPtrs.size());
        outputs.clear();
        outputNames.clear();
        for (size_t i = 0; i < results.size(); ++i)
        {
            outputNames.add (juce::String (outNamesStore[i]));
            const auto info = results[i].GetTensorTypeAndShapeInfo();
            if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            {
                outputs.emplace_back();
                continue;
            }
            const auto* data = results[i].GetTensorData<float>();
            outputs.emplace_back (data, data + info.GetElementCount());
        }
        return juce::Result::ok();
    }
    catch (const Ort::Exception& e)
    {
        return juce::Result::fail (juce::String::fromUTF8 (e.what()));
    }
}

juce::Result OnnxEngine::runNamed (const float* mix, const float* mag, const std::vector<std::string>& names,
                                   std::vector<std::vector<float>>& results)
{
    if (impl->session == nullptr)
        return juce::Result::fail ("The separation model isn't loaded.");

    const auto segment = (int64_t) impl->info.segmentSamples;
    const auto frames  = (int64_t) ((segment + 1023) / 1024);
    const std::array<int64_t, 3> mixShape { 1, 2, segment };
    const std::array<int64_t, 4> magShape { 1, specChannels, specBins, frames };

    try
    {
        auto memory = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);
        std::array<Ort::Value, 2> inputs
        {
            Ort::Value::CreateTensor<float> (memory, const_cast<float*> (mix), (size_t) (2 * segment), mixShape.data(), mixShape.size()),
            Ort::Value::CreateTensor<float> (memory, const_cast<float*> (mag), (size_t) (specChannels * specBins * frames), magShape.data(), magShape.size())
        };
        const char* inputNames[] = { "mix", "mag" };
        std::vector<const char*> outputNames;
        for (const auto& n : names)
            outputNames.push_back (n.c_str());

        auto outputs = impl->session->Run (Ort::RunOptions { nullptr }, inputNames, inputs.data(), 2,
                                           outputNames.data(), outputNames.size());
        results.clear();
        for (auto& value : outputs)
        {
            const auto info = value.GetTensorTypeAndShapeInfo();
            const auto count = info.GetElementCount();
            if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            {
                results.emplace_back();   // not float: not compared
                continue;
            }
            const auto* data = value.GetTensorData<float>();
            results.emplace_back (data, data + count);
        }
        return juce::Result::ok();
    }
    catch (const Ort::Exception& e)
    {
        return juce::Result::fail (juce::String::fromUTF8 (e.what()));
    }
}

juce::Result OnnxEngine::run (const float* mix, const float* mag,
                              std::vector<float>& specOut, std::vector<float>& timeOut)
{
    if (impl->session == nullptr)
        return juce::Result::fail ("The separation model isn't loaded.");

    const auto segment = (int64_t) impl->info.segmentSamples;
    const auto frames  = (int64_t) ((segment + 1023) / 1024);
    const auto sources = (int64_t) impl->info.sources.size();

    const std::array<int64_t, 3> mixShape { 1, 2, segment };
    const std::array<int64_t, 4> magShape { 1, specChannels, specBins, frames };

    auto attempt = [&]() -> juce::Result
    {
        auto memory = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);

        std::array<Ort::Value, 2> inputs
        {
            Ort::Value::CreateTensor<float> (memory, const_cast<float*> (mix), (size_t) (2 * segment), mixShape.data(), mixShape.size()),
            Ort::Value::CreateTensor<float> (memory, const_cast<float*> (mag), (size_t) (specChannels * specBins * frames), magShape.data(), magShape.size())
        };

        const char* inputNames[]  = { "mix", "mag" };
        const char* outputNames[] = { "spec_out", "time_out" };

        auto outputs = impl->session->Run (Ort::RunOptions { nullptr }, inputNames, inputs.data(), 2, outputNames, 2);

        const auto specCount = (size_t) (sources * specChannels * specBins * frames);
        const auto timeCount = (size_t) (sources * 2 * segment);

        if (outputs[0].GetTensorTypeAndShapeInfo().GetElementCount() != specCount
            || outputs[1].GetTensorTypeAndShapeInfo().GetElementCount() != timeCount)
            return juce::Result::fail ("The separation model returned an unexpected shape.");

        const auto* spec = outputs[0].GetTensorData<float>();
        const auto* time = outputs[1].GetTensorData<float>();
        specOut.assign (spec, spec + specCount);
        timeOut.assign (time, time + timeCount);
        return juce::Result::ok();
    };

    return runWithFallback (attempt);
}

juce::Result OnnxEngine::runWithFallback (const std::function<juce::Result()>& attempt)
{
    try
    {
        return attempt();
    }
    catch (const Ort::Exception& e)
    {
        if (! impl->usingGpu)
            return juce::Result::fail ("Separation failed: " + juce::String::fromUTF8 (e.what()));

        // The GPU failed mid-way (driver issue, out of video memory...): switch
        // to the CPU for the rest of the session and retry this segment.
        impl->deviceNote = juce::String::fromUTF8 (e.what());
        impl->note ("GPU error during separation: " + impl->deviceNote + " -> switching to the CPU");
        juce::String error;
        impl->session = impl->createSession (false, error);
        impl->usingGpu = false;
        if (impl->session == nullptr)
            return juce::Result::fail ("Separation failed on the GPU and the CPU fallback couldn't start: " + error);
    }

    try
    {
        return attempt();
    }
    catch (const Ort::Exception& e)
    {
        return juce::Result::fail ("Separation failed: " + juce::String::fromUTF8 (e.what()));
    }
}

juce::Result OnnxEngine::runTensor (const float* input, const std::vector<int64_t>& shape,
                                    std::vector<float>& output, std::vector<int64_t>& outShape)
{
    if (impl->session == nullptr)
        return juce::Result::fail ("The separation model isn't loaded.");
    if (! impl->info.isRoformer())
        return juce::Result::fail ("This isn't a RoFormer model piece.");

    size_t count = 1;
    for (auto d : shape)
        count *= (size_t) d;

    return runWithFallback ([&]() -> juce::Result
    {
        auto memory = Ort::MemoryInfo::CreateCpu (OrtArenaAllocator, OrtMemTypeDefault);
        auto tensor = Ort::Value::CreateTensor<float> (memory, const_cast<float*> (input), count, shape.data(), shape.size());
        const char* inputNames[]  = { "x" };
        const char* outputNames[] = { "y" };
        auto outputs = impl->session->Run (Ort::RunOptions { nullptr }, inputNames, &tensor, 1, outputNames, 1);
        const auto info = outputs[0].GetTensorTypeAndShapeInfo();
        outShape = info.GetShape();
        const auto* data = outputs[0].GetTensorData<float>();
        output.assign (data, data + info.GetElementCount());
        return juce::Result::ok();
    });
}

