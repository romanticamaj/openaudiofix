"""SQLite (WAL) store: projects, the job queue, worker heartbeats, GPU module state."""
import json
import sqlite3
import threading
import time
import weakref
from contextlib import contextmanager

SCHEMA = """
CREATE TABLE IF NOT EXISTS projects (
  id TEXT PRIMARY KEY, name TEXT NOT NULL, created REAL NOT NULL, state TEXT NOT NULL,
  sr INTEGER, channels INTEGER, duration_s REAL, codec TEXT, lossy INTEGER, has_video INTEGER,
  subtype TEXT, wav_original INTEGER, original_file TEXT, streams TEXT, stream INTEGER,
  modules TEXT, scan TEXT, result TEXT, error TEXT, params TEXT, export_dir TEXT
);
CREATE TABLE IF NOT EXISTS jobs (
  id INTEGER PRIMARY KEY AUTOINCREMENT, project_id TEXT NOT NULL, kind TEXT NOT NULL, module TEXT,
  seq INTEGER NOT NULL DEFAULT 0, device TEXT NOT NULL, state TEXT NOT NULL, attempts INTEGER NOT NULL DEFAULT 0,
  worker TEXT, heartbeat REAL, pct REAL, message TEXT, error TEXT, result TEXT, cancel INTEGER NOT NULL DEFAULT 0,
  created REAL NOT NULL, started REAL, finished REAL, cpu_s REAL, moved REAL
);
CREATE INDEX IF NOT EXISTS jobs_queue ON jobs(state, device, id);
CREATE TABLE IF NOT EXISTS workers (id TEXT PRIMARY KEY, device TEXT NOT NULL, heartbeat REAL NOT NULL, info TEXT);
CREATE TABLE IF NOT EXISTS modules_state (id TEXT PRIMARY KEY, state TEXT NOT NULL, step TEXT, detail TEXT, updated REAL);
CREATE TABLE IF NOT EXISTS presets (
  id TEXT PRIMARY KEY, folded TEXT NOT NULL UNIQUE, created REAL NOT NULL, body TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS versions (
  project_id TEXT NOT NULL, vid TEXT NOT NULL, created REAL NOT NULL, manifest TEXT NOT NULL,
  PRIMARY KEY(project_id, vid)
);
CREATE TABLE IF NOT EXISTS groups (id TEXT PRIMARY KEY, name TEXT NOT NULL, created REAL NOT NULL);
CREATE TABLE IF NOT EXISTS mixers (gid TEXT PRIMARY KEY, settings TEXT, analysis TEXT);
CREATE TRIGGER IF NOT EXISTS forget_mixer AFTER DELETE ON groups
BEGIN DELETE FROM mixers WHERE gid = old.id; END;
"""
JSON_COLS = {"example", "mix_request", "trial", "review", "streams", "modules", "params", "scan", "result", "error", "info", "detail"}
BOOL_COLS = {"lossy", "has_video", "wav_original"}
PROJECT_COLS = {"id", "name", "created", "state", "sr", "channels", "duration_s", "codec", "lossy", "has_video",
                "subtype", "wav_original", "original_file", "streams", "stream", "modules", "scan", "result", "error", "params",
                "export_dir", "group_id", "track", "samples", "run_id", "review", "trial_parent", "trial", "mix_group", "mix_request", "example"}
# columns added after the first release: stores made before them get them on open
ADDED_COLS = {"example": "TEXT", "mix_group": "TEXT", "mix_request": "TEXT", "trial_parent": "TEXT", "trial": "TEXT", "run_id": "TEXT", "review": "TEXT", "params": "TEXT", "export_dir": "TEXT", "group_id": "TEXT", "track": "INTEGER", "samples": "INTEGER"}
# jobs: cpu_s = CPU seconds of the worker and its children during the job; moved = last time work was seen
# (CPU used since the previous sample, or a new percentage). The heartbeat alone only says a thread is alive.
JOB_ADDED_COLS = {"cpu_s": "REAL", "moved": "REAL"}


@contextmanager
def immediate(conn):
    """One write transaction (BEGIN IMMEDIATE takes the write lock up front); rolled back on any error."""
    conn.execute("BEGIN IMMEDIATE")
    try:
        yield
    except BaseException:
        conn.execute("ROLLBACK")
        raise
    conn.execute("COMMIT")


