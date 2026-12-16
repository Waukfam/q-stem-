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
    bool usingGpu = false;
    juce::String deviceNote;   // e.g. why the GPU isn't being used

    std::unique_ptr<Ort::Session> createSession (bool gpu, juce::String& error)
    {
        try
        {
            Ort::SessionOptions options;
            options.SetGraphOptimizationLevel (GraphOptimizationLevel::ORT_ENABLE_ALL);

            if (gpu)
            {
               #if defined (_WIN32)
                // DirectML requires these two settings.
                options.DisableMemPattern();
                options.SetExecutionMode (ExecutionMode::ORT_SEQUENTIAL);

                const OrtDmlApi* dml = nullptr;
                Ort::ThrowOnError (Ort::GetApi().GetExecutionProviderApi ("DML", ORT_API_VERSION,
                                                                          reinterpret_cast<const void**> (&dml)));
                if (dml == nullptr)
                    throw Ort::Exception ("DirectML isn't available in this ONNX Runtime build", ORT_FAIL);

                Ort::ThrowOnError (dml->SessionOptionsAppendExecutionProvider_DML (options, 0));
               #else
                error = "GPU acceleration is only available on Windows (DirectML)";
                return nullptr;
               #endif
            }

           #if defined (_WIN32)
            const auto path = modelFile.getFullPathName();
            return std::make_unique<Ort::Session> (*env, path.toWideCharPointer(), options);
           #else
            const auto path = modelFile.getFullPathName();
            return std::make_unique<Ort::Session> (*env, path.toRawUTF8(), options);
           #endif
        }
        catch (const Ort::Exception& e)
        {
            error = juce::String::fromUTF8 (e.what());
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
juce::Result OnnxEngine::load (const juce::File& runtimeLibrary, const juce::File& model, bool preferGpu)
{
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

    if (impl->session == nullptr)
    {
        juce::String cpuError;
        impl->session = impl->createSession (false, cpuError);
        if (impl->session == nullptr)
            return juce::Result::fail ("The separation model couldn't be loaded: " + cpuError);
    }

    // Model description written by tools/export_htdemucs_onnx.py.
    try
    {
        const auto metadata = impl->session->GetModelMetadata();
        impl->info.sources = juce::StringArray::fromTokens (lookup (metadata, "qstem.sources"), ",", {});
        impl->info.sampleRate = lookup (metadata, "qstem.samplerate").getDoubleValue();
        impl->info.segmentSamples = lookup (metadata, "qstem.segment_samples").getIntValue();
        impl->info.name = lookup (metadata, "qstem.model");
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

juce::String OnnxEngine::getDeviceName() const
{
    if (impl->usingGpu)
        return "GPU (DirectML)";
    return "CPU";
}

juce::String OnnxEngine::getGpuNote() const
{
    return impl->usingGpu ? juce::String() : impl->deviceNote;
}

//==============================================================================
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
