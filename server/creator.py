"""Named repair presets and per-file batch reporting."""
import json
import sqlite3
import time
import uuid

from fastapi.responses import JSONResponse

from openaudiofix import presets
from openaudiofix.errors import InputError
from . import models
from .errors import ApiError, from_afix


def summary(group, members):
    def entry(p):
        res = p.get("result") or {}
        error = p.get("error") or {}
        return dict(name=p["name"], id=p["id"], state=p["state"], error=error.get("code"),
                    message=error.get("message"), sr=p.get("sr"), samples=p.get("samples"), modules=p.get("modules"),
                    fixes=res.get("counts"), rev=res.get("rev"), params=res.get("settings"))
    return dict(name=group["name"], kind=group["kind"], files=[entry(p) for p in members])


def describe(pid, doc, states):
    missing = []
    for module, fn in (("speech", models.speech_model), ("denoise", models.mossformer_model)):
        if module in doc["modules"]:
            if module not in states:
                states[module] = fn()
            if states[module]["state"] != "ready":
                missing.append(states[module]["id"])
    try:
        presets.normalize(doc)
        compatible = True
    except InputError:
        compatible = False
    return dict(doc, id=pid, missing=missing, compatible=compatible)


def mount(app, cx):
    @app.get("/api/presets")
    def listing():
        rows = cx().execute("SELECT id,body FROM presets ORDER BY folded")
        states = {}
        return {"presets": [describe(pid, json.loads(raw), states) for pid, raw in rows]}

    @app.post("/api/presets")
    def save(body: dict):
        try:
            doc = presets.normalize(body)
        except InputError as e:
            raise from_afix(e, 400) from e
        pid = uuid.uuid4().hex[:12]
        try:
            cx().execute("INSERT INTO presets(id,folded,created,body) VALUES(?,?,?,?)",
                         (pid, doc["name"].casefold(), time.time(), json.dumps(doc, ensure_ascii=False)))
        except sqlite3.IntegrityError as e:
            raise ApiError(409, "duplicate_preset", "Choose another name for this preset.") from e
        return describe(pid, doc, {})

    @app.get("/api/presets/{pid}/file")
    def file(pid: str):
        row = cx().execute("SELECT body FROM presets WHERE id=?", (pid,)).fetchone()
        if not row:
            raise ApiError(404, "file_not_found", "Unknown preset.")
        return JSONResponse(json.loads(row[0]), headers={"Content-Disposition": f'attachment; filename="preset-{pid}.json"'})

    @app.delete("/api/presets/{pid}")
    def delete(pid: str):
        if not cx().execute("DELETE FROM presets WHERE id=?", (pid,)).rowcount:
            raise ApiError(404, "file_not_found", "Unknown preset.")
        return {"ok": True}