def _check_cols(fields):
    bad = set(fields) - PROJECT_COLS
    if bad:
        raise ValueError(f"unknown project column(s): {sorted(bad)}")


def _missing_columns(conn):
    tables = (("groups", {"kind": "TEXT NOT NULL DEFAULT 'multitrack'"}),
              ("projects", ADDED_COLS), ("jobs", JOB_ADDED_COLS))
    for table, additions in tables:
        columns = {r[1] for r in conn.execute(f"PRAGMA table_info({table})")}
        for col, typ in additions.items():
            if col not in columns:
                yield table, col, typ


def _enable_wal(conn):
    # Competing PRAGMAs on a new store can return SQLITE_BUSY immediately,
    # bypassing SQLite's busy timeout. The first connection will finish shortly.
    deadline = time.monotonic() + 30
    while True:
        try:
            conn.execute("PRAGMA journal_mode=WAL")
            return
        except sqlite3.OperationalError as exc:
            if str(exc) != "database is locked" or time.monotonic() >= deadline:
                raise
            time.sleep(0.025)


class _ThreadHandle:
    def __init__(self, conn):
        self.conn = conn
        # SQLite may hold a reference cycle on Python 3.11+. The thread-local
        # owner does not, so retiring a pool thread releases its file handle.
        self.close = weakref.finalize(self, conn.close)


class ThreadConnections:
    """One connection per server thread. Close after requests have drained."""

    def __init__(self, factory):
        self._factory = factory
        self._local = threading.local()
        self._handles = weakref.WeakSet()
        self._lock = threading.Lock()

    def __call__(self):
        handle = getattr(self._local, "handle", None)
        if handle is None or not handle.close.alive:
            handle = self._local.handle = _ThreadHandle(self._factory())
            with self._lock:
                self._handles.add(handle)
        return handle.conn

    def close(self):
        with self._lock:
            for handle in list(self._handles):
                handle.close()
            self._handles.clear()


def connect(path):
    """Open the store. A connection must not be used by several threads at once: give each thread its own."""
    conn = sqlite3.connect(str(path), timeout=30, isolation_level=None, check_same_thread=False)
    try:
        conn.row_factory = sqlite3.Row
        conn.execute("PRAGMA busy_timeout=30000")
        _enable_wal(conn)
        conn.executescript(SCHEMA)
        # Do not take a write lock for normal reads. On upgrade, another worker
        # may have finished migrating while this connection waited for the lock.
        if any(_missing_columns(conn)):
            with immediate(conn):
                for table, col, typ in _missing_columns(conn):
                    conn.execute(f"ALTER TABLE {table} ADD COLUMN {col} {typ}")
        conn.execute("CREATE INDEX IF NOT EXISTS group_mix ON projects(mix_group) WHERE mix_group IS NOT NULL")
        conn.execute("CREATE UNIQUE INDEX IF NOT EXISTS project_trial ON projects(trial_parent) WHERE trial_parent IS NOT NULL")
        return conn
    except BaseException:
        conn.close()
        raise


def _enc(k, v):
    if k in JSON_COLS and v is not None:
        return json.dumps(v, ensure_ascii=False)
    if k in BOOL_COLS and v is not None:
        return int(bool(v))
    return v


def _row(r):
    if r is None:
        return None
    d = dict(r)
    for k in JSON_COLS & d.keys():
        if d[k] is not None:
            d[k] = json.loads(d[k])
    for k in BOOL_COLS & d.keys():
        if d[k] is not None:
            d[k] = bool(d[k])
    return d


# ---------------------------------------------------------------- projects
def create_project(conn, pid, name, **fields):
    fields = dict(fields, id=pid, name=name, created=fields.get("created", time.time()),
                  state=fields.get("state", "scanning"))
    _check_cols(fields)
    cols = ", ".join(fields)
    conn.execute(f"INSERT INTO projects ({cols}) VALUES ({', '.join('?' * len(fields))})",
                 [_enc(k, v) for k, v in fields.items()])


def update_project(conn, pid, **fields):
    _check_cols(fields)
    if fields:
        sets = ", ".join(f"{k}=?" for k in fields)
        conn.execute(f"UPDATE projects SET {sets} WHERE id=?", [_enc(k, v) for k, v in fields.items()] + [pid])


def get_project(conn, pid):
    return _row(conn.execute("SELECT * FROM projects WHERE id=?", (pid,)).fetchone())


