#include "GpuPowerCap.h"
#include "SeparationSafety.h"

#if defined (_WIN32)
 #include "GpuAdlx.h"
#endif

namespace GpuPowerCap
{
    //==========================================================================
    juce::String Tuning::toString() const
    {
        return juce::StringArray { atFactory ? "1" : "0", hasGfx ? "1" : "0", hasPower ? "1" : "0",
                                   juce::String (minFreq), juce::String (maxFreq),
                                   juce::String (voltage), juce::String (powerLimit) }.joinIntoString (",");
    }

    bool Tuning::fromString (const juce::String& text, Tuning& t)
    {
        const auto parts = juce::StringArray::fromTokens (text, ",", {});
        if (parts.size() != 7)
            return false;
        t.atFactory  = parts[0] == "1";
        t.hasGfx     = parts[1] == "1";
        t.hasPower   = parts[2] == "1";
        t.minFreq    = parts[3].getIntValue();
        t.maxFreq    = parts[4].getIntValue();
        t.voltage    = parts[5].getIntValue();
        t.powerLimit = parts[6].getIntValue();
        return true;
    }

    Tuning capFor (const Tuning& current, const Ranges& r, int level)
    {
        // Fraction of the way from the floor back to the card's own setting.
        const auto f = level <= 0 ? 0.0 : (level == 1 ? 0.33 : 0.66);
        auto towards = [f] (int low, int now) { return low + (int) std::lround (f * (double) juce::jmax (0, now - low)); };

        Tuning cap;
        cap.atFactory = false;
        cap.hasGfx = current.hasGfx;
        cap.hasPower = current.hasPower;

        // Only touch clocks/voltage when the driver gave real ranges.
        cap.hasGfx = current.hasGfx && r.maxFreqHigh > r.maxFreqLow && r.maxFreqLow > 0
                     && r.voltageHigh > r.voltageLow && r.voltageLow > 0 && current.maxFreq > 0;

        if (cap.hasGfx)
        {
            cap.maxFreq = juce::jlimit (r.maxFreqLow, r.maxFreqHigh, towards (r.maxFreqLow, current.maxFreq));
            // The minimum clock must stay below the maximum.
            cap.minFreq = juce::jlimit (r.minFreqLow, juce::jmax (r.minFreqLow, juce::jmin (r.minFreqHigh, cap.maxFreq - 100)), r.minFreqLow);
            // Voltage: a quarter of the way up from the floor at level 0 (a
            // little margin for stability at the low clock), never above the
            // card's own setting.
            const auto floorVolt = r.voltageLow + (r.voltageHigh - r.voltageLow) / 4;
            const auto volt = juce::jmax (floorVolt, towards (floorVolt, current.voltage));
            cap.voltage = juce::jlimit (r.voltageLow, r.voltageHigh, juce::jmin (volt, current.voltage > 0 ? current.voltage : volt));
        }

        if (current.hasPower)
            cap.powerLimit = juce::jlimit (r.powerLow, r.powerHigh, towards (r.powerLow, current.powerLimit));

        return cap;
    }

    //==========================================================================
    namespace detail
    {
        void saveForRecovery (const Tuning& t)
        {
            SeparationSafety::setSetting ("gpuTuningSaved", t.toString());
            SeparationSafety::setSetting ("gpuTuningOwner", juce::String (SeparationSafety::currentProcessId()) + ","
                                                            + juce::String (SeparationSafety::currentBootTime(), 1));
        }

        void clearRecovery()
        {
            SeparationSafety::setSetting ("gpuTuningSaved", {});
            SeparationSafety::setSetting ("gpuTuningOwner", {});
        }

        bool hasRecovery()   { return SeparationSafety::getSetting ("gpuTuningSaved").isNotEmpty(); }

        bool ownerIsLive()
        {
            const auto owner = juce::StringArray::fromTokens (SeparationSafety::getSetting ("gpuTuningOwner"), ",", {});
            return owner.size() == 2 && SeparationSafety::isLiveProcess (owner[0].getIntValue(), owner[1].getDoubleValue());
        }
    }

