"""Create mossformer2_se_48k.onnx, the network of the C++ core's denoise module (Background repair).

    python native/tools/export_denoise_model.py --out <folder>/mossformer2_se_48k.onnx
    python native/tools/export_denoise_model.py --out <file> --models <folder>

The interpreter that runs this needs torch, clearvoice and onnx to write the file, and onnxruntime to check
it. The app's GPU environment has the first two and onnxruntime; put a folder with the onnx package on
PYTHONPATH when it is not installed. Nothing here installs anything.

The network is MossFormer2_SE_48K from ClearVoice, with the official checkpoint ClearVoice downloads into
<models>/clearvoice/checkpoints. --models defaults to what the Python module uses: the environment variable
MODEL_DIR, then AFIX_MODELS, then openaudiofix.paths.default_models_dir(). Only the network is exported:
input "fbank", float32 [1, frames, 180] (60 log mel energies and their two deltas per 8 ms frame), output
"mask", float32 [1, frames, 961]. The features and the STFT around it are native/core/DenoiseFeatures.cpp.

After writing, the file is checked in a new process: ONNX Runtime on the CPU against torch on the CPU, on
random features of several lengths, one of them the length the export was traced with. A new process is
needed because torch.onnx.export leaves the torch module in the exporting process giving other answers.
The file's size and SHA-256 are printed at the end. Files are written to --out only, and by ClearVoice to
<models>/clearvoice when the checkpoint is not there yet.

The plug-in loads a model from its own folders only when it is the published file, PUBLISHED below: the
export of the release workflow, on Linux with the CPU build of torch. --published fails when this export
is another file, which is how a release notices that its tools have drifted. An export made elsewhere
computes the same network to within rounding but is rarely the same bytes. The plug-in still takes such a
file when AFIX_VOICE_MODEL names it.
"""
import argparse
import hashlib
import os
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
MODEL = "MossFormer2_SE_48K"
FEATURES, BINS = 180, 961
TRACE_FRAMES = 250
# Frames per check: the traced length, a short one, a 4 s decoding window and the 20 s one-pass limit.
CHECK_FRAMES = (TRACE_FRAMES, 61, 496, 2496)
# Largest difference of a mask value (they are between 0 and 1) between ONNX Runtime and torch on the CPU.
MASK_TOLERANCE = 2e-3
# The official checkpoint, https://huggingface.co/alibabasglab/MossFormer2_SE_48K. torch unpickles it, so it
# is checked against these SHA-256 values before anything loads it.
# The model the plug-in downloads and its installers carry: native/plugin/Model.cpp holds the same value.
PUBLISHED = "9687034cef336f12192a65e4ac8e37ac8820e2f683728e7107326a9680c7b080"
CHECKPOINT = {
    "last_best_checkpoint": "315744c841441f8831cb2f896e06102b4d864776bf272febaa30c639c903e1c0",
    "last_best_checkpoint.pt": "03692b9f773bbd6bb43b9c5a41f96b1e28affd66e13796b7bec66ad3d8b227c6",
}


def need(*names):
    """Import the packages or stop with a message that says what is missing."""
    import importlib
    missing = []
    for name in names:
        try:
            importlib.import_module(name)
        except Exception as e:
            missing.append(f"{name} ({type(e).__name__}: {e})")
    if missing:
        sys.exit("export_denoise_model: this interpreter cannot import " + ", ".join(missing) +
                 ".\nRun it with an interpreter that has torch, clearvoice, onnx and onnxruntime.")


def models_dir(given):
    if given:
        return Path(given).resolve()
    sys.path.insert(0, str(REPO))
    from openaudiofix.paths import default_models_dir
    return Path(os.environ.get("MODEL_DIR") or os.environ.get("AFIX_MODELS") or default_models_dir()).resolve()


def checkpoint(work):
    """Fetch the checkpoint as ClearVoice would, and refuse any file that is not the pinned one."""
    folder = work / "checkpoints" / MODEL
    if not folder.exists():
        from huggingface_hub import snapshot_download
        snapshot_download(repo_id=f"alibabasglab/{MODEL}", local_dir=str(folder))
    for name, expected in CHECKPOINT.items():
        digest = hashlib.sha256()
        try:
            with open(folder / name, "rb") as source:
                for block in iter(lambda: source.read(1 << 20), b""):
                    digest.update(block)
        except OSError as e:
            sys.exit(f"export_denoise_model: {folder / name} cannot be read ({e}). Remove {folder} and run again.")
        if digest.hexdigest() != expected:
            sys.exit(f"export_denoise_model: {folder / name} is not the official {MODEL} checkpoint "
                     f"(SHA-256 {digest.hexdigest()}). It was not loaded. Remove {folder} and run again.")


