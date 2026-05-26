# EyeTrackingTest

Minimal native Windows OpenXR application for checking whether gaze tracking is exposed through `XR_EXT_eye_gaze_interaction`.

The app renders a low-contrast grey dot field in the headset and a single marker three meters along the current direction:

- Green marker: OpenXR eye gaze pose is active.
- Amber marker: eye gaze is unavailable or inactive, so the app falls back to head direction.

## Download and Run

Download the newest Windows zip from the [latest release](https://github.com/yar/EyeTrackingTest/releases/latest), then unzip the file.

You can run `EyeTrackingTest.exe` directly from the unzipped folder. Alternatively, run it from PowerShell or cmd; in that case the console output will stay visible.

The most important line in the console output is:

```text
Eye gaze interaction support: yes
```

If that line says `no`, the current OpenXR runtime/headset setup is not exposing `XR_EXT_eye_gaze_interaction`.

## Build

This repo uses `mise` for CMake and Ninja, and Visual Studio's command-line compiler environment for MSVC.

```powershell
.\scripts\build.ps1
```

Run:

```powershell
.\scripts\run.ps1
```

## Visual Studio Components

If the build cannot find MSVC or the Windows SDK, install these Visual Studio components:

- Desktop development with C++
- MSVC x64/x86 build tools
- Windows 10 or Windows 11 SDK

You do not need the Visual Studio CMake component because CMake and Ninja are installed through `mise`.

## Runtime Notes

Use an OpenXR 1.0+ runtime that supports D3D11 and, for the green marker, `XR_EXT_eye_gaze_interaction`. Also make sure eye tracking is enabled and calibrated in the headset/runtime settings.
