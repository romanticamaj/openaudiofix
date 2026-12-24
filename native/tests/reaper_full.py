"""Check full repair in REAPER: capture while it plays, repair with the installed model, render, compare.

--prepare writes a public test input and a Lua script into a new folder. Start REAPER with that script in a
test profile that can find the installed VST3. The script plays the input once with the track fader down,
waits for the repair, renders the project and writes flow.log. --verify then runs the core engine on the
range the plug-in captured and compares it with the render, sample by sample.

Never starts a DAW, installs an effect or changes a configuration. Run from the repository root.
"""
import argparse
import os
import struct
import sys
from pathlib import Path

import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tests.parity import corpus  # noqa: E402
from tests.parity.test_plugin_parity import STEP  # noqa: E402

MAGIC = 8  # bytes before the version field of a take file

LUA = r'''local dir = [[@DIR@]]
local log = io.open(dir .. "/flow.log", "w")
local function say(s) log:write(os.date("%H:%M:%S ") .. s .. "\n"); log:flush() end
local function done(s) say("RESULT " .. s); log:close() end
say("reaper " .. reaper.GetAppVersion())
reaper.GetSetProjectInfo(0, "PROJECT_SRATE", 48000, true)
reaper.GetSetProjectInfo(0, "PROJECT_SRATE_USE", 1, true)
reaper.InsertTrackAtIndex(0, true)
local track = reaper.GetTrack(0, 0)
reaper.SetOnlyTrackSelected(track)
reaper.SetEditCurPos(0, false, false)
reaper.InsertMedia(dir .. "/input.wav", 0)
local length = reaper.GetProjectLength(0)
local fx = reaper.TrackFX_AddByName(track, "OpenAudioFix Voice", false, -1)
if fx < 0 then return done("REAPER did not find the plug-in") end
local _, name = reaper.TrackFX_GetFXName(track, fx, "")
say("fx " .. name)
local index = {}
for i = 0, reaper.TrackFX_GetNumParams(track, fx) - 1 do
  local _, n = reaper.TrackFX_GetParamName(track, fx, i, "")
  index[n] = i
end
local function set(n, v) assert(index[n], n); reaper.TrackFX_SetParamNormalized(track, fx, index[n], v) end
local function shown(n) local _, s = reaper.TrackFX_GetFormattedParamValue(track, fx, index[n], ""); return s end
set("Full repair", 1)
set("Full background repair", 1)
-- Silent while capturing: the plug-in sits before the fader.
reaper.SetMediaTrackInfo_Value(track, "D_VOL", 0)
local stage, since, last = "settle", reaper.time_precise(), ""
local function step()
  local now = reaper.time_precise()
  local status = shown("Repair status")
  if status ~= last then say("status " .. status); last = status end
  if stage == "settle" and now - since > 3 then
    set("Capture", 1); stage = "armed"; since = now
  elseif stage == "armed" and now - since > 1.5 then
    if status ~= "Waiting for playback" then return done("after Capture the status was " .. status) end
    reaper.SetEditCurPos(0, false, false); reaper.OnPlayButton(); stage = "playing"; since = now
  elseif stage == "playing" then
    if reaper.GetPlayPosition() >= length - 0.02 or reaper.GetPlayState() == 0 or now - since > length + 20 then
      reaper.OnStopButton(); stage = "repairing"; since = now
    end
  elseif stage == "repairing" then
    if status == "Ready" then
      say(string.format("repair took %.1f s", now - since)); stage = "render"; since = now
    elseif status == "Failed" then return done("the repair failed")
    elseif now - since > 900 then return done("the repair timed out in status " .. status) end
  elseif stage == "render" and now - since > 1 then
    reaper.SetMediaTrackInfo_Value(track, "D_VOL", 1)
    reaper.SetEditCurPos(0, false, false)
    reaper.GetSetProjectInfo(0, "RENDER_SETTINGS", 0, true)
    reaper.GetSetProjectInfo(0, "RENDER_BOUNDSFLAG", 1, true)
    reaper.GetSetProjectInfo(0, "RENDER_CHANNELS", 2, true)
    reaper.GetSetProjectInfo(0, "RENDER_SRATE", 48000, true)
    reaper.GetSetProjectInfo(0, "RENDER_TAILFLAG", 0, true)
    reaper.GetSetProjectInfo(0, "RENDER_DITHER", 0, true)
    reaper.GetSetProjectInfo_String(0, "RENDER_FILE", dir, true)
    reaper.GetSetProjectInfo_String(0, "RENDER_PATTERN", "rendered", true)
    reaper.GetSetProjectInfo_String(0, "RENDER_FORMAT", "ZXZhdyAAAA==", true)  -- WAV, 32-bit float
    reaper.Main_OnCommand(42230, 0)
    return done("ok")
  end
  reaper.defer(step)
end
reaper.defer(step)
'''


