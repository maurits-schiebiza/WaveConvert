"""WaveConvert graphical installer. The binary payload is provided by package.py."""
import math
import os
import queue
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
from pathlib import Path
import tkinter as tk
from tkinter import ttk, filedialog

WIN = sys.platform == "win32"
HOME_DIR = Path.home()
BASE = Path(__file__).resolve().parent
DATA = (Path(os.environ["APPDATA"]) if WIN else HOME_DIR / "Library") / "WaveConvert"
PLUGINS = (Path(os.environ["LOCALAPPDATA"]) / "Programs/Common/VST3" if WIN else
           HOME_DIR / "Library/Audio/Plug-Ins/VST3")
APPS = (Path(os.environ["LOCALAPPDATA"]) / "Programs/WaveConvert" if WIN else
        HOME_DIR / "Applications")
BG, PANEL, FIELD, LINE = "#101010", "#191919", "#121212", "#333333"
TEXT, MUTED, WHITE, INK = "#f4f4f4", "#a0a0a0", "#f7f7f7", "#101010"
FONT = "Segoe UI" if WIN else "Helvetica Neue"
EVENTS = queue.Queue()
LOG = DATA / "setup.log"


def report(stage, fraction, detail):
    EVENTS.put(("progress", (stage, max(0.0, min(1.0, fraction)), detail)))


def log(line):
    with LOG.open("a", encoding="utf-8") as file:
        file.write(str(line) + "\n")


def run_logged(args, stage, cwd=None):
    """Keep long optional downloads in the installer and record their messages."""
    log("Running " + str(args[0]))
    options = dict(cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                   stderr=subprocess.STDOUT, text=True, errors="replace", bufsize=1)
    if WIN:
        options["creationflags"] = subprocess.CREATE_NO_WINDOW
    with subprocess.Popen([str(a) for a in args], **options) as proc:
        fraction = 0.0
        for line in proc.stdout:
            line = line.strip()
            if line:
                log(line)
                if line.startswith("WC_PROGRESS "):
                    parts = line.split(" ", 2)
                    try:
                        fraction = min(.99, max(fraction, int(parts[1])/100))
                        line = parts[2] if len(parts) > 2 else "Working…"
                    except ValueError:
                        pass
                report(stage, fraction, line[-160:])
        code = proc.wait()
    if code:
        raise RuntimeError(f"Dependency setup exited with code {code}. See setup.log for details.")


def extract_selected(destination, names, stage):
    with tarfile.open(BASE / "release.tar.gz", "r:gz") as archive:
        members = [m for m in archive.getmembers() if m.name.split("/")[0] in names]
        total = sum(m.size for m in members if m.isfile()) or 1
        copied = 0

        def track(member, path):
            nonlocal copied
            # This callback is called before each entry is extracted.
            report(stage, copied / total, "Unpacking " + Path(member.name).name)
            copied += member.size if member.isfile() else 0
            return tarfile.data_filter(member, path)

        archive.extractall(destination, members=members, filter=track)
    report(stage, 1, "Application files ready")


def install_item(src, folder, stage):
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / src.name
    if target.is_symlink():
        raise RuntimeError("Choose a destination without symbolic links.")
    with tempfile.TemporaryDirectory(dir=folder) as temp:
        new = Path(temp) / src.name
        if not WIN and src.is_dir():
            report(stage, 0, "Copying " + src.name)
            subprocess.run(["ditto", src, new], check=True)
        else:
            files = [p for p in src.rglob("*") if p.is_file() and not p.is_symlink()] if src.is_dir() else [src]
            total = sum(p.stat().st_size for p in files) or 1
            copied = 0

            def copy_progress(source, destination):
                nonlocal copied
                source = Path(source)
                result = shutil.copy2(source, destination)
                copied += source.stat().st_size
                report(stage, copied / total * .95, "Copying " + source.name)
                return result

            if src.is_dir():
                shutil.copytree(src, new, symlinks=True, copy_function=copy_progress)
            else:
                copy_progress(src, new)
        backup = folder / (src.name + ".previous")
        if target.exists():
            index = 1
            while backup.exists():
                index += 1
                backup = folder / (src.name + ".previous" + str(index))
            target.rename(backup)
        try:
            new.rename(target)
        except Exception:
            if backup.exists():
                backup.rename(target)
            raise
    report(stage, 1, src.name + " installed")


