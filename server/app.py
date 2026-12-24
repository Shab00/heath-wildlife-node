"""Heath Wildlife Node - backend.

Run:  uvicorn app:app --host 0.0.0.0 --port 8000
Open: http://localhost:8000
"""

import csv
import io
import json
import sqlite3
import time
from contextlib import closing
from datetime import datetime
from pathlib import Path
from typing import Optional

from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import HTMLResponse, StreamingResponse

HERE = Path(__file__).parent
DB = HERE / "wildlife.db"

app = FastAPI(title="Heath Wildlife Node")


def db() -> sqlite3.Connection:
    conn = sqlite3.connect(DB)
    conn.row_factory = sqlite3.Row
    return conn


with closing(db()) as c, c:
    c.execute(
        "CREATE TABLE IF NOT EXISTS readings ("
        "id INTEGER PRIMARY KEY, ts REAL NOT NULL, type TEXT NOT NULL, payload TEXT NOT NULL)"
    )
    c.execute("CREATE INDEX IF NOT EXISTS idx_ts ON readings (ts)")


@app.post("/ingest")
async def ingest(req: Request):
    try:
        data = await req.json()
    except Exception:
        raise HTTPException(400, "invalid JSON")
    if not isinstance(data, dict):
        raise HTTPException(400, "expected a JSON object")
    kind = str(data.get("type", "unknown"))[:20]
    with closing(db()) as c, c:
        c.execute(
            "INSERT INTO readings (ts, type, payload) VALUES (?, ?, ?)",
            (time.time(), kind, json.dumps(data)),
        )
    return {"ok": True}


def rows_since(hours: float, kind: Optional[str] = None):
    since = time.time() - hours * 3600
    sql = "SELECT ts, type, payload FROM readings WHERE ts >= ?"
    args: list = [since]
    if kind:
        sql += " AND type = ?"
        args.append(kind)
    with closing(db()) as c:
        return c.execute(sql + " ORDER BY ts", args).fetchall()


@app.get("/api/recent")
def recent(hours: float = 24):
    env, events, log, sweep = [], [], [], None
    hourly = [0] * 24
    for r in rows_since(hours):
        p = json.loads(r["payload"])
        p["ts"] = r["ts"]
        t = r["type"]
        if t == "env":
            if p.get("ok"):
                p["temp"] = p.get("t10", 0) / 10
            env.append(p)
        elif t == "event":
            events.append(p)
            hourly[datetime.fromtimestamp(r["ts"]).hour] += 1
        elif t == "sweep":
            sweep = p
        else:
            log.append(p)
    return {
        "env": env,
        "events": events[-50:],
        "event_count": len(events),
        "hourly": hourly,
        "sweep": sweep,
        "log": log[-40:],
        "server_time": time.time(),
    }


@app.get("/api/events.csv")
def events_csv(hours: float = 24 * 30):
    """All events as CSV with an empty 'label' column - for the classifier stage."""
    cols = ["time", "dur", "min", "mean", "n", "dir", "light", "base", "long", "label"]
    out = io.StringIO()
    w = csv.DictWriter(out, fieldnames=cols, extrasaction="ignore")
    w.writeheader()
    for r in rows_since(hours, "event"):
        p = json.loads(r["payload"])
        p["time"] = datetime.fromtimestamp(r["ts"]).isoformat(timespec="seconds")
        p["label"] = ""
        w.writerow(p)
    out.seek(0)
    return StreamingResponse(
        out, media_type="text/csv",
        headers={"Content-Disposition": "attachment; filename=events.csv"},
    )


@app.get("/", response_class=HTMLResponse)
def index():
    return (HERE / "dashboard.html").read_text(encoding="utf-8")
