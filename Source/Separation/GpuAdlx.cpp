// AMD ADLX (MIT licence): https://github.com/GPUOpen-LibrariesAndSDKs/ADLX
// The driver's amdadlx64.dll is loaded at run time by ADLXHelper; nothing is
// linked or shipped.

#include "GpuAdlx.h"

#include "SDK/ADLXHelper/Windows/Cpp/ADLXHelper.h"
#include "SDK/Include/IGPUManualGFXTuning.h"
#include "SDK/Include/IGPUManualPowerTuning.h"
#include "SDK/Include/IGPUTuning.h"
#include "SDK/Include/IPerformanceMonitoring.h"

#include <vector>

using namespace adlx;

namespace GpuAdlx
{
    namespace
    {
        std::string describe (ADLX_RESULT r)
        {
            switch (r)
            {
                case ADLX_OK:             return "ok";
                case ADLX_NOT_SUPPORTED:  return "not supported";
                case ADLX_INVALID_ARGS:   return "value out of range";
                case ADLX_RESET_NEEDED:   return "needs a reset to factory first";
                case ADLX_NOT_FOUND:      return "not found";
                default:                  return "error " + std::to_string ((int) r);
            }
        }
    }

    struct Device::Impl
    {
        ~Impl()
        {
            // Interfaces must be released before ADLX shuts down.
            gfx = nullptr;
            power = nullptr;
            perf = nullptr;
            tuning = nullptr;
            gpu = nullptr;
            if (initialized)
                helper.Terminate();
        }

        bool metrics (IADLXGPUMetricsPtr& m)
        {
            return perf != nullptr && gpu != nullptr && ADLX_SUCCEEDED (perf->GetCurrentGPUMetrics (gpu, &m)) && m != nullptr;
        }

        ADLXHelper helper;
        bool initialized = false;
        IADLXGPUTuningServicesPtr tuning;
        IADLXGPUPtr gpu;
        IADLXManualGraphicsTuning2Ptr gfx;
        IADLXManualPowerTuningPtr power;
        IADLXPerformanceMonitoringServicesPtr perf;
        std::string nameText { "AMD GPU" };
    };

    Device::Device() : impl (std::make_unique<Impl>()) {}
    Device::~Device() = default;

    std::string Device::name() const   { return impl->nameText; }

    bool Device::open (std::string& error)
    {
        auto& d = *impl;
        if (d.gpu != nullptr)
            return true;

        if (! d.initialized)
        {
            const auto r = d.helper.Initialize();
            if (ADLX_FAILED (r))
            {
                error = "AMD's driver toolkit (ADLX) isn't available (" + describe (r) + "). Is AMD Software installed?";
                return false;
            }
            d.initialized = true;
        }

        auto* system = d.helper.GetSystemServices();
        if (system == nullptr || ADLX_FAILED (system->GetGPUTuningServices (&d.tuning)) || d.tuning == nullptr)
        {
            error = "AMD GPU tuning isn't available";
            return false;
        }

        IADLXGPUListPtr gpus;
        if (ADLX_FAILED (system->GetGPUs (&gpus)) || gpus == nullptr || gpus->Size() == 0)
        {
            error = "no AMD graphics card found";
            return false;
        }

        IADLXGPUPtr first;
        if (ADLX_FAILED (gpus->At (gpus->Begin(), &first)) || first == nullptr)
        {
            error = "couldn't open the AMD graphics card";
            return false;
        }

        adlx_bool supported = false;
        if (ADLX_SUCCEEDED (d.tuning->IsSupportedManualGFXTuning (first, &supported)) && supported)
        {
            IADLXInterfacePtr ifc;
            if (ADLX_SUCCEEDED (d.tuning->GetManualGFXTuning (first, &ifc)) && ifc != nullptr)
                d.gfx = IADLXManualGraphicsTuning2Ptr (ifc);   // RDNA: RX 5000 and later
        }

        supported = false;
        if (ADLX_SUCCEEDED (d.tuning->IsSupportedManualPowerTuning (first, &supported)) && supported)
        {
            IADLXInterfacePtr ifc;
            if (ADLX_SUCCEEDED (d.tuning->GetManualPowerTuning (first, &ifc)) && ifc != nullptr)
                d.power = IADLXManualPowerTuningPtr (ifc);
        }

        system->GetPerformanceMonitoringServices (&d.perf);

        const char* name = nullptr;
        if (ADLX_SUCCEEDED (first->Name (&name)) && name != nullptr)
            d.nameText = name;

        d.gpu = first;
        return true;
    }