    //==========================================================================
    static juce::Result restore (Backend& backend, const Tuning& saved, const Log& log)
    {
        if (saved.atFactory)
        {
            log ("Restoring the graphics card's factory settings");
            return backend.resetToFactory();
        }

        log ("Restoring the graphics card's settings: max " + juce::String (saved.maxFreq) + " MHz, "
             + juce::String (saved.voltage) + " mV, power limit " + juce::String (saved.powerLimit) + "%");
        return backend.apply (saved);
    }

    bool recoverIfNeeded (Backend& backend, const Log& log)
    {
        if (! detail::hasRecovery() || detail::ownerIsLive())
            return false;

        Tuning saved;
        if (! Tuning::fromString (SeparationSafety::getSetting ("gpuTuningSaved"), saved))
        {
            detail::clearRecovery();
            return false;
        }

        log ("A GPU (gentle) run didn't finish: putting the graphics card's settings back");
        if (const auto opened = backend.open(); opened.failed())
        {
            log ("Couldn't reach the graphics driver to restore its settings: " + opened.getErrorMessage());
            return false;   // keep the saved settings for next time
        }

        const auto restored = restore (backend, saved, log);
        log (restored.wasOk() ? juce::String ("Restored.") : "Restore failed: " + restored.getErrorMessage());
        if (restored.wasOk())
            detail::clearRecovery();
        return restored.wasOk();
    }

    //==========================================================================
    ScopedCap::ScopedCap (Backend& b, Log l) : backend (b), log (std::move (l))
    {
        if (! log)
            log = [] (const juce::String&) {};
    }

    ScopedCap::~ScopedCap()   { end(); }

    juce::Result ScopedCap::begin (int level)
    {
        if (detail::hasRecovery() && detail::ownerIsLive())
            return juce::Result::fail ("another Q Stem is using GPU (gentle) right now");

        // Leftovers from a run that crashed: put those back first, so they're
        // what gets saved now (not the cap).
        recoverIfNeeded (backend, log);

        if (const auto opened = backend.open(); opened.failed())
            return opened;

        Ranges ranges;
        if (const auto read = backend.read (saved, ranges); read.failed())
            return read;

        if (! saved.hasGfx && ! saved.hasPower)
            return juce::Result::fail ("this graphics card doesn't allow its clocks or power limit to be changed");

        log ("Graphics card: " + backend.gpuName() + (saved.atFactory ? " (factory settings)" : " (custom settings)"));
        if (! saved.hasGfx)
            log ("  clock/voltage tuning: not available for this card; using the power limit only");
        log ("  now: max " + juce::String (saved.maxFreq) + " MHz (allowed " + juce::String (ranges.maxFreqLow) + "-"
             + juce::String (ranges.maxFreqHigh) + "), " + juce::String (saved.voltage) + " mV (" + juce::String (ranges.voltageLow)
             + "-" + juce::String (ranges.voltageHigh) + "), power limit " + juce::String (saved.powerLimit) + "% ("
             + juce::String (ranges.powerLow) + " to " + juce::String (ranges.powerHigh) + ")");

        // On disk before anything changes, so a power cut can't lose them.
        detail::saveForRecovery (saved);

        const auto cap = capFor (saved, ranges, level);
        log ("  capping to: max " + juce::String (cap.maxFreq) + " MHz, min " + juce::String (cap.minFreq) + " MHz, "
             + juce::String (cap.voltage) + " mV, power limit " + juce::String (cap.powerLimit) + "% (level "
             + juce::String (level) + ")");

        if (const auto applied = backend.apply (cap); applied.failed())
        {
            log ("  couldn't apply the cap: " + applied.getErrorMessage());
            restore (backend, saved, log);
            detail::clearRecovery();
            return applied;
        }

        active = true;
        log ("  cap applied. " + readings());
        return juce::Result::ok();
    }

