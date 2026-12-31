<p align="center">
  <img src="assets/delight.png" width="96" height="96" alt="">
</p>

<h1 align="center">Delight</h1>

Delight turns your cursor into a moving light on the Windows desktop. Text, icons and images appear raised as the light passes over them. Clicks send ripples across the surface, and bass hits can pulse the light. The overlay lets clicks pass through to your apps.

<p align="center">
  <img src="assets/delight.gif" width="640" alt="Delight lighting the desktop around the cursor and sending ripples across the screen on click">
</p>

## Getting started

Run `Delight.exe` and right-click its notification area icon to open the menu. Press **Ctrl+Alt+P** to pause or resume and **Ctrl+Alt+Q** to exit.

### Preferences

Delight saves your preset, light adjustments, effects, pause state and app exclusions under `HKEY_CURRENT_USER\Software\Delight`. Tray commands and keyboard shortcuts save changes immediately.

- **Start with Windows** starts this copy of Delight when you sign in. It is off by default. The setting uses the current user's Windows Run key. If you move the executable, turn this option on again from its new location.
- **Excluded Apps** lists open apps and previously excluded apps. Open the app first, then check its executable name in this menu. Delight hides the overlay and stops capturing frames and analyzing audio while that app has focus. Uncheck it to allow it again, even after the app closes. Matching ignores case and applies to every executable with the same filename. Windows may prevent Delight from identifying some protected processes.
- **Restore Defaults** asks for confirmation, resets all effects and adjustments, resumes the overlay, clears exclusions and disables automatic startup.

### Effects

**Brightness** adjusts direct light intensity from 10% to 200% in steps of 10 percentage points. At 100% each preset uses its original intensity. The setting applies across presets and restarts. Music response scales with the selected brightness.

**Motion Response** makes the light follow the pointer with a slight delay. Fast movements shrink its radius by up to 45%. **Adaptive Color** follows nearby colors and returns to the preset color over neutral areas.

**Music Visualizer** uses WASAPI loopback to analyze the default audio output. It does not use the microphone or save recordings. Bass hits briefly reduce direct light intensity by up to 82% without changing the radius. Motion, adaptive color and music response are enabled by default.

**Click Ripples** supports three overlapping waves. A left click lasts 1.2 seconds. A right click produces a smaller wave lasting 0.72 seconds. Delight fades out during full-screen use and after ten seconds of inactivity.

## Keyboard shortcuts

Hold **Ctrl+Alt** and press the key shown below.

| Key | Action |
| --- | --- |
| + / - | Increase or decrease brightness using the main keyboard |
| P | Pause or resume |
| M | Cycle through Brushed Metal, Natural Satin and Studio Light. Only intensity and color change. |
| S | Toggle shadows |
| C | Toggle adaptive color |
| F | Toggle click ripples |
| I | Invert the height map |
| R | Reload `shaders/delight.hlsl` |
| Up / Down | Increase or decrease radius (100–600 px) |
| Right / Left | Increase or decrease surface relief (0.5–8.0) |
| Page Up / Page Down | Increase or decrease shadow strength (0.1–1.0) |
| Home / End | Raise or lower the light (60–500 px) |
| Q | Exit |

## Build and run

Use Visual Studio 2022 with the C++ desktop workload, a Windows SDK and CMake 3.20 or later. Run these commands in PowerShell from the repository root.

```powershell
cmake -S . -B build/motion -G "Visual Studio 17 2022" -A x64
cmake --build build/motion --config Release
.\build\motion\Release\Delight.exe
```

## Diagnostics

```powershell
$exe = '.\build\motion\Release\Delight.exe'
& $exe --settings-test | Out-String
& $exe --self-test | Out-String
& $exe --self-test-transfer | Out-String
& $exe --audio-test | Out-String
```

The settings test checks persistence, app names, startup and reset in a temporary registry key. The display tests report monitor bounds, capture and render adapters, shader readiness and overlay routing. The transfer test exercises separate devices even on a single GPU. The audio test checks synthetic bass signals and the WASAPI connection.

## How it works

- **Displays.** Each monitor has a DXGI Desktop Duplication session and a transparent DirectComposition window. Only the monitor under the pointer draws the effect. Delight detects display layout changes and shares preferences across monitors.
- **Hybrid graphics.** Capture runs on the adapter connected to each display. Rendering prefers the first high-performance hardware adapter and falls back to the display adapter if initialization fails. Transferring updated frames between GPUs uses system memory and can increase latency and power consumption. Check `captureGPU` and `renderGPU` in the display test output.
- **Lighting.** Direct3D 11 reuses the last frame when the desktop is static. A multiscale Scharr filter converts local height differences into surface normals. The shader combines diffuse light, Blinn–Phong highlights and a soft radial edge. The overlay requests capture exclusion with `WDA_EXCLUDEFROMCAPTURE` to prevent feedback.
- **Ripples.** Each wave covers 320 × 320 pixels on a 128 × 128 grid. The GPU builds an obstacle map once per click, filtering thin text strokes. Reflections use a 0.63–0.77 transition or a significant local height difference. Three independent fields advance at 70 Hz. Simulation draw calls stop when no waves remain.

## License

Delight is released under the [MIT License](LICENSE).
