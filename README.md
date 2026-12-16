# Q Stem

Stem separation and BPM/key analysis for making bootlegs and remixes.
Runs as a **VST3 plugin** inside Fender Studio Pro / Studio One and as a **standalone Windows app**.

> **Current stage: Milestone 2, stem separation (v0.2.1, stability).**
> Load a track, get its **BPM** and **key**, and split it into **vocals, drums, bass and other** on
> your graphics card. Solo/mute stems while previewing, and drag them straight into Studio Pro.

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
   - the separation model and GPU runtime in `C:\Program Files\Q Stem\Models` and `\Runtime`
     (that's why the installer is about 100 MB; the plugin uses the same copy)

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

**Stems.** Click **Separate stems** in the Stems panel. Q Stem splits the track into **Vocals,
Drums, Bass and Other** using the HTDemucs model. The **Processor** menu next to the button picks
where it runs:

- **CPU (safe)**, the default. Uses half your CPU cores at low priority and never touches the
  graphics card. Slower (a few minutes per track) but can't stress the GPU or power supply.
- **GPU (fast)**: the graphics card through DirectML (AMD cards like the RX 5600 XT work). The
  first run after opening Q Stem takes a few extra seconds while the model loads onto the GPU.

The status line shows progress and, when done, how long it took and on which processor.

**Safety net.** If a GPU run ever stops your PC (or Q Stem) before it finishes, Q Stem notices the
next time it opens, switches itself back to **CPU (safe)**, and shows a yellow warning. It can't
restart your PC in a loop. Every run writes a step-by-step log, saved to disk line by line so it
survives a hard restart: click **Log** to see it (`%APPDATA%\Q Stem\Logs`). The run that crashed is
kept as `separation-crash.log`.

- Stems are saved straight away as **24-bit WAV** in **Desktop › Q Stem › *track name***, named
  `Track - Vocals.wav` and so on. Same sample rate and exact same length as the original, so they
  line up perfectly when dropped at the start of a track. They carry the track's BPM and key tags.
  (If a stem peaks above 0 dBFS, all four are saved as 32-bit float instead, so nothing clips.)
- **M** mutes and **S** solos a stem in the preview. With nothing muted or soloed you hear the
  original file itself.
- **Drag** a stem's handle onto a Studio Pro track (or empty space in the arrange view for a new
  track, or a folder). **Drag all** drops all four at once. **Open folder** shows them in Explorer.
- Separating the same track again replaces its stems. If one is open in another program, the new
  file gets a number instead.

**Compare folder... (accuracy check).** Pick a folder of tracks that already have BPM/key tags
(e.g. analysed by Mixed In Key). Q Stem analyses every track (subfolders included) **without
changing any files**, and saves a CSV report to your Desktop showing where it agrees and disagrees.
The bottom bar shows a summary. This is how we tune accuracy on real music.

## Test checklist for v0.2.1 (finding the PC restart)

v0.2.0 restarted the PC when Separate was clicked. v0.2.1 is about finding out why, safely.
Save any open work first, and use the **standalone app** for all of this.

1. **Windows' own record of the restarts (no Q Stem needed).** Start menu → type
   **reliability** → open **View reliability history**. Click today's red ✖ entries and screenshot
   the details. "Windows was not properly shut down" with no blue screen points to **power**;
   a "BlueScreen" / "Hardware error" entry with a code points to the **graphics driver**.
2. **Install** v0.2.1. It starts in **CPU (safe)**.
3. **CPU test:** separate a ~4-minute track on **CPU (safe)**. Note the "Done in …" line.
   *If the PC restarts on the CPU too*, stop here: that's not the graphics card.
4. **GPU test (once):** switch **Processor** to **GPU (fast)** and separate the same track.
   - If it finishes: note the "Done in … s on GPU" line. 🎉
   - If the PC restarts: open Q Stem again (it will be back on CPU with a yellow warning), click
     **Log**, and send me `separation-crash.log`. Don't retry the GPU.
5. **Drag to DAW** (any run that finished): drag **Drag all** into an empty Studio Pro song.

Send back: the screenshots from step 1, the "Done in …" lines, and the log if the GPU test failed.

If anything goes wrong, send a screenshot and the version line from the bottom-right corner.

## Roadmap

| Milestone | What you get |
|---|---|
| M0 · Build pipeline ✓ | Installer; plugin loads in Studio Pro; audio passes through |
| M1 · Analyzer ✓ | Load WAV/AIFF/FLAC/MP3; waveform; BPM + key (standard and Camelot); write tags; folder accuracy check |
| **M2 · Separation engine** ← *you are here* | 4 stems on the GPU; stem lanes with solo/mute; drag stems into Studio Pro; 24-bit WAV; speed test on the RX 5600 XT |
| M3 · RX-style workspace | Stem gain, export choices (WAV/AIFF/FLAC/MP3, bit depth, destination incl. cloud folders), spectrogram, shortcuts |
| M4 · ARA2 in Studio Pro | Drop Q Stem on an audio event and separate it in place |
| M5 · Best mode + extras | Highest-quality separation mode, rekordbox export, polish |

