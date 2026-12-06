# WarpathV2

WarpathV2 is a time-warping effect plugin (VST3, plus AU on macOS) in the same family as Cableguys TimeShaper. It is an original implementation, not a copy of their code or interface.

## How it works

The plugin records audio into a buffer. A loop cycle, locked to the host tempo, defines a window of time. You draw a curve over that cycle. The curve says where a virtual playhead reads from inside the window:

- the dashed diagonal is normal playback
- a flat line freezes the playhead on one spot (a held buzz or silence). For a stutter, draw short ramps that jump back, like a saw blade, or use the generator
- a falling line plays backwards
- a shallow slope slows down (and lowers pitch), a steep slope speeds up
- a curve that flattens towards the end is a tape stop

Vertical jumps in the curve are crossfaded (the Smooth knob sets how long) so they click less.

## Controls

| Control | What it does |
|---|---|
| Length | Loop cycle, from 1/32 note up to 4 bars. Follows the host time signature for bars. |
| Depth | Blend between untouched timing (0%) and the full curve (100%). |
| Smooth | Crossfade time used when the playhead jumps. Longer is softer, shorter is punchier. |
| Mix | Dry/wet. |
| Grid | Free draw, or step columns (4, 8, 16, 32). In step mode values snap to the grid, so the staircase diagonal is a chopped-up normal playback. |
| Flip V / Flip H | Invert the curve, or mirror it in time. |
| x2 / x3 | Play the pattern two or three times per cycle. |
| Random | Random 8-step pattern. With the Scatter shape selected it re-rolls the scatter instead. |
| Shape / Repeats / Amount | Builds a curve for you, live. Stutter and Scatter keep the original pitch. Reverse chunks, Slow down, Catch up and Wobble bend pitch like tape. Repeats is how many times per loop the shape happens, Amount is how strong it is (0 = no effect). |
| Presets | Normal, Reverse, Half-time, Tape stop, Stutter 1/4, 1/8, 1/3, Scratch, Backspin, Random steps. |

Double-click the curve to reset it to normal playback. The curve is saved with your Live set.

When the transport is stopped the effect free-runs at the host tempo, so you can still hear it while auditioning.

## Getting a build for Ableton (Apple Silicon)

1. Create a new repository on github.com and push this folder to it.
2. Open the repository's **Actions** tab. The "Build WarpathV2" workflow runs on every push (about 10 to 15 minutes the first time).
3. Open the finished run and download the **WarpathV2-macOS** artifact. Unzip it, then unzip `WarpathV2-macOS-VST3.zip`.
4. Remove the download quarantine flag, then copy the plugin into place:

   ```
   xattr -dr com.apple.quarantine WarpathV2.vst3
   mkdir -p ~/Library/Audio/Plug-Ins/VST3
   cp -R WarpathV2.vst3 ~/Library/Audio/Plug-Ins/VST3/
   ```
5. In Live: Settings, Plug-Ins, make sure **Use VST3 Plug-In System Folders** is on, then click **Rescan**. WarpathV2 appears under Plug-Ins.

The build is ad-hoc signed, not notarized, which is why step 4 is needed. A Windows build is produced as well (`WarpathV2-Windows`, copy the `WarpathV2.vst3` folder to `C:\Program Files\Common Files\VST3`).

## Building locally instead

Needs Xcode command line tools and CMake.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build --config Release --parallel
```

The plugin ends up in `build/WarpathV2_artefacts/Release/VST3/`.

## Tests

The DSP lives in `Source/WarpEngine.h` with no JUCE dependency:

```
g++ -std=c++17 -O2 -I Source tests/engine_test.cpp -o engine_test && ./engine_test
```

## Known limits of this first version

- Single band only (no separate low/mid/high curves).
- No MIDI or audio triggering, and no free Hz/ms rate. Length is always tempo-synced.
- The buffer holds 30 seconds, so a 4 bar loop below about 32 BPM is shortened.
- The interface was compiled but not yet looked at on a real screen. Expect to tweak layout and colours.
- Pitch artefacts on fast slopes use cubic interpolation, not a dedicated pitch-shifter.

## Layout

```
Source/WarpEngine.h        curve + time-warp engine (no JUCE)
Source/PluginProcessor.*   parameters, host tempo sync, state saving
Source/PluginEditor.*      interface
Source/CurveEditor.h       drawable curve component
tests/engine_test.cpp      engine tests
.github/workflows/         Mac and Windows build
```
