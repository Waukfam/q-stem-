# Q Stem

Stem separation and BPM/key analysis for making bootlegs and remixes.
Runs as a **VST3 plugin** inside Fender Studio Pro / Studio One and as a **standalone Windows app**.

> **Current stage: Milestone 0 — build pipeline test.**
> This build doesn't separate stems yet. It proves the whole chain works: the code builds on
> GitHub, the installer puts Q Stem in the right place, and Studio Pro loads it and passes audio
> through it.

---

## Install (Windows)

1. Go to the **Releases** page of this repository (right-hand side on GitHub, or the **Releases** link
   at `github.com/Waukfam/q-stem-/releases`).
2. Under the newest release, download **`QStem-<version>-Windows-Setup.exe`**.
3. Run it. If Windows says *"Windows protected your PC"*, click **More info → Run anyway**.
   (This appears because the installer isn't code-signed. That's expected for a personal tool.)
4. Click through the installer. It puts:
   - the plugin at `C:\Program Files\Common Files\VST3\Q Stem.vst3`
   - the standalone app at `C:\Program Files\Q Stem\Q Stem.exe` (plus a Start menu shortcut)

To update later, run the newer installer. It replaces the old version in place.
To remove it, use **Windows Settings → Apps → Q Stem → Uninstall**.

## Test checklist for Milestone 0

**In Fender Studio Pro / Studio One**

1. Open Studio Pro. If it was open during the install, close and reopen it.
2. Open **Studio Pro → Options → Locations → VST Plug-ins** (on Studio One: *Studio One → Options → Locations*)
   and make sure `C:\Program Files\Common Files\VST3` is listed. Click **Reset Blocklist** if Q Stem was blocked before.
3. Open the **Plug-in Manager** and click **Scan** (or restart Studio Pro, which also scans).
4. In the Browser, under **Effects**, find **Waukfam → Q Stem**. Drag it onto an audio track that has a song on it.
5. Press play. You should see:
   - the status dot turn **green** with *"Audio is flowing through Q Stem"*
   - the **L / R meters** moving
   - the audio sounding **exactly the same** as before (Q Stem passes audio through untouched)
6. Note the **Host**, **Sample rate**, **Buffer size** and **Version** lines. Include them with any bug report.

**Standalone app**

1. Open **Q Stem** from the Start menu.
2. The window should open with a green *"Standalone app is running"* status.
3. **Options → Audio/MIDI Settings** lets you pick your audio interface. The input is muted by default
   to prevent feedback, so silent meters are normal here.

If any step fails, send a screenshot plus the step number.

---

## Roadmap

| Milestone | What you get |
|---|---|
| **M0 · Build pipeline** ← *you are here* | Installer; plugin loads in Studio Pro; audio passes through |
| M1 · Analyzer | Load WAV/AIFF/FLAC/MP3; waveform; BPM + key (standard and Camelot); write tags |
| M2 · Separation engine | 4 stems (vocals, drums, bass, other) on the GPU; speed test on the RX 5600 XT |
| M3 · RX-style workspace | Stem lanes, solo/mute, drag stems into Studio Pro tracks, export WAV/AIFF/FLAC/MP3 |
| M4 · ARA2 in Studio Pro | Drop Q Stem on an audio event and separate it in place |
| M5 · Best mode + extras | Highest-quality separation mode, rekordbox export, polish |

---

## For developers

**Stack:** C++20 · [JUCE 9.0.7](https://juce.com) (fetched automatically by CMake) · CMake ≥ 3.22 · Inno Setup 6 for the installer.

**How builds happen:** `.github/workflows/build.yml` runs on every push on a Windows runner:
configure → build Release → verify outputs → build the installer → upload it to the run.
A push to `main` whose version (in `CMakeLists.txt`) hasn't been released yet also publishes a
GitHub Release `vX.Y.Z` with the installer attached.

**Build locally on Windows** (Visual Studio 2022 or newer with "Desktop development with C++"):

```powershell
cmake -B build -A x64
cmake --build build --config Release
# Optional installer:
iscc /DAppVersion=0.0.1 /DArtefactsDir=build\QStem_artefacts\Release installer\QStem.iss
```

Use `-DQSTEM_JUCE_DIR=C:\path\to\JUCE` to build against a local JUCE checkout instead of downloading it.

**Layout**

```
CMakeLists.txt            Project + plugin definition (version number lives here)
Source/
  PluginProcessor.*       Audio engine (M0: pass-through + peak metering)
  PluginEditor.*          Main window
  UI/Theme.h              All colours in one place (WCAG AA text contrast)
  UI/LevelMeter.*         Peak meter with hold and clip light
installer/QStem.iss       Windows installer script
.github/workflows/        Automated Windows build + release
```

**Releasing a new version:** bump `project(QStem VERSION x.y.z)` in `CMakeLists.txt` and merge to
`main`. The workflow publishes `vx.y.z` automatically.

**Licensing note:** JUCE is dual-licensed (AGPLv3 or the JUCE commercial licence). Fine for personal
and private use. Before any public or paid release, review the JUCE licence, the separation-model
licences, and add code signing.