def list_projects(conn):
    return [_row(r) for r in conn.execute("SELECT * FROM projects ORDER BY created DESC")]


def delete_project(conn, pid):
    """The project row and its jobs go together (a running worker's guarded writes then change nothing).
    A multitrack group goes with its last track."""
    with immediate(conn):
        r = conn.execute("SELECT group_id FROM projects WHERE id=?", (pid,)).fetchone()
        conn.execute("DELETE FROM jobs WHERE project_id=?", (pid,))
        conn.execute("DELETE FROM versions WHERE project_id=?", (pid,))
        conn.execute("DELETE FROM projects WHERE id=?", (pid,))
        if r is not None and r["group_id"]:
            conn.execute("DELETE FROM groups WHERE id=? AND NOT EXISTS (SELECT 1 FROM projects WHERE group_id=?)",
                         (r["group_id"], r["group_id"]))


# ---------------------------------------------------------------- multitrack groups
def create_group(conn, gid, name, created=None, kind="multitrack"):
    conn.execute("INSERT INTO groups (id, name, created, kind) VALUES (?, ?, ?, ?)",
                 (gid, name, created or time.time(), kind))


def get_group(conn, gid):
    r = conn.execute("SELECT * FROM groups WHERE id=?", (gid,)).fetchone()
    return dict(r) if r else None


def list_groups(conn):
    return [dict(r) for r in conn.execute("SELECT * FROM groups ORDER BY created DESC")]


def rename_group(conn, gid, name):
    conn.execute("UPDATE groups SET name=? WHERE id=?", (name, gid))


def group_members(conn, gid):
    return [_row(r) for r in conn.execute("SELECT * FROM projects WHERE group_id=? ORDER BY track, created", (gid,))]


def next_track(conn, gid):
    r = conn.execute("SELECT MAX(track) FROM projects WHERE group_id=?", (gid,)).fetchone()
    return 0 if r[0] is None else int(r[0]) + 1


def delete_group_row(conn, gid):
    conn.execute("DELETE FROM groups WHERE id=?", (gid,))


# ---------------------------------------------------------------- jobs
def enqueue(conn, project_id, kind, device, module=None, seq=0):
    cur = conn.execute("INSERT INTO jobs (project_id, kind, module, seq, device, state, created) "
                       "VALUES (?, ?, ?, ?, ?, 'queued', ?)", (project_id, kind, module, seq, device, time.time()))
    return cur.lastrowid


def claim(conn, device, worker_id):
    """Atomically claim the oldest queued job for `device` (one UPDATE ... RETURNING, spec 1.4).

    The sub-select and the update run inside one statement under SQLite's write lock, so two
    workers can never claim the same row.
    """
    now = time.time()
    rows = conn.execute(
        "UPDATE jobs SET state='running', worker=?, heartbeat=?, started=?, moved=?, cpu_s=NULL, attempts=attempts+1, "
        "pct=NULL, message=NULL "
        "WHERE state='queued' AND id=(SELECT id FROM jobs WHERE state='queued' AND device=? ORDER BY id LIMIT 1) "
        "RETURNING *", (worker_id, now, now, now, device)).fetchall()
    return _row(rows[0]) if rows else None


def _own(worker_id):
    """SQL guard: the job must still be running, and owned by `worker_id` when given."""
    return ("AND state='running'", ()) if worker_id is None else ("AND state='running' AND worker=?", (worker_id,))


def report_progress(conn, job_id, pct=None, message=None, worker_id=None):
    """Record progress + heartbeat. Returns True when the worker should stop: cancel was requested,
    or the job is no longer this worker's running job (requeued, cancelled, finished).
    A message without a percentage keeps the last percentage."""
    guard, args = _own(worker_id)
    now = time.time()
    n = conn.execute(f"UPDATE jobs SET pct=COALESCE(?, pct), message=?, heartbeat=?, "
                     f"moved=CASE WHEN ? IS NOT NULL THEN ? ELSE moved END WHERE id=? {guard}",
                     (pct, message, now, pct, now, job_id, *args)).rowcount
    if n == 0:
        return True
    r = conn.execute("SELECT cancel FROM jobs WHERE id=?", (job_id,)).fetchone()
    return bool(r and r["cancel"])


