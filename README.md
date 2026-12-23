# WaveConvert

A sample preparation plugin for Windows and macOS. Import audio or YouTube links, audition and trim samples, estimate BPM and key, stretch audio, separate stems, and drag WAV files into your DAW.

## Download and install

Open the [Releases page](https://github.com/maurits-schiebiza/WaveConvert/releases) for published builds. During development, installers are also available as artifacts from successful [Actions runs](https://github.com/maurits-schiebiza/WaveConvert/actions).

| Platform | Installer | Formats |
| --- | --- | --- |
| Windows x64 | `WaveConvert Setup.exe` | VST3, standalone |
| macOS Apple Silicon (local build only) | `WaveConvert.dmg` | VST3, Audio Unit, standalone |

These installers contain precompiled plugin and application binaries. The core installation does not need Visual Studio, CMake, Xcode or Python. Development builds are unsigned; the OS may require confirmation before opening them.

1. Close your DAW and open the installer. On Mac, open the DMG and launch WaveConvert Setup.
2. Select VST3, standalone, and/or Audio Unit (Mac only). Choose the folder your DAW scans.
3. Choose optional YouTube tools or stem separation if needed. Click **Install** and follow the progress display. The optional downloads may take several minutes.
4. Open your DAW and scan for WaveConvert.

### FL Studio

Choose **Options → Manage plugins → Find installed plugins**. Add the parent folder you chose in Setup to your plugin search paths if necessary. Load WaveConvert as an instrument on the Channel Rack. On Windows, Setup can install to a writable custom folder such as `D:\VST3` or to the standard VST3 directory if you have permission.

### Logic Pro

Select Audio Unit in the macOS installer. Create a software instrument track and look under AU Instruments for WaveConvert. The default destination is your user Library's Audio/Plug-Ins/Components folder.

### Optional audio tools

- **YouTube import:** the Windows installer downloads yt-dlp, Deno and FFmpeg. The Mac installer uses Homebrew if available.
- **Stem separation:** install Python 3.12 (64-bit; include the Python launcher on Windows) before selecting this option. Windows supports CPU and NVIDIA CUDA 12.4, selectable directly in Setup. Mac uses CPU. The model and dependencies can require several gigabytes.
- **Local file import, trimming and WAV export** work without the optional tools.

## Using WaveConvert

- Import local audio or a supported URL. Leading and trailing silence is detected automatically.
- Drag the start and end handles, zoom or move the overview strip. Auto trim restores detected markers.
- Use Space to play/stop when the plugin has keyboard focus. Drag BPM vertically on the left, middle or right for steps of 1, 0.1 or 0.01 BPM. Set the BPM and use the metronome or editable drum patterns.
- Select Export → Sound for Music, Drums, Tape or Warp stretching. Warp has one adjustable midpoint.
- Export a 24-bit WAV or drag the prepared clip into the DAW. In Separation, drag **Drag** beside a stem or **Drag all stems** into the DAW. Each 24-bit WAV covers the current selection at original speed and level, before mixer and export effects. If your DAW only accepts one file per drop, use the individual controls.

Use only audio you have permission to download and use.

## Building releases

GitHub Actions compiles the software and packages the compiled binaries. Run **Build WaveConvert installers** from the Actions tab. A push to main also starts a build, and a `v*` tag builds and attaches installers to a GitHub Release.

- Windows: MSVC C++ development tools, CMake and Windows SDK.
- Mac: Xcode and CMake. GitHub Actions currently builds Windows only. Mac builds are local. For a local universal build, configure CMake with `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`, install universal2 Python 3.12 from python.org, and run `python package.py --universal2` after compiling.
- Packaging: Python 3.12 and `python -m pip install -r requirements-build.txt`.

The CMake build outputs are under `build/WaveConvert_artefacts/Release`. Run `python package.py` on the same platform after the build to create its installer.

## Troubleshooting

If a plugin is missing, verify that the complete VST3 bundle was installed in a scanned folder. Close your DAW before updating the plugin. The installer shows a live activity log and a Copy log button. If a Windows copy makes no progress for 60 seconds, setup stops before replacing the existing plugin. Close your DAW, check destination permissions or change to a writable VST3 folder, then retry. For stem setup failures, use the activity log or the worker log in WaveConvert's user data folder.