def network(models):
    """ClearVoice's torch network on the CPU, in eval mode, returning the mask only."""
    import torch
    from clearvoice import ClearVoice
    work = models / "clearvoice"
    work.mkdir(parents=True, exist_ok=True)
    checkpoint(work)
    cwd = os.getcwd()
    os.chdir(work)  # ClearVoice looks for checkpoints/ in the working directory
    try:
        voice = ClearVoice(task="speech_enhancement", model_names=[MODEL])
    finally:
        os.chdir(cwd)
    net = voice.models[0].model.eval().cpu()

    class Mask(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.net = net

        def forward(self, fbank):
            return self.net(fbank)[-1]  # the decoder uses the last output only

    return Mask().eval()


def features(frames, seed):
    """Random input with the level of real features: log mel energies around 16, deltas around 0."""
    import torch
    g = torch.Generator().manual_seed(seed)
    x = torch.randn(1, frames, FEATURES, generator=g)
    x[:, :, :60] = 16 + 3 * x[:, :, :60]
    return x


def export(out, models):
    import torch
    need("onnx")
    mask = network(models)
    out.parent.mkdir(parents=True, exist_ok=True)
    with torch.no_grad():
        torch.onnx.export(mask, (features(TRACE_FRAMES, 0),), str(out), input_names=["fbank"], output_names=["mask"],
                          opset_version=17, dynamic_axes={"fbank": {1: "frames"}, "mask": {1: "frames"}},
                          do_constant_folding=True)


def verify(out, models):
    import numpy as np
    import onnxruntime
    import torch
    mask = network(models)
    session = onnxruntime.InferenceSession(str(out), providers=["CPUExecutionProvider"])
    (inp,), (res,) = session.get_inputs(), session.get_outputs()
    if inp.name != "fbank" or inp.shape[2] != FEATURES or res.name != "mask":
        sys.exit(f"export_denoise_model: {out} has input {inp.name} {inp.shape} and output {res.name} {res.shape}")
    worst = 0.0
    for frames in CHECK_FRAMES:
        x = features(frames, frames)
        with torch.no_grad():
            expected = mask(x).numpy()
        actual = session.run(None, {"fbank": x.numpy()})[0]
        if actual.shape != (1, frames, BINS) or expected.shape != actual.shape:
            sys.exit(f"export_denoise_model: {frames} frames gave the shape {actual.shape}, torch {expected.shape}")
        error = float(np.max(np.abs(actual - expected)))
        worst = max(worst, error)
        print(f"  {frames:5d} frames: max mask difference {error:.3e}", flush=True)
    if worst > MASK_TOLERANCE:
        sys.exit(f"export_denoise_model: ONNX Runtime and torch differ by {worst:.3e}, more than {MASK_TOLERANCE}")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", required=True, help="the ONNX file to write")
    parser.add_argument("--models", help="where ClearVoice keeps its checkpoints (<models>/clearvoice)")
    parser.add_argument("--verify-only", action="store_true", help="check an existing --out and write nothing")
    parser.add_argument("--published", action="store_true", help="fail unless the export is the published model")
    args = parser.parse_args()
    out = Path(args.out).resolve()
    os.environ["CUDA_VISIBLE_DEVICES"] = ""  # both sides of the check run on the CPU
    need("torch", "clearvoice")
    models = models_dir(args.models)

    if args.verify_only:
        need("onnxruntime")
        if not out.is_file():
            sys.exit(f"export_denoise_model: {out} does not exist")
        verify(out, models)
        return
    need("onnx", "onnxruntime")
    print(f"exporting {MODEL} from {models / 'clearvoice'} to {out}", flush=True)
    export(out, models)
    print("checking the file in a new process", flush=True)
    done = subprocess.run([sys.executable, str(Path(__file__).resolve()), "--out", str(out), "--models", str(models),
                           "--verify-only"])
    if done.returncode != 0:
        sys.exit("export_denoise_model: the exported file failed its check")
    digest = hashlib.sha256()
    with open(out, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    same = digest.hexdigest() == PUBLISHED
    print(f"{out}\n  size    {out.stat().st_size} bytes\n  sha256  {digest.hexdigest()}\n"
          f"  {'the published model' if same else 'not the published model: use it through AFIX_VOICE_MODEL'}")
    if args.published and not same:
        sys.exit(f"export_denoise_model: expected the published model, SHA-256 {PUBLISHED}")


if __name__ == "__main__":
    main()
