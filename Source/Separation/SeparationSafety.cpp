#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <dxgi.h>
 #pragma comment (lib, "dxgi.lib")
#else
 #include <csignal>
 #include <ctime>
 #include <sys/types.h>
 #include <unistd.h>
#endif

#include "SeparationSafety.h"

namespace SeparationSafety
{
    namespace
    {
        juce::CriticalSection& lock()
        {
            static juce::CriticalSection cs;
            return cs;
        }

        juce::File appFolder()
        {
            if (const auto overrideDir = juce::SystemStats::getEnvironmentVariable ("QSTEM_SETTINGS_DIR", {});
                overrideDir.isNotEmpty() && juce::File::isAbsolutePath (overrideDir))
                return juce::File (overrideDir);

            return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Q Stem");
        }

        juce::File settingsFile()    { return appFolder().getChildFile ("Separation.settings"); }
        juce::File markerFolder()    { return appFolder().getChildFile ("Running"); }

        // Small XML key/value store shared by every Q Stem in every process.
        // Read fresh each time so the app and plugin instances agree.
        juce::String readSetting (const juce::String& key, const juce::String& fallback = {})
        {
            const juce::ScopedLock sl (lock());
            if (auto xml = juce::parseXML (settingsFile()))
                return xml->getStringAttribute (key, fallback);
            return fallback;
        }

        void writeSetting (const juce::String& key, const juce::String& value)
        {
            const juce::ScopedLock sl (lock());
            auto xml = juce::parseXML (settingsFile());
            if (xml == nullptr || ! xml->hasTagName ("QStemSeparation"))
                xml = std::make_unique<juce::XmlElement> ("QStemSeparation");

            if (value.isEmpty())
                xml->removeAttribute (key);
            else
                xml->setAttribute (key, value);

            appFolder().createDirectory();
            xml->writeTo (settingsFile());
        }

        /** Wall-clock time the system last booted, in seconds. */
        double bootTimeSeconds()
        {
            const auto now = (double) juce::Time::currentTimeMillis() / 1000.0;
           #if defined (_WIN32)
            return now - (double) GetTickCount64() / 1000.0;
           #else
            timespec ts {};
            clock_gettime (CLOCK_BOOTTIME, &ts);
            return now - ((double) ts.tv_sec + (double) ts.tv_nsec * 1.0e-9);
           #endif
        }

        int processId()
        {
           #if defined (_WIN32)
            return (int) GetCurrentProcessId();
           #else
            return (int) getpid();
           #endif
        }

