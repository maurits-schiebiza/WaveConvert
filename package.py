"""Package the already-built WaveConvert binaries into a desktop installer."""
import importlib.util
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
WIN = sys.platform == "win32"
MAC = sys.platform == "darwin"

def main():
    if not (WIN or MAC):
        raise SystemExit("Package on the target operating system (Windows or macOS).")
    if importlib.util.find_spec("PyInstaller") is None:
        raise SystemExit("Run python -m pip install -r requirements-build.txt first.")

    out = ROOT / "build" / "WaveConvert_artefacts" / "Release"
    targets = [
        out / "VST3" / "WaveConvert.vst3",
        out / "Standalone" / ("WaveConvert.exe" if WIN else "WaveConvert.app"),
    ]
    if MAC:
        targets.append(out / "AU" / "WaveConvert.component")
    for target in targets:
        if not target.exists():
            raise FileNotFoundError(f"Missing build output: {target}")

    # Preserve the executable modes and any links inside macOS bundles.
    payload = ROOT / "release.tar.gz"
    with tarfile.open(payload, "w:gz") as archive:
        for target in targets:
            archive.add(target, arcname=target.name)

    args = [
        sys.executable, "-m", "PyInstaller", "--noconfirm", "--clean",
        "--windowed", "--name", "WaveConvert Setup",
        "--add-data", f"{payload}:.",
        "--add-data", f"{ROOT / 'separate.py'}:.",
    ]
    if WIN:
        args.append("--onefile")
        pack = ROOT / "pack"
        pack.mkdir(exist_ok=True)
        for name in ("Tools.cmd", "Setup-Stems.cmd"):
            src = (ROOT / name).read_text(encoding="utf-8")
            src = src.replace(
                "if errorlevel 1 echo Download failed. See README for manual installation.",
                "if errorlevel 1 exit /b 1",
            ).replace("pause", "rem Finished")
            script = pack / name
            script.write_text(src, encoding="utf-8", newline="\r\n")
            args += ["--add-data", f"{script}:."]
    else:
        args += ["--osx-bundle-identifier", "audio.waveconvert.setup"]
    subprocess.run(args + [str(ROOT / "setup_ui.py")], cwd=ROOT, check=True)

    if WIN:
        installer = ROOT / "dist" / "WaveConvert Setup.exe"
        if not installer.is_file():
            raise FileNotFoundError(installer)
    else:
        # Put the .app itself on the disk image, along with a Finder shortcut.
        stage = ROOT / "dist" / "dmg-stage"
        if stage.exists():
            shutil.rmtree(stage)
        stage.mkdir()
        subprocess.run(["ditto", str(ROOT / "dist" / "WaveConvert Setup.app"),
                        str(stage / "WaveConvert Setup.app")], check=True)
        (stage / "Applications").symlink_to("/Applications")
        subprocess.run(["hdiutil", "create", "-ov", "-format", "UDZO",
                        "-srcfolder", str(stage), "-volname", "WaveConvert Setup",
                        str(ROOT / "WaveConvert.dmg")], check=True)

if __name__ == "__main__":
    main()