def install_tools(stage):
    if WIN:
        run_logged(["cmd.exe", "/d", "/c", "Tools.cmd"], stage, BASE)
    else:
        folder = DATA / "tools"
        prefixes = ("/opt/homebrew/bin", "/usr/local/bin")
        brew = next((Path(p) / "brew" for p in prefixes if (Path(p) / "brew").exists()), None)
        if brew:
            run_logged([brew, "install", "deno", "yt-dlp", "ffmpeg"], stage)
        for tool in ("deno", "yt-dlp", "ffmpeg"):
            source = next((Path(p) / tool for p in prefixes if (Path(p) / tool).exists()), None)
            if not source:
                raise RuntimeError("Install Homebrew and retry YouTube tools.")
            folder.mkdir(exist_ok=True)
            link = folder / tool
            if link.is_symlink():
                link.unlink()
            if not link.exists():
                link.symlink_to(source)


def install_stems(stage, device):
    if WIN:
        run_logged(["cmd.exe", "/d", "/c", "Setup-Stems.cmd", device], stage, BASE)
    else:
        py = next((Path(prefix) / ("python3." + v)
                   for v in ("12", "11")
                   for prefix in ("/opt/homebrew/bin", "/usr/local/bin",
                                  "/Library/Frameworks/Python.framework/Versions/3." + v + "/bin")
                   if (Path(prefix) / ("python3." + v)).exists()), None)
        if not py:
            raise RuntimeError("Install Python 3.12 from python.org and retry stem separation.")
        d = DATA / "stems"
        d.mkdir(exist_ok=True)
        run_logged([py, "-m", "venv", d / "env"], stage)
        python = d / "env/bin/python3"
        run_logged([python, "-m", "pip", "install", "torch==2.6.0", "torchaudio==2.6.0",
                    "numpy<2", "soundfile", "demucs==4.0.1"], stage)
        shutil.copy2(BASE / "separate.py", d)
        (d / "device.txt").write_text("cpu")
        run_logged([python, d / "separate.py", d, "setup"], stage)


def worker(items, tools, stems, device):
    try:
        DATA.mkdir(parents=True, exist_ok=True)
        LOG.write_text("WaveConvert Setup\n", encoding="utf-8")
        stage = 0
        with tempfile.TemporaryDirectory() as temp:
            payload = Path(temp)
            if items:
                extract_selected(payload, {name for _, name, _ in items}, stage)
                stage += 1
                for _, name, folder in items:
                    report(stage, 0, "Installing " + name)
                    log("Installing " + name + " in " + str(folder))
                    install_item(payload / name, folder, stage)
                    stage += 1
            if tools:
                report(stage, 0, "Downloading audio tools…")
                install_tools(stage)
                report(stage, 1, "YouTube tools installed")
                stage += 1
            if stems:
                report(stage, 0, "Installing separation dependencies and models…")
                install_stems(stage, device)
                report(stage, 1, "Stem separation installed")
        EVENTS.put(("done", None))
    except Exception as exc:
        try:
            log(str(exc))
        except OSError:
            pass
        EVENTS.put(("error", str(exc)))