    bool Device::read (Values& v, std::string& error)
    {
        auto& d = *impl;
        if (d.gpu == nullptr)
        {
            error = "not open";
            return false;
        }

        v = {};
        adlx_bool factory = true;
        if (ADLX_SUCCEEDED (d.tuning->IsAtFactory (d.gpu, &factory)))
            v.atFactory = factory;

        if (d.gfx != nullptr)
        {
            ADLX_IntRange minRange {}, maxRange {}, voltRange {};
            adlx_int minF = 0, maxF = 0, volt = 0;
            if (ADLX_SUCCEEDED (d.gfx->GetGPUMinFrequencyRange (&minRange))
                && ADLX_SUCCEEDED (d.gfx->GetGPUMaxFrequencyRange (&maxRange))
                && ADLX_SUCCEEDED (d.gfx->GetGPUVoltageRange (&voltRange))
                && ADLX_SUCCEEDED (d.gfx->GetGPUMinFrequency (&minF))
                && ADLX_SUCCEEDED (d.gfx->GetGPUMaxFrequency (&maxF))
                && ADLX_SUCCEEDED (d.gfx->GetGPUVoltage (&volt))
                // Some cards report empty ranges (0-0): treat as not supported
                // rather than setting a 0 MHz clock.
                && maxRange.maxValue > maxRange.minValue && maxRange.minValue > 0
                && voltRange.maxValue > voltRange.minValue && voltRange.minValue > 0
                && maxF > 0 && volt > 0)
            {
                v.hasGfx = true;
                v.minFreq = minF;  v.maxFreq = maxF;  v.voltage = volt;
                v.minFreqLow = minRange.minValue;  v.minFreqHigh = minRange.maxValue;
                v.maxFreqLow = maxRange.minValue;  v.maxFreqHigh = maxRange.maxValue;
                v.voltageLow = voltRange.minValue; v.voltageHigh = voltRange.maxValue;
            }
        }

        if (d.power != nullptr)
        {
            ADLX_IntRange powerRange {};
            adlx_int limit = 0;
            if (ADLX_SUCCEEDED (d.power->GetPowerLimitRange (&powerRange)) && ADLX_SUCCEEDED (d.power->GetPowerLimit (&limit)))
            {
                v.hasPower = true;
                v.powerLimit = limit;
                v.powerLow = powerRange.minValue;  v.powerHigh = powerRange.maxValue;
            }
        }

        return true;
    }

    bool Device::apply (const Values& v, std::string& error)
    {
        auto& d = *impl;
        if (d.gpu == nullptr)
        {
            error = "not open";
            return false;
        }

        std::vector<std::string> problems;
        auto set = [&] (const char* what, auto&& fn)
        {
            auto r = fn();
            if (r == ADLX_RESET_NEEDED && ADLX_SUCCEEDED (d.tuning->ResetToFactory (d.gpu)))
                r = fn();
            if (ADLX_FAILED (r))
                problems.push_back (std::string (what) + ": " + describe (r));
        };

        // Power limit first: it takes effect the fastest.
        if (v.hasPower && d.power != nullptr)
            set ("power limit", [&] { return d.power->SetPowerLimit (v.powerLimit); });

        if (v.hasGfx && d.gfx != nullptr)
        {
            // Never let the min clock go above the max on the way.
            adlx_int currentMax = 0;
            d.gfx->GetGPUMaxFrequency (&currentMax);
            if (v.maxFreq < currentMax)
            {
                set ("min clock", [&] { return d.gfx->SetGPUMinFrequency (v.minFreq); });
                set ("max clock", [&] { return d.gfx->SetGPUMaxFrequency (v.maxFreq); });
            }
            else
            {
                set ("max clock", [&] { return d.gfx->SetGPUMaxFrequency (v.maxFreq); });
                set ("min clock", [&] { return d.gfx->SetGPUMinFrequency (v.minFreq); });
            }
            set ("voltage", [&] { return d.gfx->SetGPUVoltage (v.voltage); });
        }

        if (problems.empty())
            return true;

        error.clear();
        for (const auto& p : problems)
            error += (error.empty() ? "" : "; ") + p;
        return false;
    }

    bool Device::resetToFactory (std::string& error)
    {
        auto& d = *impl;
        const auto r = d.gpu != nullptr ? d.tuning->ResetToFactory (d.gpu) : ADLX_FAIL;
        if (ADLX_SUCCEEDED (r))
            return true;
        error = "reset to factory: " + describe (r);
        return false;
    }

    double Device::watts()
    {
        IADLXGPUMetricsPtr m;
        if (! impl->metrics (m))
            return -1.0;
        adlx_double w = -1.0;
        if (ADLX_SUCCEEDED (m->GPUTotalBoardPower (&w)) && w > 0.0)
            return w;
        if (ADLX_SUCCEEDED (m->GPUPower (&w)) && w > 0.0)
            return w;
        return -1.0;
    }

    int Device::clockMHz()
    {
        IADLXGPUMetricsPtr m;
        adlx_int mhz = 0;
        return impl->metrics (m) && ADLX_SUCCEEDED (m->GPUClockSpeed (&mhz)) ? (int) mhz : 0;
    }

    double Device::temperature()
    {
        IADLXGPUMetricsPtr m;
        adlx_double t = 0.0;
        return impl->metrics (m) && ADLX_SUCCEEDED (m->GPUTemperature (&t)) ? t : 0.0;
    }
}
