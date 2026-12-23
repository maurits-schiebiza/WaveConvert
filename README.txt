WAVECONVERT 0.7.0

GET WINDOWS AND MAC INSTALLERS FROM GITHUB
1. Create a new GitHub repository. Public or private both work.
2. Upload all files inside this folder to the repository. Keep the .github
   folder. Its workflow file must be at .github/workflows/install.yml.
3. In the repository, open Actions and choose Build WaveConvert installers.
   Choose Run workflow, then Run workflow again.
4. Wait for the Windows and macOS jobs to finish. Open each job artifact
   named WaveConvert-Windows or WaveConvert-macOS and download it.
   Windows downloads WaveConvert Setup.exe. Mac downloads a DMG containing
   WaveConvert Setup.app.
5. For a permanent release, open Releases, choose Draft a new release,
   create a tag such as v0.7.0, then publish. Publishing a v* tag builds
   and attaches both installers to the release automatically.

This produces ready-to-install builds. People installing these releases do
not need Visual Studio, CMake or Xcode. The installers still need internet
for optional YouTube tools and stem model downloads. Unsigned builds may
show Windows SmartScreen or macOS security prompts.

WINDOWS INSTALL
Run WaveConvert Setup.exe. The wizard lets you choose VST3 and Standalone.
For FL Studio, select a VST3 folder such as
C:\Program Files\Common Files\VST3 or your own D:\\64-bit\\VST3 folder.
In FL Studio choose Options > Manage plugins > Find installed plugins.
Add your custom VST3 directory if you used one. Open WaveConvert as an
instrument on the Channel Rack. Standalone installs into your user Programs
folder and adds a Start menu shortcut.

MAC INSTALL
Open the DMG and launch WaveConvert Setup.app. Choose VST3 for hosts such
as Ableton Live, Audio Unit for Logic Pro, or Standalone. Audio Unit goes
in ~/Library/Audio/Plug-Ins/Components. VST3 goes in
~/Library/Audio/Plug-Ins/VST3. Open your DAW and rescan plugins. If macOS
blocks an unsigned app, use Finder's Open command from the right-click menu.

OPTIONAL SETUP
Choose YouTube tools to install yt-dlp, Deno and FFmpeg. On macOS this uses
Homebrew. Choose Stem separation to install its Python environment and AI
model. This can take several minutes and several GB. Windows lets you
choose NVIDIA or CPU. Mac currently uses CPU.

DRUMS AND STRETCH
Open the arrow beside the metronome and choose Drums. Pick a basic pattern,
click the 16 step squares to change it, or load your own kick, snare and hat.
The drum level is separate from preview volume. Choose Music, Drums, Tape
or Warp under Export > Sound. Warp currently has one movable midpoint.

SOURCE BUILD
For developers building the plugin directly, install Visual Studio C++ Build
Tools, CMake and Windows SDK on Windows, or Xcode Command Line Tools on Mac.
Run Build.cmd on Windows. On Mac run cmake -S . -B build, cmake --build
build --config Release, then inspect build/WaveConvert_artefacts/Release.
