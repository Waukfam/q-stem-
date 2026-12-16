# Q Stem

Stem separation and BPM/key analysis for making bootlegs and remixes.
Runs as a **VST3 plugin** inside Fender Studio Pro / Studio One and as a **standalone Windows app**.

> **Current stage: Milestone 1, analyzer (v0.1.4).**
> Load a track, see its waveform, get its **BPM** and **key** (standard and Camelot), preview it, and
> write BPM/key into the file's tags. Stem separation arrives in Milestone 2.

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

## Using Q Stem

**Load a track.** Drag a WAV, AIFF, FLAC or MP3 file onto the window, or click **Open track...**.
Analysis takes a few seconds and runs in the background, so your DAW keeps playing smoothly.

**BPM.** Shown as a whole number when the track sits on one (almost all electronic music does).
Tempos of 140 BPM and up are shown at half speed, matching how your library is tagged: drum & bass
reads **87**, not 174, and trap/dubstep 70–80, not 140–160. If a track reads half or double what you
want, click **½×** or **2×** (2× turns 87 into 174). Whatever you
choose is what gets written to the file.

**Key.** Shown in standard notation (e.g. *A minor*) with its **Camelot** code (e.g. **8A**) on a
coloured badge. Neighbouring numbers on the Camelot wheel mix well together and get neighbouring
colours. The card also shows the relative key, and the tuning if the track isn't tuned to A440.

**Preview.** **Play** plays the loaded track. In the standalone app it plays through your audio
interface (Space bar plays/pauses). In Studio Pro it plays through the track Q Stem is on, replacing
that track's audio while it plays. Click or drag on the waveform to jump. The **Volume** slider sets
the preview level (double-click it to reset to 0 dB). It's remembered with your project.

**Damaged files.** A WAV/AIFF/FLAC that ends early (e.g. an interrupted download) loads up to where it ends,
and a short unreadable stretch plays as silence instead of failing the whole track. The line under
the file name says when that happened.

**File tags.** Shows the BPM and key already stored in the file (from Mixed In Key, rekordbox,
Serato...) and whether they agree with Q Stem. **Write to file** saves Q Stem's BPM and key into the
file. You choose standard (`Am`) or Camelot (`8A`) notation. Only those two tags change; audio,
artwork, cue points and everything else are left alone. rekordbox and Serato read these tags.

**Compare folder... (accuracy check).** Pick a folder of tracks that already have BPM/key tags
(e.g. analysed by Mixed In Key). Q Stem analyses every track (subfolders included) **without
changing any files**, and saves a CSV report to your Desktop showing where it agrees and disagrees.
The bottom bar shows a summary. This is how we tune accuracy on real music.

## Test checklist for v0.1.4

1. **Install** v0.1.4 over the old version.
2. Load a few tracks you know: the key's **Confidence** line is now a good guide. "High" answers
   matched your tags 83% of the time.
3. Load a trap or hip-hop track around 140–150 BPM: it should read 70–75 (2× for full tempo).

If anything goes wrong, send a screenshot and the version line from the bottom-right corner.

## Roadmap

| Milestone | What you get |
|---|---|
| M0 · Build pipeline ✓ | Installer; plugin loads in Studio Pro; audio passes through |
| **M1 · Analyzer** ← *you are here* | Load WAV/AIFF/FLAC/MP3; waveform; BPM + key (standard and Camelot); write tags; folder accuracy check |
| M2 · Separation engine | 4 stems (vocals, drums, bass, other) on the GPU; speed test on the RX 5600 XT |
| M3 · RX-style workspace | Stem lanes, solo/mute, drag stems into Studio Pro tracks, export WAV/AIFF/FLAC/MP3 |
| M4 · ARA2 in Studio Pro | Drop Q Stem on an audio event and separate it in place |
| M5 · Best mode + extras | Highest-quality separation mode, rekordbox export, polish |

---

## For developers