def touch(conn, job_id, worker_id=None, cpu_s=None, moved=False):
    """Heartbeat, plus the CPU used so far and whether work was seen since the last one.
    Returns False if the job is no longer this worker's running job."""
    guard, args = _own(worker_id)
    now = time.time()
    return conn.execute(f"UPDATE jobs SET heartbeat=?, cpu_s=COALESCE(?, cpu_s), "
                        f"moved=CASE WHEN ? THEN ? ELSE moved END WHERE id=? {guard}",
                        (now, cpu_s, 1 if moved else 0, now, job_id, *args)).rowcount == 1


def finish(conn, job_id, state, error=None, result=None, worker_id=None):
    """Move a running job to a terminal state. Returns False (and changes nothing) if the job is
    not running any more, or belongs to another worker."""
    guard, args = _own(worker_id)
    return conn.execute(f"UPDATE jobs SET state=?, error=?, result=?, finished=? WHERE id=? {guard}",
                        (state, _enc("error", error), _enc("result", result), time.time(), job_id, *args)
                        ).rowcount == 1


def get_job(conn, job_id):
    return _row(conn.execute("SELECT * FROM jobs WHERE id=?", (job_id,)).fetchone())


def jobs_for(conn, project_id):
    return [_row(r) for r in conn.execute("SELECT * FROM jobs WHERE project_id=? ORDER BY id", (project_id,))]


