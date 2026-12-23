"""WaveConvert local separation worker. Only model weights require network access."""
import sys
import traceback
from pathlib import Path

root = Path(sys.argv[1])
with (root / "worker.log").open("w", encoding="utf-8") as log:
    sys.stdout = sys.stderr = log
    try:
        import numpy as np
        import torch
        import soundfile as sf
        from torchaudio.functional import resample
        from demucs.pretrained import get_model
        from demucs.apply import apply_model

        def status(message):
            print(message, flush=True)
            try:
                (root / "progress.txt").write_text(message, encoding="utf-8")
            except OSError:
                pass

        setup = len(sys.argv)>2 and sys.argv[2]=="setup"
        quality = 2 if setup or len(sys.argv)<3 else int(sys.argv[2])
        shifts,overlap = [(1,.25),(2,.5),(4,.5)][quality]
        status("Loading fine-tuned model")
        model = get_model("htdemucs_ft").eval()
        if setup:
            sys.exit(0)
        device = "cuda" if torch.cuda.is_available() else "cpu"
        preference=Path(__file__).with_name("device.txt")
        if preference.exists():
            requested=preference.read_text().strip()
            if requested=="cpu":
                device="cpu"
            elif requested=="cu124" and device!="cuda":
                raise RuntimeError("NVIDIA selected but CUDA is unavailable. Re-run Setup-Stems.cmd.")
        torch.set_num_threads(max(1, min(6,torch.get_num_threads()//2)))
        data, sr = sf.read(root / "mix.wav", dtype="float32", always_2d=True)
        length = len(data)
        audio = torch.from_numpy(data.T.copy())
        if audio.shape[0]==1:
            audio = audio.repeat(2,1)
        if sr!=model.samplerate:
            audio=resample(audio,sr,model.samplerate,lowpass_filter_width=64)
        ref = audio.mean(0)
        scale = ref.std(unbiased=False).clamp_min(1e-6)
        # Demucs 4.0.1 wraps each model/shift's chunk iterator with tqdm.
        # Report after each chunk has been consumed, including GPU transfer.
        import importlib
        from types import SimpleNamespace
        passes = len(model.models) * shifts
        completed = 0
        def report(items, **kwargs):
            global completed
            for index, item in enumerate(items, 1):
                yield item
                fraction = (completed + index / len(items)) / passes
                status(f"{int(100*fraction)}|{device.upper()}   /   Pass {completed+1} of {passes}   /   Chunk {index} of {len(items)}")
            completed += 1
        importlib.import_module("demucs.apply").tqdm = SimpleNamespace(tqdm=report)
        status("0|Separating on "+device.upper())
        with torch.inference_mode():
            tracks = apply_model(model, ((audio-ref.mean())/scale)[None], device=device,
                                 split=True, shifts=shifts, overlap=overlap, progress=True)[0]
            tracks = tracks.cpu()*scale + ref.mean()
        status("Preparing stems")
        for name,track in zip(model.sources,tracks):
            status("Writing "+name)
            if sr!=model.samplerate:
                track=resample(track,model.samplerate,sr,lowpass_filter_width=64)
            out=track[:,:length].T.contiguous().numpy()
            if len(out)<length:
                out=np.pad(out,((0,length-len(out)),(0,0)))
            if not np.isfinite(out).all():
                raise RuntimeError("Invalid stem data")
            sf.write(root/(name+".wav"),out,sr,subtype="FLOAT")
        status("Done")
    except Exception:
        traceback.print_exc()
        sys.exit(1)
