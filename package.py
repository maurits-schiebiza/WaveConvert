from pathlib import Path
import shutil,sys,subprocess,zipfile
win=sys.platform=="win32"
root=Path(__file__).resolve().parent
import os
os.chdir(root)
out=root/"build/WaveConvert_artefacts/Release"
with zipfile.ZipFile("release.zip","w",zipfile.ZIP_DEFLATED) as z:
    for folder in (["VST3","Standalone"] if win else ["VST3","Standalone","AU"]):
        expected={"Standalone":"exe" if win else "app","VST3":"vst3","AU":"component"}[folder]
        if not (out/folder/("WaveConvert."+expected)).exists():raise FileNotFoundError(str(out/folder))
        for p in (out/folder).glob("WaveConvert.*"):
            if p.suffix not in (".app",".exe",".component",".vst3"):continue
            for f in (p.rglob("*") if p.is_dir() else [p]):
                if f.is_file():z.write(f,f.relative_to(p.parent))
for name in ["Tools.cmd","Setup-Stems.cmd"]:
    s=Path(name).read_text().replace('if errorlevel 1 echo Download failed. See README for manual installation.','if errorlevel 1 exit /b 1').replace('pause','rem Finished')
    Path("pack").mkdir(exist_ok=True)
    Path("pack",name).write_text(s)
args=[sys.executable,"-m","PyInstaller","--noconfirm","--windowed","--name","WaveConvert Setup","--add-data","release.zip:.","--add-data","separate.py:."]
if win:args+=["--onefile","--add-data","pack/*.cmd:."]
subprocess.run(args+["setup_ui.py"],check=True)
if not win:subprocess.run(["hdiutil","create","-srcfolder","dist/WaveConvert Setup.app","-volname","WaveConvert Setup","WaveConvert.dmg"],check=True)
