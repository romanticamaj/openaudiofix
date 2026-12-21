"""A read-only handoff for the exact 48 kHz timeline of a processed mix."""
import csv
import io
import json
import unicodedata

from openaudiofix import mix
from . import review
from .errors import ApiError


def count(track):
    # A kept edit is still reviewable but was removed from the repair counts.
    result = track["result"]
    return sum(result["counts"].values()) + len(result.get("kept", []))


def _text(value):
    """Keep user-supplied track names on one line and inert in spreadsheet readers."""
    if not isinstance(value, str):
        raise ValueError("Expected marker text.")
    value = "".join(" " if unicodedata.category(c) in ("Cc", "Cf", "Zl", "Zp") else c for c in value)
    if unicodedata.normalize("NFKC", value).lstrip().startswith(("=", "+", "-", "@")):
        return "'" + value
    return value


def _interval(row, track, control, result):
    # Invert mix._aligned's mapping using the actual, frame-quantised output origin.
    scale = 1 + control["drift_ppm"] / 1e6
    start, end = row["start"], row["end"]
    if not 0 <= start < end <= track["samples"]:
        raise ApiError(409, "integrity_failed", "Invalid source marker range.")

    def frame(i):
        seconds = control["offset_s"] + i / track["sr"] * scale - result["origin_s"]
        return round(seconds * result["rate"])

    # A single high-rate source sample may map to less than one output frame.
    first = max(0, min(frame(start), result["frames"] - 1))
    return first, min(result["frames"], max(first + 1, frame(end)))


def export_csv(st, job, tracks):
    """Read the frozen stem names and timing. An edit's review mark can still change."""
    path = st.safe_file(job["id"], "exports/manifest.json")
    if path is None:
        raise ApiError(404, "file_not_found", "Mix manifest unavailable.")
    manifest = json.loads(path.read_text(encoding="utf-8"))
    spec, result = job["mix_request"], job["result"]
    controls = spec["settings"]["tracks"]
    each = [c.get("source") or spec["settings"]["source"] for c in controls]
    if (manifest["schema_version"] != 1 or manifest["source"] != spec["settings"]["source"]
            or "processed" not in each or result["rate"] != mix.RATE or manifest["inputs"] != spec["inputs"]
            or [t["file"] for t in manifest["tracks"]] != result.get("stems", result["names"][2:-1])
            or any(manifest[key] != result[key] for key in ("frames", "origin_s", "rate"))):
        raise ApiError(409, "mix_stale", "The mix no longer matches the input tracks.")
    solo = any(c["solo"] and not c["mute"] for c in controls)
    markers = []
    for track, control, stem, source in zip(tracks, controls, manifest["tracks"], each, strict=True):
        if (stem["id"] != track["id"] or stem["source_rate"] != track["sr"]
                or any(stem[k] != v for k, v in control.items())):
            raise ApiError(409, "mix_stale", "The alignment does not match this mix.")
        if source != "processed":
            continue  # this microphone was mixed from its original: its repairs are not in the audio
        edits = review.rows(st, track)
        if len(edits) != count(track):
            raise ApiError(409, "integrity_failed", "Missing repair markers for this version.")
        in_mix = not control["mute"] and (not solo or control["solo"])
        name = _text(stem["name"])
        filename = _text(stem["file"] or "")
        for row in edits:
            first, end = _interval(row, track, control, result)
            markers.append((first, end, f"{first / mix.RATE:.9f}", f"{end / mix.RATE:.9f}",
                            mix.RATE, filename, name, "yes" if in_mix else "no",
                            _text(row["module"]), _text(row["kind"]), "local" if row["editable"] else "track",
                            "kept" if row.get("kept") else "applied", _text(row.get("mark", "unmarked")),
                            "all" if row["channel"] < 0 else row["channel"] + 1,
                            row["start"], row["end"], track["sr"], job["id"]))
    if not markers:
        return None
    out = io.StringIO(newline="")
    writer = csv.writer(out)
    writer.writerow(("mix_start_frame", "mix_end_frame", "start_s", "end_s", "mix_rate_hz",
                     "stem", "track_name", "in_mix", "module", "kind", "scope", "decision", "review",
                     "source_channel", "source_start_sample", "source_end_sample", "source_rate_hz", "mix_id"))
    writer.writerows(sorted(markers, key=lambda row: row[0]))
    return out.getvalue().encode("utf-8-sig")
