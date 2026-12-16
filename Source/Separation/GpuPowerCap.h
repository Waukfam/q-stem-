#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <memory>

/**
    GPU (gentle): turns an AMD graphics card's clocks, voltage and power limit
    right down for the length of a separation, then puts them back.

    Why: a power supply that can't feed the card at full load (Darel's PC:
    300 W supply, RX 5600 XT) cuts out the moment the card goes flat out.
    Capped, the card draws a fraction of the power and is still much faster
    than the CPU.

    Safety:
    - The card's current settings are written to disk (and synced) BEFORE
      anything is changed.
    - They're restored when the run ends: finished, failed or cancelled.
    - If the PC or Q Stem dies mid-run, recoverIfNeeded() restores them on
      the next launch.
    - If the cap can't be applied, gentle mode doesn't touch the GPU at all.

    The AMD side uses the driver's own ADLX toolkit (amdadlx64.dll, installed
    with AMD Software); the logic here is tested with a fake backend.
*/
namespace GpuPowerCap
{
    using Log = std::function<void (const juce::String&)>;

    /** One tuning snapshot. Values in the driver's own units: MHz, mV, and
        the power limit as a percentage offset (e.g. -20). */
    struct Tuning
    {
        bool atFactory = true;
        bool hasGfx = false, hasPower = false;
        int minFreq = 0, maxFreq = 0, voltage = 0, powerLimit = 0;

        juce::String toString() const;
        static bool fromString (const juce::String&, Tuning&);
    };

    struct Ranges
    {
        int minFreqLow = 0, minFreqHigh = 0;
        int maxFreqLow = 0, maxFreqHigh = 0;
        int voltageLow = 0, voltageHigh = 0;
        int powerLow = 0, powerHigh = 0;
    };

    /** Talks to the driver. */
    class Backend
    {
    public:
        virtual ~Backend() = default;
        /** Finds the GPU and its tuning controls. */
        virtual juce::Result open() = 0;
        virtual juce::String gpuName() = 0;
        virtual juce::Result read (Tuning& current, Ranges& ranges) = 0;
        /** Sets the fields that 'target' has (gfx and/or power). */
        virtual juce::Result apply (const Tuning& target) = 0;
        virtual juce::Result resetToFactory() = 0;
        /** Live readings (negative = unknown). */
        virtual double watts() = 0;
        virtual int clockMHz() = 0;
        virtual double temperature() = 0;
    };

    /** ADLX on Windows; elsewhere a backend that reports "not available". */
    std::unique_ptr<Backend> createSystemBackend();

    /** The cap for a strength level: 0 = strongest (lowest everything),
        1 and 2 progressively closer to the card's current settings. */
    Tuning capFor (const Tuning& current, const Ranges& ranges, int level);

    /** Puts back what was saved by a run that never finished (crash, power
        cut). Does nothing if another live Q Stem owns the saved settings.
        Returns true if something was restored. */
    bool recoverIfNeeded (Backend&, const Log&);

    /** One capped run: begin() saves + caps, the destructor (or end())
        restores. */
    class ScopedCap
    {
    public:
        ScopedCap (Backend&, Log);
        ~ScopedCap();

        juce::Result begin (int level);
        void end();
        bool isActive() const noexcept   { return active; }

        /** "GPU 61 W, 820 MHz, 54 °C" for the log ("" if unknown). */
        juce::String readings();

    private:
        Backend& backend;
        Log log;
        Tuning saved;
        bool active = false;
    };

    /** Test hooks: who owns the saved settings (process id + boot time). */
    namespace detail
    {
        void saveForRecovery (const Tuning&);
        void clearRecovery();
        bool hasRecovery();
    }
}
