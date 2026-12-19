"""Portable versioned repair settings shared by the CLI and the server."""
import json
import math
from pathlib import Path

from . import __version__
from .errors import InputError


def invalid(message):
    return InputError(message, code="bad_request")


def check_params(module, given):
    """Validate one module's settings against its `params` schema (the small subset modules use:
    integer/number with minimum/maximum, string enum, boolean; no unknown keys). -> the settings, defaults filled."""
    props = module.params.get("properties", {})
    out = {}
    for k, v in given.items():
        spec = props.get(k)
        if spec is None:
            raise invalid(f"{module.id}: unknown setting {k!r}.")
        t = spec.get("type")
        integer = isinstance(v, int) and not isinstance(v, bool)
        ok = {"integer": integer,
              "number": integer or (isinstance(v, float) and math.isfinite(v)),
              "string": isinstance(v, str), "boolean": isinstance(v, bool)}.get(t, False)
        if ok and "enum" in spec:
            ok = v in spec["enum"]
        if ok and t in ("integer", "number"):
            ok = spec.get("minimum", -math.inf) <= v <= spec.get("maximum", math.inf)
        if not ok:
            raise invalid(f"{module.id}: invalid value for {k!r}.")
        out[k] = v
    return {k: spec["default"] for k, spec in props.items() if "default" in spec} | out


def normalize(doc):
    from . import modules
    if not isinstance(doc, dict) or type(doc.get("schema_version", 1)) is not int or doc.get("schema_version", 1) != 1:
        raise invalid("Unsupported preset schema. Expected schema_version 1.")
    name = doc.get("name")
    if not isinstance(name, str) or not 1 <= len(name.strip()) <= 100 or any(ord(c) < 32 for c in name):
        raise invalid("A preset needs a name of 1 to 100 characters.")
    ids, params = doc.get("modules"), doc.get("params", {})
    known = {m.id for m in modules.all_modules()}
    if not isinstance(ids, list) or not ids or not all(isinstance(m, str) and m in known for m in ids):
        raise InputError("The preset contains no modules or requires an unavailable module.", code="unknown_module")
    if len(set(ids)) != len(ids) or not isinstance(params, dict) or set(params) - set(ids):
        raise invalid("List each module once and only supply its own parameters.")
    if not all(isinstance(v, dict) for v in params.values()):
        raise invalid("Each module needs its own settings object.")
    ordered = modules.ordered(ids)
    return {"name": name.strip(), "schema_version": 1, "engine": __version__,
            "modules": [m.id for m in ordered], "params": {m.id: check_params(m, params.get(m.id, {})) for m in ordered}}


def load(path):
    try:
        raw = Path(path).read_text(encoding="utf-8-sig")
        return normalize(json.loads(raw))
    except (OSError, ValueError) as e:
        raise invalid(f"Cannot read preset {path}: {e}") from e