def takes_folder():
    """Where the plug-in keeps repaired takes: AFIX_VOICE_DATA, else the user's application data."""
    given = os.environ.get("AFIX_VOICE_DATA")
    if given:
        return Path(given) / "takes"
    if sys.platform == "win32":
        return Path(os.environ["APPDATA"]) / "OpenAudioFix/Voice/takes"
    return Path.home() / "Library/Application Support/OpenAudioFix/Voice/takes"


def prepare(folder):
    folder.mkdir(parents=True, exist_ok=False)
    if any(c in str(folder) for c in "]\r\n"):
        raise ValueError("Use a folder path without ] or newlines")
    audio, rate = corpus.demo()
    voice = audio.mean(axis=1)
    # A quieter right channel tests the stereo path.
    sf.write(folder / "input.wav", np.column_stack([voice, voice * .5]).astype(np.float32), rate, subtype="FLOAT")
    script = folder / "flow.lua"
    script.write_text(LUA.replace("@DIR@", folder.as_posix()), encoding="utf-8", newline="\n")
    (folder / "takes-before.txt").write_text("\n".join(sorted(p.name for p in takes_folder().glob("*.afixtake"))),
                                             encoding="utf-8")
    print(f"Start REAPER with {script} and wait for 'RESULT' in flow.log, then run with --verify.")


def verify(folder, model):
    log = (folder / "flow.log").read_text(encoding="utf-8")
    if "RESULT ok" not in log:
        raise AssertionError("REAPER did not finish the flow:\n" + log)
    before = set((folder / "takes-before.txt").read_text(encoding="utf-8").split())
    new = [p for p in takes_folder().glob("*.afixtake") if p.name not in before]
    if len(new) != 1:
        raise AssertionError(f"Expected one new take in {takes_folder()}, found {len(new)}")
    start, length = struct.unpack("<qq", new[0].read_bytes()[MAGIC + 4:MAGIC + 20])
    source, rate = sf.read(folder / "input.wav", dtype="float32")
    rendered, rendered_rate = sf.read(folder / "rendered.wav", dtype="float32")
    if rendered_rate != rate or rendered.shape != source.shape:
        raise AssertionError("Unexpected render rate, length or channel layout")
    # REAPER reads ahead of what it plays, so the capture can run past the end of the item into silence.
    captured = np.zeros((length, source.shape[1]), np.float32)
    held = source[start:start + length]
    captured[:len(held)] = held
    scratch = folder / "core"
    scratch.mkdir(exist_ok=True)
    expected, _ = corpus.native(captured.astype(np.float64), rate, ["denoise"], {}, scratch,
                                ["--denoise-model", str(model)])
    expected = expected.astype(np.float32)[:len(held)]
    actual = rendered[start:start + len(held)]
    change = float(np.max(np.abs(expected - held)))
    if change < .001:
        raise AssertionError("The test input did not activate the repair")
    error = float(np.max(np.abs(actual - expected)))
    if not np.isfinite(error) or error > STEP * max(1.0, float(np.max(np.abs(expected)))):
        raise AssertionError(f"Render differs from the core engine: max error {error:.3g}")
    outside = np.concatenate([rendered[:start], rendered[start + len(held):]])
    untouched = np.concatenate([source[:start], source[start + len(held):]])
    if not np.array_equal(outside, untouched):
        raise AssertionError("Audio outside the captured range changed")
    print(f"PASS capture {start}+{length} frames, repair changed up to {change:.3g}, max error {error:.3g}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    cli.add_argument("folder", type=Path, help="new scratch folder when preparing, same folder when verifying")
    mode = cli.add_mutually_exclusive_group(required=True)
    mode.add_argument("--prepare", action="store_true")
    mode.add_argument("--verify", type=Path, metavar="MODEL", help="the installed mossformer2_se_48k.onnx")
    args = cli.parse_args()
    if args.prepare:
        prepare(args.folder.resolve())
    else:
        verify(args.folder.resolve(strict=True), args.verify.resolve(strict=True))