    void ScopedCap::end()
    {
        if (! active)
            return;

        active = false;
        const auto restored = restore (backend, saved, log);
        log (restored.wasOk() ? juce::String ("Graphics card settings restored.")
                              : "Restoring the graphics card settings failed: " + restored.getErrorMessage()
                                + " (Q Stem will try again next time it opens)");
        if (restored.wasOk())
            detail::clearRecovery();
    }

    juce::String ScopedCap::readings()
    {
        juce::StringArray parts;
        if (const auto w = backend.watts(); w >= 0.0)         parts.add ("GPU " + juce::String (w, 0) + " W");
        if (const auto mhz = backend.clockMHz(); mhz > 0)     parts.add (juce::String (mhz) + " MHz");
        if (const auto t = backend.temperature(); t > 0.0)    parts.add (juce::String (t, 0) + " C");
        return parts.joinIntoString (", ");
    }

    //==========================================================================
   #if defined (_WIN32)
    namespace
    {
        /** Wraps the JUCE-free ADLX layer (GpuAdlx.cpp). */
        class AdlxBackend final : public Backend
        {
        public:
            juce::Result open() override               { return wrap (device.open (error)); }
            juce::String gpuName() override            { return juce::String::fromUTF8 (device.name().c_str()); }

            juce::Result read (Tuning& t, Ranges& r) override
            {
                GpuAdlx::Values v;
                if (! device.read (v, error))
                    return wrap (false);
                t.atFactory = v.atFactory;  t.hasGfx = v.hasGfx;  t.hasPower = v.hasPower;
                t.minFreq = v.minFreq;  t.maxFreq = v.maxFreq;  t.voltage = v.voltage;  t.powerLimit = v.powerLimit;
                r.minFreqLow = v.minFreqLow;  r.minFreqHigh = v.minFreqHigh;
                r.maxFreqLow = v.maxFreqLow;  r.maxFreqHigh = v.maxFreqHigh;
                r.voltageLow = v.voltageLow;  r.voltageHigh = v.voltageHigh;
                r.powerLow = v.powerLow;      r.powerHigh = v.powerHigh;
                return juce::Result::ok();
            }

            juce::Result apply (const Tuning& t) override
            {
                GpuAdlx::Values v;
                v.hasGfx = t.hasGfx;  v.hasPower = t.hasPower;
                v.minFreq = t.minFreq;  v.maxFreq = t.maxFreq;  v.voltage = t.voltage;  v.powerLimit = t.powerLimit;
                return wrap (device.apply (v, error));
            }

            juce::Result resetToFactory() override     { return wrap (device.resetToFactory (error)); }
            double watts() override                    { return device.watts(); }
            int clockMHz() override                    { return device.clockMHz(); }
            double temperature() override              { return device.temperature(); }

        private:
            juce::Result wrap (bool ok) const
            {
                return ok ? juce::Result::ok() : juce::Result::fail (juce::String::fromUTF8 (error.c_str()));
            }

            GpuAdlx::Device device;
            std::string error;
        };
    }

    std::unique_ptr<Backend> createSystemBackend()   { return std::make_unique<AdlxBackend>(); }

   #else
    namespace
    {
        class UnavailableBackend final : public Backend
        {
        public:
            juce::Result open() override                          { return juce::Result::fail ("GPU power limiting needs Windows and an AMD graphics card"); }
            juce::String gpuName() override                       { return {}; }
            juce::Result read (Tuning&, Ranges&) override         { return open(); }
            juce::Result apply (const Tuning&) override           { return open(); }
            juce::Result resetToFactory() override                { return open(); }
            double watts() override                               { return -1.0; }
            int clockMHz() override                               { return 0; }
            double temperature() override                         { return 0.0; }
        };
    }

    std::unique_ptr<Backend> createSystemBackend()   { return std::make_unique<UnavailableBackend>(); }
   #endif
}