**Stack:** C++20 · [JUCE 9.0.7](https://juce.com) and [TagLib 2.3.2](https://taglib.org) (both fetched
automatically by CMake) · CMake ≥ 3.22 · Inno Setup 6 for the installer.

**How builds happen:** `.github/workflows/build.yml` runs on every push on a Windows runner:
configure → build Release → run unit tests → verify outputs → build the installer → upload it to the run.
A push to `main` whose version (in `CMakeLists.txt`) hasn't been released yet also publishes a
GitHub Release `vX.Y.Z` with the installer attached.

**Build locally on Windows** (Visual Studio 2022 or newer with "Desktop development with C++"):

```powershell
cmake -B build -A x64
cmake --build build --config Release
# Optional installer:
iscc /DAppVersion=0.0.1 /DArtefactsDir=build\QStem_artefacts\Release installer\QStem.iss
```

Use `-DQSTEM_JUCE_DIR=...` / `-DQSTEM_TAGLIB_DIR=...` to build against local checkouts instead of
downloading them. Run the tests with `ctest --test-dir build -C Release --output-on-failure`.

**Layout**

```
CMakeLists.txt              Project, plugin and test definitions (version number lives here)
Source/
  PluginProcessor.*         Audio engine: pass-through, preview playback, meters, saved state
  PluginEditor.*            Main window (header, track panel, result cards, status bar)
  Analysis/
    TempoDetector.*         BPM: spectral-flux onsets + autocorrelation comb + kick-band half/double check
    KeyDetector.*           Key: tonal spectral peaks + tuning estimate + chroma + key templates
    MusicalKey.*            Key names, Camelot/Open Key codes, parsing of DJ software tags
    TrackAnalyzer.*         Runs all analysis on a decoded track
  IO/
    AudioFileLoader.*       WAV/AIFF/FLAC/MP3 decoding (always to stereo)
    TagIO.*                 BPM/key tag read/write (ID3v2 TBPM/TKEY, FLAC BPM/INITIALKEY)
  Engine/
    TrackSession.*          The loaded track: background load/analysis, preview transport
    BatchCompare.*          Folder analysis vs existing tags, CSV report
  UI/                       Theme, look-and-feel, waveform, result cards, meters
Tests/                      Unit tests (synthetic music with known BPM/key, file + tag round-trips)
installer/QStem.iss         Windows installer script
.github/workflows/          Automated Windows build, tests and release
```

**How the analysis works (and its limits)**

- *BPM*: tested on synthetic grooves from 90 to 174 BPM at 44.1 and 48 kHz. It assumes a steady
  tempo. Tracks with tempo changes get the dominant tempo.
- *Key*: whitened semitone spectrum with overtone removal and kick-range exclusion, classified
  by a model **trained on Darel's full library** (3,190 tagged tracks across house, drum & bass,
  hip-hop, R&B and pop). 5-fold cross-validation: 61.5% exact matches with the tags (MIREX 0.712),
  vs 58.2% for the v0.1.3 templates and 44.8% for textbook Krumhansl on the same tracks. Confidence
  is calibrated: "High" answers matched 83% of the time. Retrain from any new Compare report with
  `tools/train_key_model.py` (`tools/tune_key_templates.py` compares template methods).
- *BPM*: 140+ BPM is reported at half speed (best agreement with the library's tags: 89.9%). A
  2:3 check fixes drum & bass reading as ~116 (80 tracks fixed, none made worse).
- Synthetic tests only prove the code is correct. Real-world accuracy comes from **Compare folder**.

**Releasing a new version:** bump `project(QStem VERSION x.y.z)` in `CMakeLists.txt` and merge to
`main`. The workflow publishes `vx.y.z` automatically.

**Licensing note:** JUCE is dual-licensed (AGPLv3 or the JUCE commercial licence). TagLib is used
under the MPL 1.1. Fine for personal and private use. Before any public or paid release, review the
JUCE licence, the separation-model licences, and add code signing.