class Installer:
    def __init__(self):
        self.root = tk.Tk()
        self.root.title("WaveConvert Setup")
        self.root.configure(bg=BG)
        self.root.minsize(630, 640)
        self.root.geometry("740x760" if not WIN else "740x710")
        self.root.option_add("*Font", (FONT, 10))
        self.configure_styles()
        self.rows = []
        self.tools = tk.BooleanVar(value=False)
        self.stems = tk.BooleanVar(value=False)
        self.device = tk.StringVar(value="C")
        self.busy = False
        self.progress = 0.0
        self.detail = tk.StringVar()
        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.header()
        self.body = tk.Frame(self.root, bg=BG)
        self.body.pack(fill="both", expand=True, padx=30)
        self.footer = tk.Frame(self.root, bg=BG)
        self.footer.pack(fill="x", side="bottom", padx=30, pady=(16, 24))
        self.config_page()

    def configure_styles(self):
        s = ttk.Style(self.root)
        s.theme_use("clam")
        s.configure(".", font=(FONT, 10), background=BG, foreground=TEXT,
                    bordercolor=LINE, lightcolor=PANEL, darkcolor=PANEL,
                    focuscolor=WHITE)
        s.configure("Primary.TButton", background=WHITE, foreground=INK, padding=(22, 12),
                    relief="flat", borderwidth=0, font=(FONT, 11, "bold"))
        s.map("Primary.TButton", background=[("disabled", LINE), ("active", "#d9d9d9")],
              foreground=[("disabled", MUTED)])
        s.configure("Quiet.TButton", background=PANEL, foreground=TEXT, padding=(12, 8),
                    relief="flat", borderwidth=0)
        s.map("Quiet.TButton", background=[("active", "#303030")])
        s.configure("Path.TEntry", fieldbackground=FIELD, foreground=TEXT,
                    bordercolor=LINE, insertcolor=TEXT, padding=(10, 7), relief="flat")
        s.map("Path.TEntry", bordercolor=[("focus", "#a0a0a0")])
        s.configure("Dark.Vertical.TScrollbar", background="#444444", troughcolor=BG,
                    arrowcolor=MUTED, bordercolor=BG, lightcolor=BG, darkcolor=BG,
                    gripcount=0, width=8)

    def label(self, parent, text="", size=10, color=TEXT, bold=False, bg=BG, **kw):
        return tk.Label(parent, text=text, fg=color, bg=bg, font=(FONT, size, "bold" if bold else "normal"),
                        anchor="w", justify="left", **kw)

    def header(self):
        h = tk.Frame(self.root, bg=BG)
        h.pack(fill="x", padx=30, pady=(24, 20))
        mark = tk.Canvas(h, bg=BG, width=34, height=34, highlightthickness=0)
        mark.pack(side="left", padx=(0, 10))
        for i, size in enumerate((10, 20, 32, 23, 12)):
            x = 5 + i * 6
            mark.create_line(x, 17-size/2, x, 17+size/2, fill=WHITE, width=3, capstyle="round")
        self.label(h, "WaveConvert", 17, bold=True).pack(side="left")
        self.label(h, "SETUP", 9, MUTED, bold=True).pack(side="right")
        tk.Frame(self.root, bg=LINE, height=1).pack(fill="x", padx=30, pady=(0, 18))

    def clear(self):
        for frame in (self.body, self.footer):
            for widget in frame.winfo_children():
                widget.destroy()

    def section(self, parent, name):
        self.label(parent, name, 10, MUTED, True).pack(fill="x", pady=(16, 7))

    def toggle(self, parent, var, title, description=None, callback=None):
        row = tk.Frame(parent, bg=PANEL)
        row.pack(fill="x", padx=14, pady=10)
        check = tk.Canvas(row, width=24, height=24, bg=PANEL, highlightthickness=1,
                          highlightbackground=PANEL, highlightcolor=MUTED, takefocus=True, cursor="hand2")
        check.pack(side="left", padx=(0, 12))
        labels = tk.Frame(row, bg=PANEL)
        labels.pack(side="left", fill="x", expand=True)
        name = self.label(labels, title, 11, bold=True, bg=PANEL)
        name.pack(fill="x")
        targets = [check, row, labels, name]
        if description:
            desc = self.label(labels, description, 10, MUTED, bg=PANEL)
            desc.pack(fill="x", pady=(2, 0))
            targets.append(desc)

        def paint(*_):
            if not check.winfo_exists():
                return
            check.delete("all")
            active = var.get()
            check.create_rectangle(3, 3, 21, 21, outline=WHITE if active else "#777777",
                                   width=1, fill=WHITE if active else PANEL)
            if active:
                check.create_line(7, 12, 10, 15, 17, 8, fill=INK, width=2, capstyle="round", joinstyle="round")

        def flip(_=None):
            var.set(not var.get())
            paint()
            if callback:
                callback()

        for target in targets:
            target.bind("<Button-1>", flip)
        check.bind("<space>", flip)
        check.bind("<Return>", flip)
        var.trace_add("write", paint)
        paint()
        return row

    def option(self, parent, title, subtitle, name, folder, enabled):
        previous = next((row for row in self.rows if row[1] == name), None)
        selected = previous[2] if previous else tk.BooleanVar(value=enabled)
        path = previous[3] if previous else tk.StringVar(value=str(folder))
        card = tk.Frame(parent, bg=PANEL, highlightbackground=LINE, highlightthickness=1)
        card.pack(fill="x", pady=(0, 6))
        self.toggle(card, selected, title, subtitle)
        controls = tk.Frame(card, bg=PANEL)
        path_entry = ttk.Entry(controls, textvariable=path, style="Path.TEntry")
        path_entry.pack(side="left", fill="x", expand=True)
        def browse():
            choice = filedialog.askdirectory(parent=self.root, initialdir=path.get())
            if choice:
                path.set(choice)
                selected.set(True)
        ttk.Button(controls, text="Browse", style="Quiet.TButton", command=browse).pack(side="right", padx=(8, 0))
        def refresh(*_):
            if not controls.winfo_exists():
                return
            if selected.get():
                controls.pack(fill="x", padx=(50, 14), pady=(0, 12))
            else:
                controls.pack_forget()
        selected.trace_add("write", refresh)
        refresh()
        return (title, name, selected, path)

    def config_page(self):
        self.clear()
        self.label(self.body, "Install WaveConvert", 26, bold=True).pack(fill="x")
        self.label(self.body, "Choose your plugin formats and audio tools.", 11, MUTED).pack(fill="x", pady=(4, 10))
        scroll = tk.Frame(self.body, bg=BG)
        scroll.pack(fill="both", expand=True)
        canvas = tk.Canvas(scroll, bg=BG, highlightthickness=0)
        scrollbar = ttk.Scrollbar(scroll, orient="vertical", command=canvas.yview, style="Dark.Vertical.TScrollbar")
        canvas.configure(yscrollcommand=scrollbar.set)
        scrollbar.pack(side="right", fill="y")
        canvas.pack(side="left", fill="both", expand=True)
        opts = tk.Frame(canvas, bg=BG)
        window = canvas.create_window((0, 0), window=opts, anchor="nw")
        opts.bind("<Configure>", lambda _: canvas.configure(scrollregion=canvas.bbox("all")))
        canvas.bind("<Configure>", lambda e: canvas.itemconfigure(window, width=e.width-6))
        def wheel(e):
            if canvas.winfo_exists():
                canvas.yview_scroll(-1 if e.delta > 0 else 1, "units")
        self.root.bind("<MouseWheel>", wheel)
        self.section(opts, "COMPONENTS")
        rows = [self.option(opts, "VST3 plugin", "FL Studio, Ableton Live and other DAWs",
                            "WaveConvert.vst3", PLUGINS, True),
                self.option(opts, "Standalone", "Open WaveConvert without a DAW",
                            "WaveConvert.exe" if WIN else "WaveConvert.app", APPS, False)]
        if not WIN:
            rows.append(self.option(opts, "Audio Unit", "Logic Pro and other AU hosts",
                                    "WaveConvert.component", HOME_DIR/"Library/Audio/Plug-Ins/Components", False))
        self.rows = rows
        self.section(opts, "OPTIONAL AUDIO TOOLS")
        card = tk.Frame(opts, bg=PANEL, highlightbackground=LINE, highlightthickness=1)
        card.pack(fill="x", pady=(0, 6))
        self.toggle(card, self.tools, "YouTube import", "Downloads yt-dlp, Deno and FFmpeg" if WIN else "Uses Homebrew to install audio tools")
        tk.Frame(card, bg=LINE, height=1).pack(fill="x", padx=14)
        self.toggle(card, self.stems, "Stem separation", "Python 3.12 required · model download of several GB")
        device_row = tk.Frame(card, bg=PANEL)
        if WIN:
            self.label(device_row, "PROCESSOR", 9, MUTED, True, PANEL).pack(side="left", padx=(0, 8))
            for value, name in (("C", "CPU"), ("N", "NVIDIA CUDA")):
                button = ttk.Button(device_row, text=name, style="Quiet.TButton",
                                    command=lambda value=value: self.device.set(value))
                button.pack(side="left", padx=(0, 4))
                # Visually distinguish the selected accelerator.
                style = "Device" + value + ".TButton"
                ttk.Style(self.root).configure(style, padding=(12, 7), relief="flat", borderwidth=0)
                button.configure(style=style)
                def refresh(*_, value=value, style=style, button=button):
                    if button.winfo_exists():
                        selected = self.device.get() == value
                        ttk.Style(self.root).configure(style, background=WHITE if selected else FIELD,
                                                       foreground=INK if selected else TEXT)
                self.device.trace_add("write", refresh)
                refresh()
            def device_visibility(*_):
                if not device_row.winfo_exists():
                    return
                if self.stems.get():
                    device_row.pack(fill="x", padx=(50, 14), pady=(0, 12))
                else:
                    device_row.pack_forget()
            self.stems.trace_add("write", device_visibility)
            device_visibility()
        self.detail.set("Close your DAW before installing.")
        self.label(self.footer, textvariable=self.detail, color=MUTED, size=10,
                   wraplength=440).pack(side="left", fill="x", expand=True)
        ttk.Button(self.footer, text="Install", style="Primary.TButton",
                   command=self.start).pack(side="right")

    def start(self):
        items = []
        for title, name, selected, path in self.rows:
            if selected.get():
                folder = Path(path.get()).expanduser()
                if not folder.is_absolute() or folder.name.lower() == name.lower():
                    self.detail.set("Choose a valid parent folder for " + title)
                    return
                items.append((title, name, folder))
        if not items and not self.tools.get() and not self.stems.get():
            self.detail.set("Select at least one component.")
            return
        self.tasks = (["Prepare application files"] + [title for title, _, _ in items] if items else [])
        if self.tools.get():
            self.tasks.append("YouTube tools")
        if self.stems.get():
            self.tasks.append("Stem separation")
        self.busy = True
        self.progress = 0.0
        self.progress_page()
        threading.Thread(target=worker,
                         args=(items, self.tools.get(), self.stems.get(), self.device.get()),
                         daemon=False).start()
        self.root.after(80, self.poll)

    def progress_page(self):
        self.clear()
        self.root.unbind("<MouseWheel>")
        self.label(self.body, "Installing WaveConvert", 26, bold=True).pack(fill="x")
        self.label(self.body, "You can leave this window open while setup completes.", 11, MUTED).pack(fill="x", pady=(4, 26))
        p = tk.Frame(self.body, bg=BG)
        p.pack(fill="x")
        self.stage_title = self.label(p, "Preparing…", 13, bold=True)
        self.stage_title.pack(side="left")
        self.percent = self.label(p, "0%", 24, bold=True)
        self.percent.pack(side="right")
        self.bar = tk.Canvas(self.body, height=10, bg=BG, highlightthickness=0)
        self.bar.pack(fill="x", pady=(12, 12))
        self.bar.bind("<Configure>", lambda _: self.draw_progress())
        self.detail.set("Checking selected components…")
        self.label(self.body, textvariable=self.detail, color=MUTED, size=10, wraplength=650).pack(fill="x")
        self.section(self.body, "INSTALLATION")
        card = tk.Frame(self.body, bg=PANEL, highlightbackground=LINE, highlightthickness=1)
        card.pack(fill="x")
        self.task_labels = []
        for i, name in enumerate(self.tasks):
            row = tk.Frame(card, bg=PANEL)
            row.pack(fill="x", padx=16, pady=12)
            self.label(row, name, 11, bg=PANEL).pack(side="left")
            state = self.label(row, "Waiting", 10, MUTED, bg=PANEL)
            state.pack(side="right")
            self.task_labels.append(state)
            if i != len(self.tasks) - 1:
                tk.Frame(card, height=1, bg=LINE).pack(fill="x", padx=16)
        self.label(self.footer, "Progress is based on installation steps. Downloads may take longer.",
                   color=MUTED, size=10, wraplength=440).pack(side="left", fill="x", expand=True)
        ttk.Button(self.footer, text="View log", style="Quiet.TButton",
                   command=self.open_log).pack(side="right")

    def draw_progress(self):
        width = self.bar.winfo_width()
        self.bar.delete("all")
        self.bar.create_rectangle(0, 2, width, 8, fill=LINE, outline="")
        if self.progress > 0:
            self.bar.create_rectangle(0, 2, width*self.progress/100, 8, fill=WHITE, outline="")

    def update_progress(self, stage, fraction, detail):
        self.progress = max(self.progress, min(99, 100*(stage+fraction)/len(self.tasks)))
        self.percent.configure(text=f"{math.floor(self.progress)}%")
        self.stage_title.configure(text=self.tasks[stage])
        self.detail.set(detail)
        self.draw_progress()
        for i, label in enumerate(self.task_labels):
            done = i < stage or (i == stage and fraction >= 1)
            label.configure(text="Done" if done else "Working…" if i == stage else "Waiting",
                            fg=TEXT if i <= stage else MUTED)

    def poll(self):
        while not EVENTS.empty():
            kind, value = EVENTS.get()
            if kind == "progress":
                self.update_progress(*value)
            elif kind in ("done", "error"):
                self.busy = False
                self.result_page(value if kind == "error" else None)
                return
        self.root.after(80, self.poll)

    def result_page(self, error):
        self.clear()
        self.label(self.body, "Installation complete" if not error else "Installation paused", 26, bold=True).pack(fill="x")
        message = ("WaveConvert is ready. Open your DAW and scan your plugin folders."
                   if not error else error + "\n\nCompleted components are kept. Retry the unfinished options.")
        self.label(self.body, message, 12, MUTED, wraplength=650).pack(fill="x", pady=(12, 26))
        if not error:
            badge = tk.Frame(self.body, bg=PANEL, highlightbackground=LINE, highlightthickness=1)
            badge.pack(fill="x")
            self.label(badge, "100%  ·  Installed", 16, bold=True, bg=PANEL).pack(padx=18, pady=18, anchor="w")
        ttk.Button(self.footer, text="View log", style="Quiet.TButton", command=self.open_log).pack(side="left")
        ttk.Button(self.footer, text="Back to setup" if error else "Done", style="Primary.TButton",
                   command=self.config_page if error else self.root.destroy).pack(side="right")

    def open_log(self):
        if not LOG.exists():
            return
        if WIN:
            os.startfile(str(LOG))
        else:
            subprocess.Popen(["open", "-t", str(LOG)])

    def close(self):
        if not self.busy:
            self.root.destroy()

    def run(self):
        self.root.mainloop()


if __name__ == "__main__":
    Installer().run()
