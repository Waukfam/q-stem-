#pragma once

// AMD graphics card tuning through the driver's ADLX toolkit (Windows only).
// Deliberately free of JUCE so it compiles on its own against AMD's SDK.

#include <memory>
#include <string>

namespace GpuAdlx
{
    struct Values
    {
        bool atFactory = true, hasGfx = false, hasPower = false;
        int minFreq = 0, maxFreq = 0, voltage = 0, powerLimit = 0;
        int minFreqLow = 0, minFreqHigh = 0, maxFreqLow = 0, maxFreqHigh = 0;
        int voltageLow = 0, voltageHigh = 0, powerLow = 0, powerHigh = 0;
    };

    class Device
    {
    public:
        Device();
        ~Device();

        bool open (std::string& error);
        std::string name() const;
        bool read (Values&, std::string& error);
        /** Sets the gfx fields if hasGfx, the power limit if hasPower. */
        bool apply (const Values&, std::string& error);
        bool resetToFactory (std::string& error);

        double watts();        // < 0 = unknown
        int clockMHz();        // 0 = unknown
        double temperature();  // 0 = unknown

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}