---

## For developers

**Stack:** C++20 · [JUCE 9.0.7](https://juce.com) and [TagLib 2.3.2](https://taglib.org) (both fetched
automatically by CMake) · [ONNX Runtime](https://onnxruntime.ai) 1.24.4 with DirectML (NuGet),
loaded at run time · [HTDemucs](https://github.com/facebookresearch/demucs) exported to ONNX ·
CMake ≥ 3.22 · Inno Setup 6 for the installer.

**How builds happen:** `.github/workflows/build.yml` runs on every push:
1. *model* (Linux): exports HTDemucs to `htdemucs.onnx` with `tools/export_htdemucs_onnx.py` and
   checks the ONNX model plus Q Stem's STFT against the full PyTorch model. Cached until the script
   or `tools/model-requirements.txt` changes.
2. *windows*: downloads ONNX Runtime DirectML + DirectML from NuGet → configure → build Release →
   unit tests (including the real model on the bundled runtime, CPU) → installer → upload.
A push to `main` whose version (in `CMakeLists.txt`) hasn't been released yet also publishes a
GitHub Release `vX.Y.Z` with the installer attached.

**Build locally on Windows** (Visual Studio 2022 or newer with "Desktop development with C++"):

```powershell
# ONNX Runtime headers + DLLs: unzip the Microsoft.ML.OnnxRuntime.DirectML and Microsoft.AI.DirectML
# NuGet packages (see the workflow), then:
cmake -B build -A x64 -DQSTEM_ORT_INCLUDE_DIR=<package>\build\native\include
cmake --build build --config Release
# Optional installer (bundle\Runtime: onnxruntime.dll + DirectML.dll; bundle\Models: htdemucs.onnx):
iscc /DAppVersion=0.0.1 /DArtefactsDir=build\QStem_artefacts\Release /DBundleDir=bundle installer\QStem.iss
```

Use `-DQSTEM_JUCE_DIR=...` / `-DQSTEM_TAGLIB_DIR=...` to build against local checkouts instead of
downloading them. Run the tests with `ctest --test-dir build -C Release --output-on-failure`.
Environment variables: `QSTEM_ORT_LIBRARY` (runtime library), `QSTEM_MODEL_DIR` (folder with
`htdemucs.onnx`), `QSTEM_STEMS_DIR` (where stems are saved), and `QSTEM_REAL_MODEL` (enables the
real-model test).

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
    StemExporter.*          Saves stems as WAV (temp file + move, float if they'd clip)
  Separation/
    DemucsSpectrogram.*     Demucs's exact STFT/iSTFT (padding, scaling), outside the network
    OnnxEngine.*            Loads ONNX Runtime at run time; DirectML GPU with CPU fallback
    StemSeparator.*         Demucs apply_model: normalise, 7.8 s segments, 25% overlap, blend; resampler
    SeparationSafety.*      Processor setting, GPU crash guard (marker files), disk-synced diagnostic log
  Engine/
    TrackSession.*          The loaded track: background load/analysis/separation, preview transport
    PreviewSource.*         Preview playback: original, or the audible stems (mute/solo, ramped)
    BatchCompare.*          Folder analysis vs existing tags, CSV report
  UI/                       Theme, look-and-feel, waveform, stems panel, result cards, meters
tools/
  export_htdemucs_onnx.py   HTDemucs → ONNX export + check against PyTorch (--tiny: test model)
  train_key_model.py        Retrains the key model from a Compare report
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

**How separation works**

- The network is HTDemucs (4 stems, the standard Demucs v4 model). Its STFT and inverse STFT stay
  outside the ONNX graph (DirectML-friendly) and are reimplemented in C++ to match PyTorch exactly.
- `StemSeparator` reproduces `demucs.apply.apply_model` (shifts = 0): same normalisation, 7.8 s
  segments with 25% overlap and triangular blending. A unit test runs a small random-weight HTDemucs
  through the whole C++ pipeline and matches PyTorch's own output to about 1e-5 of full scale.
- CI also runs the real exported model on the Windows runner's CPU and checks the stems add back
  up to the mix.

**Releasing a new version:** bump `project(QStem VERSION x.y.z)` in `CMakeLists.txt` and merge to
`main`. The workflow publishes `vx.y.z` automatically.

**Licensing note:** JUCE is dual-licensed (AGPLv3 or the JUCE commercial licence). TagLib is used
under the MPL 1.1. Fine for personal and private use. Before any public or paid release, review the
JUCE licence, the separation-model licences, and add code signing. ONNX Runtime is MIT-licensed;
DirectML is redistributed under Microsoft's DirectML licence (both included in `Runtime\`). The
HTDemucs code and weights are MIT-licensed (facebookresearch/demucs).
