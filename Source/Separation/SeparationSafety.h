#pragma once

#include <juce_core/juce_core.h>

/**
    Keeps separation from taking the whole PC down again, and records enough
    to find out why it did.

    1. Processor setting (shared by the app and the plugin):
         CPU (full)   the default. All physical cores, no busy-waiting.
         CPU (light)  half the cores: leaves room for a DAW that's playing.
         GPU (gentle) the graphics card with its clocks, voltage and power
                      limit turned right down for the run (AMD cards, via the
                      driver's ADLX toolkit), resting between segments. For
                      power supplies that can't feed the card at full load.
         GPU (fast)   DirectML on the graphics card at full power.

    2. Crash guard. Right before Q Stem touches the GPU it writes a small
       marker file to disk, and removes it when the GPU work ends (finished,
       failed or cancelled). If a marker is still there next time and the PC
       has restarted since (or that Q Stem process is gone), the GPU run took
       the machine down: Q Stem switches itself to CPU (full), keeps the log
       of that run, and says so, so it can't restart the PC in a loop.

    3. Diagnostic log: %APPDATA%\Q Stem\Logs\separation.log. Every step is
       flushed to disk before the next one starts, so after a hard restart
       the last line shows exactly where it stopped. It starts with the
       machine's details: Windows version, CPU, RAM, graphics cards, driver
       versions and video memory.
*/
namespace SeparationSafety
{
    enum class Processor { cpuFull, cpuLight, gpuGentle, gpu };

    inline bool usesGpu (Processor p) noexcept   { return p == Processor::gpu || p == Processor::gpuGentle; }

    /** Quick / Standard / High (StemSeparator::Quality). */
    int getQuality();            // 0 quick, 1 standard, 2 high, 3 fine-tuned (default), 4 best
    void setQuality (int);

    /** Stem files: 16, 24 (default) or 32 (float). */
    int getExportBits();
    void setExportBits (int);

    /** 0 off, 1 TPDF (default), 2 TPDF + noise shaping. Only for 16/24-bit. */
    int getDither();
    void setDither (int);

    /** For other modules that hand state between processes / boots. */
    int currentProcessId();
    double currentBootTime();
    /** True if that process is still running in this boot session. */
    bool isLiveProcess (int pid, double bootTime);

    /** Shared key/value settings (Separation.settings), for other modules. */
    juce::String getSetting (const juce::String& key, const juce::String& fallback = {});
    void setSetting (const juce::String& key, const juce::String& value);

    Processor getProcessor();
    void setProcessor (Processor);

    /** True once a GPU run has taken the PC (or Q Stem) down, until a GPU run
        completes. Choosing GPU then asks for confirmation. */
    bool gpuHasFailedBefore();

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

    /** Marks a successful GPU run (clears gpuHasFailedBefore). */
    void noteGpuRunCompleted();

    /** CPU threads for separation with this processor setting:
        full = all physical cores (max 16), light / GPU = half (min 1, max 8).
        QSTEM_CPU_THREADS overrides. */
    int cpuThreads (Processor);

    /** Threads for the spectrogram work around the model: light = half,
        everything else = all logical cores (max 8). */
    int helperThreads (Processor);

    //==========================================================================
    juce::File logFolder();
    juce::File logFile();            // the current / most recent run
    juce::File crashLogFile();       // the run that restarted the PC, if any

    /** Starts a new log for one separation run (the previous one is kept as
        separation-previous.log) and writes the system details. */
    void beginLog (const juce::String& heading);

    /** Appends one line with a timestamp and flushes it to disk. Thread-safe. */
    void log (const juce::String& line);

    /** Q Stem on DAW clips (ARA): what was sent to clips, saved in songs and
        restored, in Logs\clips.log (kept to the last ~200 KB). */
    void clipLog (const juce::String& line);
    juce::File clipLogFile();

    /** "AMD Radeon RX 5600 XT, driver 32.0.21030.2001": the first real
        graphics card (empty if none / not Windows). */
    juce::String primaryGpu();

    /** Windows version, CPU, RAM, graphics adapters (name, driver, VRAM). */
    juce::StringArray describeSystem();
}