def step_rates(conn, per_step=20):
    """Seconds each step took per second of audio, as the median of its last `per_step` finished runs.

    Keys are "kind:module" ("repair:denoise", "finalize:"). The UI multiplies them by a project's duration to
    estimate the time left before a step has reported any progress (a GPU step reports only per channel).
    """
    rows = conn.execute(
        "SELECT j.kind, COALESCE(j.module, ''), (j.finished - j.started) / p.duration_s FROM jobs j "
        "JOIN projects p ON p.id = j.project_id WHERE j.state = 'done' AND j.started IS NOT NULL "
        "AND j.finished IS NOT NULL AND p.duration_s > 0 ORDER BY j.id DESC").fetchall()
    seen = {}
    for kind, module, rate in rows:
        xs = seen.setdefault(f"{kind}:{module}", [])
        if len(xs) < per_step:
            xs.append(rate)
    return {k: round(sorted(xs)[len(xs) // 2], 5) for k, xs in seen.items()}


def run_seconds(conn):
    """{project id: seconds} its finished repair and finalize steps took (the scan is not counted)."""
    rows = conn.execute("SELECT project_id, SUM(finished - started) FROM jobs WHERE state = 'done' AND kind != 'scan' "
                        "AND started IS NOT NULL AND finished IS NOT NULL GROUP BY project_id").fetchall()
    return {pid: round(secs, 2) for pid, secs in rows}


def clear_jobs(conn, project_id):
    conn.execute("DELETE FROM jobs WHERE project_id=?", (project_id,))


def requeue_stale(conn, timeout=60.0, max_attempts=2):
    """Handle running jobs whose heartbeat is older than `timeout`. Each transition is one guarded
    UPDATE ... RETURNING, so a job finished meanwhile is never touched."""
    now = time.time()
    cutoff = now - timeout
    stale = "WHERE state='running' AND heartbeat < ?"
    err = {"code": "worker_lost", "message": "The worker stopped responding twice while running this step.",
           "hint": "Check the server log; the machine may be running out of memory."}
    out = []
    for state, sql, args in (
        ("cancelled", f"UPDATE jobs SET state='cancelled', finished=? {stale} AND cancel=1",
         (now, cutoff)),
        ("queued", f"UPDATE jobs SET state='queued', worker=NULL {stale} AND cancel=0 AND attempts < ?",
         (cutoff, max_attempts)),
        ("failed", f"UPDATE jobs SET state='failed', error=?, finished=? {stale} AND cancel=0 AND attempts >= ?",
         (json.dumps(err), now, cutoff, max_attempts)),
    ):
        for r in conn.execute(sql + " RETURNING id, project_id", args).fetchall():
            out.append({"id": r["id"], "project_id": r["project_id"], "state": state})
    return out


def request_cancel(conn, project_id):
    """Cancel a project's queued jobs and flag its running one, in one transaction, so a worker can't commit
    "step done, next step queued" in between. With nothing left running, a scanning/processing project
    becomes cancelled here; otherwise the worker records it when the flagged step stops."""
    with immediate(conn):
        n = conn.execute("UPDATE jobs SET state='cancelled', finished=? WHERE project_id=? AND state='queued'",
                         (time.time(), project_id)).rowcount
        running = conn.execute("UPDATE jobs SET cancel=1 WHERE project_id=? AND state='running'",
                               (project_id,)).rowcount
        p = conn.execute("SELECT state FROM projects WHERE id=?", (project_id,)).fetchone()
        if p is not None and p["state"] in ("scanning", "processing") and not running:
            conn.execute("UPDATE projects SET state='cancelled' WHERE id=?", (project_id,))
    return n + running


def retry_failed(conn, project_id):
    r = conn.execute("SELECT id FROM jobs WHERE project_id=? AND state IN ('failed','cancelled') "
                     "ORDER BY id DESC LIMIT 1", (project_id,)).fetchone()
    if r is None:
        return None
    conn.execute("UPDATE jobs SET state='queued', attempts=0, error=NULL, cancel=0, worker=NULL, pct=NULL, "
                 "message=NULL WHERE id=?", (r["id"],))
    return get_job(conn, r["id"])


# ---------------------------------------------------------------- workers / modules
def worker_beat(conn, worker_id, device, info=None):
    conn.execute("INSERT INTO workers (id, device, heartbeat, info) VALUES (?, ?, ?, ?) "
                 "ON CONFLICT(id) DO UPDATE SET heartbeat=excluded.heartbeat, info=excluded.info",
                 (worker_id, device, time.time(), _enc("info", info or {})))


def live_workers(conn, device, within=30.0):
    return [_row(r) for r in conn.execute("SELECT * FROM workers WHERE device=? AND heartbeat > ?",
                                          (device, time.time() - within))]


def get_module_state(conn, mid):
    r = _row(conn.execute("SELECT * FROM modules_state WHERE id=?", (mid,)).fetchone())
    return r or {"id": mid, "state": "not_installed", "step": None, "detail": {}, "updated": None}


def set_module_state(conn, mid, state, step=None, detail=None):
    conn.execute("INSERT INTO modules_state (id, state, step, detail, updated) VALUES (?, ?, ?, ?, ?) "
                 "ON CONFLICT(id) DO UPDATE SET state=excluded.state, step=excluded.step, detail=excluded.detail, "
                 "updated=excluded.updated", (mid, state, step, _enc("detail", detail or {}), time.time()))


# Immutable version manifests. The large files stay where the worker originally wrote them.
def archive(conn, project):
    if project["state"] != "done" or not project.get("result"):
        return
    pid = project["id"]
    manifest = {k: project.get(k) for k in ("run_id", "modules", "params", "review", "result")}
    manifest["jobs"] = jobs_for(conn, pid)
    res = project["result"]
    conn.execute("INSERT INTO versions(project_id,vid,created,manifest) VALUES (?,?,?,?)",
                 (pid, project["run_id"] or "base", res.get("completed") or res.get("rev") or project["created"],
                  json.dumps(manifest, ensure_ascii=False)))


def version(conn, pid, vid):
    r = conn.execute("SELECT manifest FROM versions WHERE project_id=? AND vid=?", (pid, vid)).fetchone()
    return json.loads(r[0]) if r else None


def versions(conn, pid):
    rows = conn.execute("SELECT vid,created,manifest FROM versions WHERE project_id=? ORDER BY created DESC", (pid,))
    out = []
    for vid, created, raw in rows:
        p = json.loads(raw)
        res = p["result"]
        out.append(dict(id=vid, created=created, modules=p["modules"], params=res.get("settings", p["params"]),
                        engine=res.get("engine"), models=res.get("models", {}), counts=res.get("counts", {}),
                        kept=sum(1 for item in (p["review"] or {}).values() if item.get("kept"))))
    return out


def drop_version(conn, pid, vid):
    conn.execute("DELETE FROM versions WHERE project_id=? AND vid=?", (pid, vid))


def restore_jobs(conn, pid, jobs):
    clear_jobs(conn, pid)
    allowed = {r[1] for r in conn.execute("PRAGMA table_info(jobs)")} - {"id", "project_id"}
    for job in jobs:
        keys = [k for k in job if k in allowed]
        conn.execute(f"INSERT INTO jobs (project_id,{','.join(keys)}) VALUES (?,{','.join('?' * len(keys))})",
                     [pid] + [_enc(k, job[k]) for k in keys])
