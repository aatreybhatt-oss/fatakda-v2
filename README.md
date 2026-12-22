# Fatakda v2 - Audio Analysis & Jitter Visual Synthesis Prototype

A high-performance C++ and OpenGL application rewritten from Max/MSP/Jitter for real-time audio input streaming, transient/onset detection, beat/tempo tracking, and GPU-accelerated audio-reactive procedural visual synthesis across two windows.

## Architecture

- **Dual-Window System**:
  - **Window 1: Control Center**: [Dear ImGui](https://github.com/ocornut/imgui) running on **OpenGL 3.3 Core Profile** + **GLFW** for low-latency audio device selection, pre-filtering, and real-time parameter tweaking.
  - **Window 2: Visuals**: Dedicated OpenGL 3.3 surface executing real-time GLSL fragment shaders for procedural basis function compositing and duo tone color mapping.
- **Audio I/O**: [PortAudio](http://www.portaudio.com/) for low-latency CoreAudio input streaming and dynamic parameter switching.
- **Pre-Filtering**: Dual-stage 4th-order cascaded Biquad IIR filter (24 dB/Oct, $Q = 0.71$) for isolating low-frequency kicks and basslines.
- **Beat & Tempo Tracking**: [BTT (michaelkrzyzaniak/Beat-and-Tempo-Tracking)](https://github.com/michaelkrzyzaniak/Beat-and-Tempo-Tracking) for causal, zero-dependency real-time onset detection and tempo estimation.

---

## Features

1. **Dual Window Setup**:
   - Launches both the **Control Center** and the dedicated **Visuals Window** side-by-side.
   - Closing the visual window gracefully hides it; use the pinned **Open / Close Visualizer Window** button in the Control Center header bar to open or close it anytime.

2. **Vizzie `vz.bfgener8r` -> `vz.modemixr` -> `vz.2tonr` Pipeline (2nd Window)**:
   - **Dual `vz.bfgener8r` Modules**:
     - Basis Algorithms: `noise.simplex`, `noise.perlin`, `fractal.fbm`, `fractal.multi.rigid`, `noise.voronoi`, `noise.voronoi.smooth`, `noise.voronoi.crackle`, `noise.checker`.
     - Parameter dials: Zoom, Speed, Origin (X, Y), Octaves, Lacunarity, Gain.
     - Per-layer **Auto Shape (8 Beats)** toggle buttons so each generator independently switches to a random noise shape on the synchronized 8-beat clock (matching the folder media 8-beat cycle).
   - **Vizzie Mode Mixer (`vz.modemixr`)**:
     - Blends the two generator streams using digital compositing modes:
       - **Domain Warp (Distorted)**: Generator 1 distorts the UV coordinate domain of Generator 2.
       - **Alpha Crossfade**
       - **Add**
       - **Multiply**
       - **Screen**
       - **Overlay**
       - **Difference**
       - **Darken (Min)**
       - **Lighten (Max)**
     - Master **Mix / Crossfade Amount** slider ($0.0$ to $1.0$).
   - **Vizzie Two-Tone Posterizer (`vz.2tonr`)**:
     - **Color 1 (Shadows)** & **Color 2 (Highlights)**: RGB color pickers.
     - **Midpoint**: Shifts the transition center threshold between tones.
     - **Threshold**: Adjusts transition sharpness ($0.0$ = silky smooth gradient, $1.0$ = hard graphic posterization).
     - **Invert Tones**: Flip shadow and highlight palette assignments.
     - **Mood Machine** toggle: continuously morphs Color 1 through curated high-contrast colors synced to tempo while computing Color 2 as its complementary inverse, avoiding low-saturation mid-lightness combinations.
   - **Audio-Reactive Time Modulation**:
     - Incoming audio RMS accelerates the evolution speed of both basis functions.
     - Percussive onsets / transients trigger an instantaneous brightness surge across the `vz.2tonr` output.

3. **User-Assignable Visual Modulation Engine**:
   - **Transient-Triggered AD Envelope**:
     - Fast attack with **tempo-synced decay lasting 1 beat by default** ($T_{\text{beat}} = 60.0 / \text{BPM}$).
     - Selectable decay curves: Exponential (natural musical RC curve) or Linear.
     - Enforces a retrigger lockout timer matched to the envelope's decay duration so new transients only fire after the envelope returns to zero.
   - **Tempo-Synced Bi-Directional LFO**:
     - Operates **bi-directionally** $[-1.0, +1.0]$, oscillating symmetrically around the center.
     - Waveform options: Sine (Bi-directional), Triangle, Saw Up, Saw Down, Square.
     - Tempo divisions: $1/4$ Beat, $1/2$ Beat, $1$ Beat (Quarter Note), $2$ Beats, $4$ Beats ($1$ Bar).
     - Custom visual bipolar needle meter in the Control Center showing bidirectional swing in real time.
   - **Audio RMS Modulator**:
     - Continuous audio energy/envelope follower with adjustable attack and release smoothing.
   - **Dynamic User-Assignable Modulation Routing**:
     - Each modulator features direct 1-click destination assignment and bipolar depth sliders ($-1.0$ to $+1.0$).
     - Full 6-slot **Modulation Routing Matrix** supporting any combination of sources mapped to any visual parameters:
       - `BFG 1 / BFG 2`: Zoom, Speed, Origin X, Origin Y
       - `vz.modemixr`: Mix / Crossfade Amount
       - `vz.2tonr`: Midpoint, Threshold, Brightness Flash
     - Live modulated value indicators displayed beside visual parameter sliders.

4. **Audio Input Device Configuration**:
   - Device selector dropdown (Built-in Mic, BlackHole 2ch, external audio interfaces).
   - Sample Rate selector (48 kHz default, switchable to 44.1k, 88.2k, 96k, 192k).
   - Buffer Size selector (512 samples default, switchable from 64 to 2048).
   - Live calculated latency indicator (ms).

6. **Pre-Detection Low-Pass Filter**:
   - Toggleable ON / OFF (Bypassed) right from the Control Center to isolate kick drum and bass frequencies or analyze full-spectrum audio.
   - Fixed slope of **24 dB/Oct** with flat response ($Q = 0.71$).
   - Cutoff frequency slider (40 Hz – 800 Hz).

7. **Transient / Onset Detection & Beat Tracking**:
   - Circular visual LED indicator that flashes bright neon red/orange on attacks with smooth decay.
   - Rhythmic pulsing `BEAT` indicator, real-time BPM readout, and tempo confidence meter.
   - Rhythmic pulse box (`BEAT`) that flashes electric cyan in sync with predicted musical beats.
   - Real-time BPM readout (e.g. `128.0 BPM`); detected tempos above `135 BPM` are automatically halved for all modulation and sync, with a manual **`2x`** button to engage double-time when desired.
   - Tempo confidence / certainty score.
   - Min / Max BPM range filter sliders.
   - One-click tracker reset.

8. **Drag & Drop Media Overlay (Images, Videos & Folders)**:
   - Drag and drop a single image (`.png`, `.jpg`, `.gif`, `.webp`, `.heic`, etc.), video (`.mov`, `.mp4`, `.m4v`), or an entire folder onto the Visuals window.
   - Loads centered over the noise canvas with preserved aspect ratio and alpha support, cycling through folder playlists manually or on beat/time intervals.
   - **Audio-Reactive Media Modulations**:
     - **Combined RMS + Transient Envelope Zoom**: Size reacts to audio RMS using the same `RMS Time Acceleration` control combined with the transient-triggered AD Envelope bounce, smoothed by a dual-stage envelope follower (`RMS Zoom Smoothing`) to eliminate frame-to-frame jitter.
     - **LFO Axis Motion**: Moves symmetrically along the X axis, Y axis, or both via the tempo-synced bi-directional LFO.
     - **Auto Color**: Toggle button extracting a dominant main color and a high-contrast accent color from each displayed image into `vz.2tonr`.

---

## How to Build & Run

### Prerequisites
Installed via Homebrew:
```bash
brew install glfw portaudio
```

### Build
```bash
make -j4
```

### Run
```bash
./bin/fatakda
# or
make run
```

> **macOS Microphone Permission**:
> When you first run `./bin/fatakda`, macOS will prompt:
> *"Fatakda" would like to access the microphone.*
> Click **Allow** so the audio engine can stream live input samples.
