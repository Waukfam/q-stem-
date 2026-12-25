# Q Stem

Stem separation and BPM/key analysis for making bootlegs and remixes.
Runs as a **VST3 plugin** inside Fender Studio Pro / Studio One and as a **standalone Windows app**.

> **Current stage: Milestone 4, Q Stem on a clip in Studio One (v0.4.4: reopened clips show their stems and choice).**
> Load a track, get its **BPM** and **key**, and split it into **vocals, drums, bass and other** on
> your graphics card. Solo/mute stems while previewing, and drag them straight into Studio Pro.

---

## Install (Windows)

1. Go to the **Releases** page of this repository (right-hand side on GitHub, or the **Releases** link
   at `github.com/Waukfam/q-stem-/releases`).
2. Under the newest release, download **`QStem-<version>-Windows-Setup.exe`**.
3. Run it. If Windows says *"Windows protected your PC"*, click **More info → Run anyway**
   (or, before running it: right-click the installer → **Properties** → tick **Unblock** → OK;
   see [Windows SmartScreen](#windows-smartscreen) below).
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
the preview level. Every newly loaded song starts at **−2 dB** (double-click the slider to go back
to −2 dB). A saved Studio Pro project keeps the level it was saved with.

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

- **CPU (full)**, the default. Uses all your processor cores. The safe, fast choice on a PC whose
  power supply can't run the graphics card at full load.
- **CPU (light)**: half the cores, so a DAW playing at the same time stays smooth.
- **GPU (gentle)**: the graphics card with its clocks, voltage and power limit turned right down for
  the length of the separation (AMD cards, through AMD's own ADLX driver toolkit), resting between
  chunks. For power supplies that can't run the card flat out. Your card's own settings are saved
  to disk first and put back afterwards (and on the next launch, if the PC went down mid-run). If
  the card can't be limited, gentle mode doesn't use it at all and runs on the CPU. The strength
  is under **Options › GPU (gentle) power** (Lowest is the default).
- **GPU (fast)**: the graphics card through DirectML at full power (AMD cards like the RX 5600 XT
  work). Needs a power supply that can handle the card at full load (for the RX 5600 XT,
  500–550 W).

**GPU accuracy check.** Some graphics drivers run DirectML without errors but compute wrong numbers
(Darel's RX 5600 XT with driver 32.0.21030 was off by ~40,000×, which showed up as odd waveforms
and stems louder than the track). So the first GPU run each session checks one chunk against the
CPU. If the result is wrong it tries other DirectML settings in turn (AMD's own driver kernels
off, less graph optimisation) and uses the first that matches. The working setting is remembered
for that card, driver and Q Stem version, and tried first next time. If none match, Q Stem uses
the CPU and doesn't re-test until the driver or Q Stem is updated. The log shows every setting
tried and its difference from the CPU.

The first GPU run after opening Q Stem takes longer (model loading plus the check). If a GPU run has ever restarted the PC, Q Stem asks before switching back to either GPU mode.

**Options** (next to Log):

- **Separation quality**: **Best** (vocals from the Mel-Band RoFormer vocal model, then the
  fine-tuned drums, bass and other models on the track minus those vocals: the cleanest vocals and
  less vocal bleed in the other stems; slowest, made for the GPU), **Fine-tuned** (default: four
  specialist Demucs models), **Quick** (less overlap between chunks, ~15% faster, slightly rougher),
  **Standard** (the Demucs default), **High** (two passes on slightly shifted copies of the track,
  averaged: smoother, fewer grainy artefacts, about twice the time). Each matches its original
  software's output (Demucs, or Kim's Mel-Band RoFormer code) to a fraction of a percent.
  The first Best run on a GPU checks the vocal model against the CPU once (about a minute) and
  remembers the answer for that card and driver.
- **Stem files**: 16-bit, 24-bit (default) or 32-bit float WAV.
- **Dither** (16/24-bit): Off, **TPDF** (default), or TPDF + noise shaping. Dither turns rounding
  error into a smooth, steady hiss so quiet tails and fades don't turn gritty; noise shaping moves
  that hiss up to where the ear is less sensitive. At 24-bit it's around −141 dBFS (inaudible); it
  matters at 16-bit. Changing these re-saves the current stems straight away. (Graininess *inside*
  a stem comes from the separation itself: use **High** quality for that.)

The status line shows progress, the time left, and when done, how long it took and on what
(e.g. "Done in 120 s on CPU (4 cores)").

**Safety net.** If a GPU run ever stops your PC (or Q Stem) before it finishes, Q Stem notices the
next time it opens, switches itself back to **CPU (full)**, and shows a yellow warning. It can't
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

## Test checklist for v0.5.2 (Best quality on a PC with a weak power supply)

v0.5.1 got through the one-time check but the PC still powered off on the 3rd chunk at the lowest
power limit: the vocal model's GPU work (about 2 s per piece) is too much for a 300 W supply, and
the card was no faster than the CPU for it. In **GPU (gentle)**, Best now runs the vocal model on
the **CPU** (safe; about 25-30 minutes per 3-4 minute track on an i5-4440S) and the drums, bass and
other models on the GPU (gentle) as before. Best is the "queue it overnight" mode on this PC
(Batch queue); Fine-tuned stays the everyday mode. In GPU (fast), on a PC with a proper power
supply, Best uses the GPU for everything.

1. GPU (gentle), **Best**, Separate: the Log says "the vocal model runs on the CPU"; the card stays
   cool while the vocals are done, the PC stays on, and the progress bar moves steadily.
2. Compare the vocals with Fine-tuned on the same track and send the Log.

## Test checklist for v0.5.1 (Best quality, gentle on the power supply)

v0.5.0's one-time check ran the whole vocal model as one long GPU job and cut the power on a PC
with a 300 W supply, even with the power limit lowered. v0.5.1 runs it as 14 short pieces with a
rest after each (GPU gentle), and logs each step before it happens.

1. **Options → Separation quality → Best**, GPU (gentle), **Lowest** strength for the first try, then
   **Separate stems**. The first run does the one-time check (about a minute).
2. If the PC stays on: note the time, compare the vocals with Fine-tuned, send the Log.
3. If it ever powers off: send the newest log from `%APPDATA%\Q Stem\Logs` (its last line shows
   which piece was running) and go back to Fine-tuned.

## Test checklist for v0.5.0 (Best quality)

1. **Options → Separation quality → Best**, GPU (gentle), then **Separate stems** on a track you know.
   The first run does a one-time check of the vocal model (about a minute; the Log says
   "One-time check of the vocal model"). Later runs skip it.
2. Compare the **vocals** with Fine-tuned on the same track: less hiss/graininess, cleaner breaths
   and reverb tails, less hi-hat and synth bleed. Check drums/bass/other for vocal bleed too.
3. Note the time it shows ("Done in ... s") and the track length, and send the Log
   (`%APPDATA%\Q Stem\Logs`) so we can see the vocal-chunk timings and power draw.
4. Fine-tuned and the other qualities work as before.

## Test checklist for v0.4.4

1. **Reopen a song with Q Stem's window open** (as Studio One does when it was open at save): within a
   second or two of the song loading, the stem lanes fill in, **Clip plays** shows your choice (e.g.
   *Your mix*), and the M / S buttons and faders match what the clip plays.
2. Q Stem on a clip no longer shows *Compare folder…* (that's for the app).

## Test checklist for v0.4.3

1. **Reopening a song shows the clip's stems:** send stems to a clip (any choice), save, close, reopen,
   then open Q Stem on that clip. The stem lanes are filled straight away (no separating again), and
   for *What you hear now* the M / S buttons and faders come back as you left them.
2. **"What you hear now" survives save + reopen** (e.g. solo vocals → *What you hear now* → save →
   reopen: the clip still plays vocals only).
3. **MP3 stems:** sending to a clip now also writes lossless copies in a "For the song (lossless)"
   folder next to the stems, so the clip comes back after reopening even with MP3 stems.
4. If a clip ever comes back as the original, Q Stem now says why, and **Logs\clips.log** (in
   %APPDATA%\Q Stem) records every send, save and reopen. Please send that file.

## Test checklist for v0.4.2

1. **Send stems to the clip (Studio One, Q Stem on a clip):** separate the clip, then use the new
   **Clip plays: Original** button in the Stems header and pick what the clip on the timeline plays:
   *Vocals only*, *No vocals*, *Drums / Bass / Other only*, or *What you hear now* (your mute / solo /
   volumes). Press play in Studio One: the clip plays that. **Original audio** undoes it.
   - It's saved with the song: close and reopen the song, and the clip still plays your choice
     (rebuilt from the stem files, so don't delete or move them; MP3 stems can't do this).
   - Studio One still draws the clip's original waveform; only the sound changes. To make it a real
     audio file, use Studio One's render for Event FX (or drag the stem out as before).
2. Resizable editor: see v0.4.1 below.

## Test checklist for v0.4.1

1. **Resizable editor (Studio One's edit panel, any DAW, the app):** Q Stem now shrinks down to
   900 × 420. Below about 800 px tall it switches to a compact layout: the BPM / key / tags cards fold
   away and BPM + key show on the track line (e.g. "124 BPM · Am (8A)"); the stems keep their room
   first, the waveform takes the rest. Drag it taller again and the full layout comes back.
2. **Opening Q Stem on a clip in Studio One 6:** drag **Q Stem** from Browser → Effects (the *Event
   Editors* folder, if present) **onto the clip** (tooltip must say "Event FX"; hold Alt if it says
   "Add FX on channel"), or click the clip → Inspector (F4) → Event FX → + → Q Stem.



1. **Restore down (standalone):** the title bar now has minimise, **maximise / restore down** and
   close. Double-clicking the title bar does the same as maximise.
2. **Q Stem on a clip in Studio One 6 (ARA)** (v0.4.0):
   - Install, then let Studio One rescan plug-ins (restart Studio One; if Q Stem's ARA option doesn't
     show, Options → Locations → VST Plug-ins → *Reset Blacklist*, then restart).
   - Right-click an audio event → **Audio → Edit with Q Stem** (like Melodyne). If that command isn't
     there: drag the **Q Stem VST3** from the Browser → Effects onto the event (Event FX).
   - Q Stem opens with that clip loaded straight from Studio One (no export). The clip keeps playing
     its original audio on the timeline.
   - BPM + key show as usual; **Separate**; drag the stems onto new tracks. Stem names carry the
     clip's name, BPM and key (e.g. `Vocal Take - Vocals - 124 BPM - 8A`), and Studio One names the
     dropped events after them.
   - Select another clip in Studio One, then click **Load clip** to switch.
   - Only the visible part of a trimmed clip is separated, so drop the stems at the clip's start and
     they line up.
3. As a normal insert (not on a clip) and as the standalone app, everything works as before.

Why GPU stems were wrong before v0.2.6: see [docs/GPU-DIAGNOSIS.md](docs/GPU-DIAGNOSIS.md).

If anything goes wrong, send a screenshot and the version line from the bottom-right corner.

## Roadmap

| Milestone | What you get |
|---|---|
| M0 · Build pipeline ✓ | Installer; plugin loads in Studio Pro; audio passes through |
| M1 · Analyzer ✓ | Load WAV/AIFF/FLAC/MP3; waveform; BPM + key (standard and Camelot); write tags; folder accuracy check |
| M2 · Separation engine ✓ | 4 stems on the GPU; stem lanes with solo/mute; drag stems into Studio Pro; 24-bit WAV; speed test on the RX 5600 XT |
| M3 · RX-style workspace ✓ | Stem gain, export choices (WAV/AIFF/FLAC/MP3, bit depth, destination incl. cloud folders), spectrogram, batch queue |
| M4 · ARA2 in Studio Pro ✓ | Drop Q Stem on an audio event and separate it in place; the clip can play chosen stems |
| **M5 · Best mode + extras** ← *you are here* | Best quality (v0.5.0), rekordbox export, polish |

---

## For developers

**Stack:** C++20 · [JUCE 9.0.7](https://juce.com) and [TagLib 2.3.2](https://taglib.org) (both fetched
automatically by CMake) · [ONNX Runtime](https://onnxruntime.ai) 1.24.4 with DirectML (NuGet),
loaded at run time · [HTDemucs](https://github.com/facebookresearch/demucs) exported to ONNX ·
[AMD ADLX](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX) (MIT, Windows; uses the driver's own DLL) ·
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
    SeparationSafety.*      Shared settings, GPU crash guard (marker files), disk-synced diagnostic log
    GpuPowerCap.*           GPU (gentle): save → cap → restore of the card's tuning, crash recovery
    GpuAdlx.*               AMD ADLX layer (Windows, no JUCE): clocks, voltage, power limit, watts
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
- Quick (10% overlap) and High (2 shifted passes) are checked against PyTorch's `apply_model` with
  the same settings (Q Stem uses evenly spaced shifts where Demucs picks random ones, so results
  are repeatable).
- The spectrogram work around the model runs on several threads (up to 8), between model runs.

**Releasing a new version:** bump `project(QStem VERSION x.y.z)` in `CMakeLists.txt` and merge to
`main`. The workflow publishes `vx.y.z` automatically.

**Licensing note:** JUCE is dual-licensed (AGPLv3 or the JUCE commercial licence). TagLib is used
under the MPL 1.1. Fine for personal and private use. Before any public or paid release, review the
JUCE licence, the separation-model licences, and add code signing. ONNX Runtime is MIT-licensed;
DirectML is redistributed under Microsoft's DirectML licence (both included in `Runtime\`). The
HTDemucs code and weights are MIT-licensed (facebookresearch/demucs). The Mel-Band RoFormer vocal
model ("Best") uses Kimberley Jensen's weights (huggingface.co/KimberleyJSN/melbandroformer, listed
as MIT there) and her model code (based on lucidrains' BS-RoFormer and ZFTurbo's training code,
MIT); some redistributions label RoFormer weights CC BY-NC-SA, so check this before any sale.

## Windows SmartScreen

*"Windows protected your PC"* is Microsoft Defender SmartScreen. It appears for downloaded
programs that aren't **code-signed** (signed programs show a verified publisher name). It isn't a
virus detection. Workarounds today: **More info → Run anyway**, or right-click the installer →
**Properties** → **Unblock** before running it.

The proper fix is code signing in the build pipeline. Microsoft's **Artifact Signing** (formerly
Trusted Signing) is the cheapest route: about $10/month, open to individual developers in the US
and Canada, after an identity check that takes a few business days. Even signed, a new publisher
keeps seeing the warning until enough downloads build SmartScreen "reputation" (usually weeks), but
the installer then shows a verified name instead of "Unknown publisher". Once an account exists,
signing slots into `.github/workflows/build.yml` with the credentials stored as GitHub secrets
(never in the code).
