"""The Python reference for chains that contain the denoise module, as a small server.

tests/parity/test_denoise_parity.py starts this file with the interpreter in AFIX_DENOISE_PYTHON, which
needs torch and clearvoice: the test interpreter does not have them. The model is loaded once. Each line on
stdin is one job in JSON, each line on stdout its answer:

    {"in": "in.f64", "out": ["a.f64", "b.f64"], "sr": 48000, "channels": 1, "modules": ["denoise"],
     "params": {}, "dither": false, "chunk": null, "network": null}
    -> {"ok": true, "fixes": [...]}        or        {"ok": false, "error": "AssertionError: ..."}

Audio is interleaved little-endian float64 without a header. One result is written per name in "out": the
reference draws new dither noise each time, so two runs differ unless "dither" is false.

Nothing in clearvoice or openaudiofix is edited. These things are patched in this process only:
  - torchaudio.compliance.kaldi.fbank gets dither=0 while a job asks for no dither;
  - denoise.available_memory returns None, so the part length does not depend on this machine's free memory;
  - denoise.CHUNK_S is the job's "chunk" when it gives one, so a short recording can be cut into parts;
  - while a job names an ONNX file in "network", ClearVoice's torch network is swapped for that file run by
    ONNX Runtime on the CPU (this interpreter then needs onnxruntime too). Everything around the network
    stays ClearVoice's, so the C++ engine can be compared without the two networks' rounding in the way.

--device cpu keeps torch off the GPU.
"""
import argparse
import json
import os
import sys
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--device", default="", help="cpu: hide the GPU from torch")
    args = parser.parse_args()

    # The protocol keeps the real stdout. Everything that prints (ClearVoice does) goes to stderr.
    answers = os.fdopen(os.dup(1), "w", encoding="utf-8")
    os.dup2(2, 1)
    sys.stdout = sys.stderr

    if args.device == "cpu":
        os.environ["CUDA_VISIBLE_DEVICES"] = ""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    import numpy as np
    import torch
    import torchaudio

    if args.device == "cpu":
        torch.cuda.is_available = lambda: False
        torch.backends.mps.is_available = lambda: False

    from openaudiofix import chain
    from openaudiofix.modules import denoise

    state = {"dither": True}
    kaldi_fbank = torchaudio.compliance.kaldi.fbank

    def fbank(*a, **kw):
        if not state["dither"]:
            kw["dither"] = 0.0
        return kaldi_fbank(*a, **kw)

    torchaudio.compliance.kaldi.fbank = fbank
    denoise.available_memory = lambda: None
    chunk_s = denoise.CHUNK_S

    def device():
        backend = chain.modules.get("denoise").backend()
        return str(next(backend.cv.models[0].model.parameters()).device)

    sessions = {}

    def network(path):
        """ClearVoice calls model(features)[-1] for the mask. This gives it ONNX Runtime's."""
        if path not in sessions:
            import onnxruntime
            sessions[path] = onnxruntime.InferenceSession(path, providers=["CPUExecutionProvider"])
        session = sessions[path]
        name = session.get_inputs()[0].name
        return lambda features: [torch.from_numpy(session.run(None, {name: features.cpu().numpy()})[0])]

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        job = json.loads(line)
        try:
            if job.get("hello"):
                answer = dict(ok=True, device=device(), torch=torch.__version__)
            else:
                audio = np.fromfile(job["in"], dtype="<f8").reshape(-1, job["channels"])
                state["dither"] = bool(job["dither"])
                denoise.CHUNK_S = float(job["chunk"]) if job.get("chunk") else chunk_s
                fixes = None
                speech_model = chain.modules.get("denoise").backend().cv.models[0]
                torch_network = speech_model.model
                if job.get("network"):
                    speech_model.model = network(job["network"])
                try:
                    for path in job["out"]:
                        stages = chain.run_chain(audio, job["sr"], job["modules"], job.get("params") or {})
                        np.ascontiguousarray(stages[-1].audio, dtype="<f8").reshape(audio.shape).tofile(path)
                        fixes = [dict(module=s.module, start=int(f.start), end=int(f.end), channel=int(f.channel),
                                      kind=f.kind) for s in stages for f in s.fixes]
                finally:
                    speech_model.model = torch_network
                answer = dict(ok=True, fixes=fixes)
        except Exception as e:  # the test decides what a failure means
            answer = dict(ok=False, error=f"{type(e).__name__}: {e}")
        answers.write(json.dumps(answer) + "\n")
        answers.flush()


if __name__ == "__main__":
    main()
