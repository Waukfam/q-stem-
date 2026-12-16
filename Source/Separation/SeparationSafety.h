#pragma once

#include <juce_core/juce_core.h>

/**
    Keeps separation from taking the whole PC down again, and records enough
    to find out why it did.

    1. Processor setting (shared by the app and the plugin):
         CPU (safe)  the default. Limited threads, no busy-waiting.
         GPU (fast)  DirectML on the graphics card.

    2. Crash guard. Right before Q Stem touches the GPU it writes a small
       marker file to disk, and removes it when the GPU work ends (finished,
       failed or cancelled). If a marker is still there next time and the PC
       has restarted since (or that Q Stem process is gone), the GPU run took
       the machine down: Q Stem switches itself to CPU (safe), keeps the log
       of that run, and says so, so it can't restart the PC in a loop.

    3. Diagnostic log: %APPDATA%\Q Stem\Logs\separation.log. Every step is
       flushed to disk before the next one starts, so after a hard restart
       the last line shows exactly where it stopped. It starts with the
       machine's details: Windows version, CPU, RAM, graphics cards, driver
       versions and video memory.
*/
namespace SeparationSafety
{
    enum class Processor { cpu, gpu };

    Processor getProcessor();
    void setProcessor (Processor);

    /** Message shown after a crash was detected (empty if none). */
    juce::String getCrashNotice();
    void clearCrashNotice();

    /** Looks for markers left by a GPU run that never finished. Call before
        each separation (cheap). Returns true if a crash was found; the
        processor is then CPU and getCrashNotice() explains. */
    bool checkForGpuCrash();

    /** Marks the start / end of GPU work by this process. */
    void markGpuWorkStarted (const juce::String& step);
    void markGpuWorkFinished();

    /** CPU threads for separation: half the physical cores (min 1, max 8),
        or QSTEM_CPU_THREADS if set. */
    int cpuThreads();

    //==========================================================================
    juce::File logFolder();
    juce::File logFile();            // the current / most recent run
    juce::File crashLogFile();       // the run that restarted the PC, if any

    /** Starts a new log for one separation run (the previous one is kept as
        separation-previous.log) and writes the system details. */
    void beginLog (const juce::String& heading);

    /** Appends one line with a timestamp and flushes it to disk. Thread-safe. */
    void log (const juce::String& line);

    /** Windows version, CPU, RAM, graphics adapters (name, driver, VRAM). */
    juce::StringArray describeSystem();
}