        bool processIsRunning (int pid)
        {
            if (pid <= 0)
                return false;
           #if defined (_WIN32)
            auto handle = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD) pid);
            if (handle == nullptr)
                return false;
            DWORD code = 0;
            const auto alive = GetExitCodeProcess (handle, &code) && code == STILL_ACTIVE;
            CloseHandle (handle);
            return alive;
           #else
            return kill ((pid_t) pid, 0) == 0;
           #endif
        }

        juce::File markerForThisProcess()
        {
            return markerFolder().getChildFile ("gpu-" + juce::String (processId()) + ".marker");
        }

        bool writeAndSync (const juce::File& file, const juce::String& text, bool append)
        {
            juce::FileOutputStream out (file);
            if (out.failedToOpen())
                return false;
            if (! append)
            {
                out.setPosition (0);
                out.truncate();
            }
            out.writeText (text, false, false, "\r\n");
            out.flush();   // FlushFileBuffers: on disk before we go on
            return out.getStatus().wasOk();
        }
    }

    //==========================================================================
    namespace
    {
        // Stored values. "cpu" was v0.2.1's only CPU choice; it now means full.
        Processor parseProcessor (const juce::String& value)
        {
            if (value.equalsIgnoreCase ("gpu"))        return Processor::gpu;
            if (value.equalsIgnoreCase ("gpu-gentle")) return Processor::gpuGentle;
            if (value.equalsIgnoreCase ("cpu-light"))  return Processor::cpuLight;
            return Processor::cpuFull;
        }
    }

    Processor getProcessor()
    {
        if (const auto forced = juce::SystemStats::getEnvironmentVariable ("QSTEM_PROCESSOR", {}); forced.isNotEmpty())
            return parseProcessor (forced);

        return parseProcessor (readSetting ("processor", "cpu"));
    }

    void setProcessor (Processor p)
    {
        writeSetting ("processor", p == Processor::gpu ? "gpu"
                                : p == Processor::gpuGentle ? "gpu-gentle"
                                : p == Processor::cpuLight ? "cpu-light" : "cpu");
    }

    int currentProcessId()           { return processId(); }
    double currentBootTime()         { return bootTimeSeconds(); }
    bool isLiveProcess (int pid, double boot)
    {
        return std::abs (boot - bootTimeSeconds()) <= 120.0 && processIsRunning (pid);
    }

    juce::String getSetting (const juce::String& key, const juce::String& fallback)   { return readSetting (key, fallback); }
    void setSetting (const juce::String& key, const juce::String& value)              { writeSetting (key, value); }

    int getQuality()               { return juce::jlimit (0, 3, readSetting ("quality", "3").getIntValue()); }
    void setQuality (int q)        { writeSetting ("quality", juce::String (juce::jlimit (0, 3, q))); }

    int getExportBits()
    {
        const auto bits = readSetting ("bits", "24").getIntValue();
        return bits == 16 || bits == 32 ? bits : 24;
    }
    void setExportBits (int bits)  { writeSetting ("bits", juce::String (bits == 16 || bits == 32 ? bits : 24)); }

    int getDither()                { return juce::jlimit (0, 2, readSetting ("dither", "1").getIntValue()); }
    void setDither (int d)         { writeSetting ("dither", juce::String (juce::jlimit (0, 2, d))); }

    bool gpuHasFailedBefore()    { return readSetting ("gpuFailed") == "1"; }
    void noteGpuRunCompleted()   { if (gpuHasFailedBefore()) writeSetting ("gpuFailed", {}); }

    juce::String getCrashNotice()        { return readSetting ("crashNotice"); }
    void clearCrashNotice()              { writeSetting ("crashNotice", {}); }

    bool checkForGpuCrash()
    {
        const juce::ScopedLock sl (lock());

        bool crashed = false;
        juce::String when, step;

        for (const auto& marker : markerFolder().findChildFiles (juce::File::findFiles, false, "gpu-*.marker"))
        {
            auto xml = juce::parseXML (marker);
            const auto pid       = xml != nullptr ? xml->getIntAttribute ("pid") : 0;
            const auto boot      = xml != nullptr ? xml->getDoubleAttribute ("boot") : 0.0;
            const auto restarted = std::abs (boot - bootTimeSeconds()) > 120.0;

            if (pid == processId() && ! restarted)
                continue;   // our own run, in progress

            if (! restarted && processIsRunning (pid))
                continue;   // another Q Stem (e.g. a second plugin) is using the GPU right now

            crashed = true;
            when = xml != nullptr ? xml->getStringAttribute ("started") : juce::String();
            step = xml != nullptr ? xml->getStringAttribute ("step") : juce::String();
            if (restarted)
                step << " (the PC restarted)";
            marker.deleteFile();
        }

        if (! crashed)
            return false;

        // Keep the log of the run that went down; the next run starts a new one.
        if (logFile().existsAsFile())
            logFile().copyFileTo (crashLogFile());

        setProcessor (Processor::cpuFull);
        writeSetting ("gpuFailed", "1");
        writeSetting ("crashNotice",
                      "Last GPU run (" + when + ") stopped during " + step
                      + ". Switched to CPU. Click Log for details.");
        return true;
    }

    void markGpuWorkStarted (const juce::String& step)
    {
        const juce::ScopedLock sl (lock());
        markerFolder().createDirectory();

        juce::XmlElement xml ("GpuWork");
        xml.setAttribute ("pid", processId());
        xml.setAttribute ("boot", bootTimeSeconds());
        xml.setAttribute ("started", juce::Time::getCurrentTime().toString (true, true, false, true));
        xml.setAttribute ("step", step);
        writeAndSync (markerForThisProcess(), xml.toString(), false);
    }

    void markGpuWorkFinished()
    {
        const juce::ScopedLock sl (lock());
        markerForThisProcess().deleteFile();
    }

    int cpuThreads (Processor p)
    {
        if (const auto forced = juce::SystemStats::getEnvironmentVariable ("QSTEM_CPU_THREADS", {}).getIntValue(); forced > 0)
            return juce::jlimit (1, 64, forced);

        const auto cores = juce::jmax (1, juce::SystemStats::getNumPhysicalCpus());
        return p == Processor::cpuFull ? juce::jmin (16, cores)
                                       : juce::jlimit (1, 8, cores / 2);
    }

    int helperThreads (Processor p)
    {
        const auto threads = juce::jmax (1, juce::SystemStats::getNumCpus());
        return p == Processor::cpuLight ? juce::jlimit (1, 8, threads / 2) : juce::jmin (8, threads);
    }

    //==========================================================================
    juce::File logFolder()       { return appFolder().getChildFile ("Logs"); }
    juce::File logFile()         { return logFolder().getChildFile ("separation.log"); }
    juce::File clipLogFile()     { return logFolder().getChildFile ("clips.log"); }

    void clipLog (const juce::String& line)
    {
        static juce::CriticalSection clipLogLock;
        const juce::ScopedLock sl (clipLogLock);
        const auto file = clipLogFile();
        file.getParentDirectory().createDirectory();
        if (file.getSize() > 200 * 1024)
        {
            const auto keep = file.loadFileAsString().getLastCharacters (100 * 1024);
            file.replaceWithText (keep);
        }
        file.appendText (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H:%M:%S  ") + line + "\n", false, false, "\n");
    }
    juce::File crashLogFile()    { return logFolder().getChildFile ("separation-crash.log"); }

    void beginLog (const juce::String& heading)
    {
        const juce::ScopedLock sl (lock());
        logFolder().createDirectory();

        if (logFile().existsAsFile())
            logFile().copyFileTo (logFolder().getChildFile ("separation-previous.log"));

        juce::String text;
        text << "Q Stem separation log - " << heading << "\r\n"
             << "Started " << juce::Time::getCurrentTime().toString (true, true, true, true) << "\r\n";
        for (const auto& line : describeSystem())
            text << "  " << line << "\r\n";
        text << "\r\n";

        writeAndSync (logFile(), text, false);
    }

    void log (const juce::String& line)
    {
        const juce::ScopedLock sl (lock());
        logFolder().createDirectory();
        writeAndSync (logFile(), juce::Time::getCurrentTime().formatted ("%H:%M:%S") + "  " + line + "\r\n", true);
    }

    juce::String primaryGpu()
    {
        for (const auto& line : describeSystem())
            if (line.startsWith ("GPU ") && ! line.contains ("(software)"))
            {
                const auto afterColon = line.fromFirstOccurrenceOf (": ", false, false);
                // "<name>, <n> GB VRAM, driver <x>" -> "<name>, driver <x>"
                return afterColon.upToFirstOccurrenceOf (",", false, false) + ", driver "
                       + afterColon.fromLastOccurrenceOf ("driver ", false, false);
            }
        return {};
    }

    juce::StringArray describeSystem()
    {
        juce::StringArray lines;
        lines.add ("OS: " + juce::SystemStats::getOperatingSystemName()
                   + (juce::SystemStats::isOperatingSystem64Bit() ? " (64-bit)" : ""));
        lines.add ("CPU: " + juce::SystemStats::getCpuModel().trim() + ", "
                   + juce::String (juce::SystemStats::getNumPhysicalCpus()) + " cores / "
                   + juce::String (juce::SystemStats::getNumCpus()) + " threads");
        lines.add ("RAM: " + juce::String (juce::SystemStats::getMemorySizeInMegabytes() / 1024.0, 1) + " GB");
        lines.add ("Host: " + juce::File::getSpecialLocation (juce::File::hostApplicationPath).getFileName());

       #if defined (_WIN32)
        IDXGIFactory1* factory = nullptr;
        if (SUCCEEDED (CreateDXGIFactory1 (__uuidof (IDXGIFactory1), reinterpret_cast<void**> (&factory))))
        {
            IDXGIAdapter1* adapter = nullptr;
            for (UINT i = 0; factory->EnumAdapters1 (i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                DXGI_ADAPTER_DESC1 desc {};
                adapter->GetDesc1 (&desc);

                juce::String driver ("unknown");
                LARGE_INTEGER umd {};
                if (SUCCEEDED (adapter->CheckInterfaceSupport (__uuidof (IDXGIDevice), &umd)))
                    driver = juce::String (HIWORD (umd.HighPart)) + "." + juce::String (LOWORD (umd.HighPart)) + "."
                             + juce::String (HIWORD (umd.LowPart)) + "." + juce::String (LOWORD (umd.LowPart));

                lines.add ("GPU " + juce::String ((int) i) + ": " + juce::String (desc.Description)
                           + ", " + juce::String ((double) desc.DedicatedVideoMemory / (1024.0 * 1024.0 * 1024.0), 1) + " GB VRAM"
                           + ", driver " + driver
                           + ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ? " (software)" : ""));
                adapter->Release();
            }
            factory->Release();
        }

        // A DirectML.dll already loaded by the host (DAW) would be used instead of ours.
        if (auto* dml = GetModuleHandleW (L"DirectML.dll"))
        {
            wchar_t path[MAX_PATH] {};
            GetModuleFileNameW (dml, path, MAX_PATH);
            lines.add ("DirectML already loaded in this process: " + juce::String (path));
        }
       #endif

        return lines;
    }
}
