"""WaveConvert desktop installer. Payload is prepared by package.py."""
import os, sys, shutil, subprocess, tempfile, threading, queue
from pathlib import Path
import tkinter as tk
from tkinter import ttk, filedialog, messagebox

win=sys.platform=="win32"
home=Path.home()
base=Path(__file__).parent
data=(Path(os.environ["APPDATA"]) if win else home/"Library")/"WaveConvert"
plugins=Path(os.environ["LOCALAPPDATA"])/"Programs/Common/VST3" if win else home/"Library/Audio/Plug-Ins/VST3"
apps=Path(os.environ["LOCALAPPDATA"])/"Programs/WaveConvert" if win else home/"Applications"
events=queue.Queue()
import tarfile
scratch=tempfile.TemporaryDirectory()
payload=Path(scratch.name)
with tarfile.open(base/"release.tar.gz", "r:gz") as archive:
    archive.extractall(payload, filter="data")

def install_item(src,folder):
    folder.mkdir(parents=True,exist_ok=True)
    target=folder/src.name
    with tempfile.TemporaryDirectory(dir=folder) as temp:
        new=Path(temp)/src.name
        if not win and src.is_dir(): subprocess.run(["ditto",src,new],check=True)
        elif src.is_dir(): shutil.copytree(src,new,symlinks=True)
        else: shutil.copy2(src,new)
        backup=folder/(src.name+".previous")
        if target.is_symlink(): raise RuntimeError("Choose a destination without symbolic links.")
        if target.exists():
            index=1
            while backup.exists():
                index+=1
                backup=folder/(src.name+".previous"+str(index))
            target.rename(backup)
        try: new.rename(target)
        except Exception:
            if backup.exists(): backup.rename(target)
            raise

def worker(items,tools,stems):
    try:
        for name,folder in items:
            events.put(("progress","Installing "+name))
            install_item(payload/name,folder)
        if tools or stems:
            data.mkdir(parents=True,exist_ok=True)
        if tools:
            events.put(("progress","Installing audio tools…"))
            if win:
                subprocess.run(["cmd.exe","/d","/c","Tools.cmd"],cwd=base,check=True,creationflags=subprocess.CREATE_NEW_CONSOLE)
            else:
                folder=data/"tools"
                brew=next((Path(prefix)/"brew" for prefix in ("/opt/homebrew/bin","/usr/local/bin") if (Path(prefix)/"brew").exists()),None)
                if brew:
                    subprocess.run([brew,"install","deno","yt-dlp","ffmpeg"],check=True)
                for tool in ("deno","yt-dlp","ffmpeg"):
                    source=next((Path(prefix)/tool for prefix in ("/opt/homebrew/bin","/usr/local/bin") if (Path(prefix)/tool).exists()),None)
                    if not source: raise RuntimeError("Install Homebrew tools first: brew install ffmpeg deno yt-dlp")
                    folder.mkdir(exist_ok=True)
                    link=folder/tool
                    if link.is_symlink(): link.unlink()
                    if not link.exists(): link.symlink_to(source)
        if stems:
            events.put(("progress","Installing stems. Downloads can take several minutes…"))
            if win:
                subprocess.run(["cmd.exe","/d","/c","Setup-Stems.cmd"],cwd=base,check=True,creationflags=subprocess.CREATE_NEW_CONSOLE)
            else:
                py=next((Path(prefix)/("python3."+v) for v in ("12","11") for prefix in ("/opt/homebrew/bin","/usr/local/bin","/Library/Frameworks/Python.framework/Versions/3."+v+"/bin") if (Path(prefix)/("python3."+v)).exists()),None)
                if not py: raise RuntimeError("Install Python 3.12 from python.org and retry stems.")
                d=data/"stems"
                d.mkdir(exist_ok=True)
                subprocess.run([py,"-m","venv",d/"env"],check=True)
                python=d/"env/bin/python3"
                subprocess.run([python,"-m","pip","install","torch==2.6.0","torchaudio==2.6.0","numpy<2","soundfile","demucs==4.0.1"],check=True)
                shutil.copy2(base/"separate.py",d)
                (d/"device.txt").write_text("cpu")
                subprocess.run([python,d/"separate.py",d,"setup"],check=True)
        events.put(("done","Installed. Reopen your DAW and scan for WaveConvert."))
    except Exception as exc: events.put(("error",str(exc)))

root=tk.Tk()
root.title("WaveConvert Setup")
frame=ttk.Frame(root,padding=28)
frame.pack(fill="both",expand=True)
frame.columnconfigure(0,weight=1)
ttk.Label(frame,text="WaveConvert   /   0.7",font=("Helvetica",21,"bold")).grid(row=0,sticky="w")
ttk.Label(frame,text="Close your DAW first. Choose what to install for this account.").grid(row=1,sticky="w",pady=(6,12))
rows=[]
def option(title,name,folder,enabled):
    row=2+2*len(rows)
    selected=tk.BooleanVar(value=enabled)
    path=tk.StringVar(value=str(folder))
    rows.append((selected,name,path))
    ttk.Checkbutton(frame,text=title,variable=selected).grid(row=row,sticky="w",pady=(10,3))
    ttk.Entry(frame,textvariable=path,width=58).grid(row=row+1,sticky="ew")
    def browse():
        new=filedialog.askdirectory()
        if new: path.set(new);selected.set(True)
    ttk.Button(frame,text="Browse…",command=browse).grid(row=row+1,column=1,padx=(8,0))
option("VST3 instrument","WaveConvert.vst3",plugins,True)
option("Standalone app","WaveConvert.exe" if win else "WaveConvert.app",apps,False)
if not win: option("Audio Unit for Logic Pro","WaveConvert.component",home/"Library/Audio/Plug-Ins/Components",False)
extra=2+2*len(rows)
tools=tk.BooleanVar()
stems=tk.BooleanVar()
for i,(title,var) in enumerate([("YouTube tools"+("   ·   Download" if win else "   ·   Install using Homebrew"),tools),("Stem separation   ·   Python 3.12 required, several GB"+("   ·   Choose CPU or NVIDIA in console" if win else "   ·   CPU"),stems)]):
    ttk.Checkbutton(frame,text=title,variable=var).grid(row=extra+i,columnspan=2,sticky="w",pady=(10,0))
status=tk.StringVar(value="Existing copies are saved with a .previous extension.")
ttk.Label(frame,textvariable=status,wraplength=415).grid(row=extra+2,sticky="w",pady=(20,0))
def start():
    items=[]
    for selected,name,path in rows:
        if selected.get():
            folder=Path(path.get()).expanduser()
            if not folder.is_absolute() or folder.name==name:
                status.set("Choose the parent folder for "+name);return
            items.append((name,folder))
    if not items and not tools.get() and not stems.get(): return
    action.configure(state="disabled")
    root.protocol("WM_DELETE_WINDOW",lambda:None)
    threading.Thread(target=worker,args=(items,tools.get(),stems.get())).start()
    root.after(100,poll)
def poll():
    while not events.empty():
        kind,msg=events.get()
        status.set(msg)
        if kind!="progress":
            root.protocol("WM_DELETE_WINDOW",root.destroy)
            if kind=="error":
                messagebox.showerror("Setup incomplete",msg+"\nAlready installed items remain in place. Retry only unfinished options.")
                action.configure(state="normal")
            else: action.configure(state="normal",text="Close",command=root.destroy)
            return
    root.after(100,poll)
action=ttk.Button(frame,text="Install",command=start)
action.grid(row=extra+2,column=1,pady=(20,0))
root.mainloop()
