"""Smart Lock server.

Receives events from the Wio Terminal over HTTPS (and, optionally, plain HTTP),
keeps the event log and the user list, serves the "Smart Lock" web page and
pushes live updates to every open page (Server-Sent Events).

Run:  python server.py        (after python make_cert.py, once)
"""
import asyncio
import contextlib
import hmac
import json
import re
import signal
import socket
import sqlite3
import ssl
import sys
import time
from pathlib import Path

import uvicorn
from fastapi import Body, FastAPI, Header, HTTPException, Request
from fastapi.responses import FileResponse, Response, StreamingResponse
from fastapi.staticfiles import StaticFiles

import certs
import config

# Events that only drive the page, they are never shown in the log.
HIDDEN_EVENTS = {"screen_changed", "users_snapshot"}
NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9 _.\-]{0,%d}$" % (config.NAME_MAX - 1))


# --------------------------------------------------------------------------- state
class State:
    def __init__(self):
        self.token = ""
        self.boot_id = None  # random id the Wio picks at every boot
        self.last_seq = 0  # last event seq stored for that boot
        self.last_seen = 0.0  # monotonic time of the last Wio request
        self.wio_ip = ""
        self.online = False
        self.screen = {}  # last screen_changed payload (for the mirror)
        self.subs = set()  # SSE subscribers (asyncio queues)
        self.db = None
        self.ssl_ctx = None
        self.servers = []  # uvicorn servers (HTTPS and the optional HTTP one)


S = State()


def db():
    return S.db


def init_db():
    S.db = sqlite3.connect(str(config.DB_FILE), check_same_thread=False)
    S.db.row_factory = sqlite3.Row
    S.db.executescript(
        """
        CREATE TABLE IF NOT EXISTS events(
            id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL, t_ms INTEGER, ev TEXT, data TEXT);
        CREATE TABLE IF NOT EXISTS users(
            slot INTEGER PRIMARY KEY, name TEXT, enrolled INTEGER, samples INTEGER);
        CREATE TABLE IF NOT EXISTS commands(
            id INTEGER PRIMARY KEY AUTOINCREMENT, op TEXT, slot INTEGER, name TEXT,
            created REAL, applied INTEGER DEFAULT 0);
        """
    )
    # The event log is always cleared when the server starts (decision of 21 Dec).
    S.db.execute("DELETE FROM events")
    for n in range(1, config.NUM_USERS + 1):
        S.db.execute(
            "INSERT OR IGNORE INTO users(slot,name,enrolled,samples) VALUES(?,?,0,0)",
            (n, "User %d" % n),
        )
    S.db.commit()


# --------------------------------------------------------------------------- helpers
def sse(kind, payload):
    return "event: %s\ndata: %s\n\n" % (kind, json.dumps(payload, separators=(",", ":")))


def broadcast(kind, payload):
    msg = sse(kind, payload)
    for q in list(S.subs):
        try:
            q.put_nowait(msg)
        except asyncio.QueueFull:
            # Slow page: drop what it had and tell it to reload its state.
            while not q.empty():
                q.get_nowait()
            q.put_nowait(sse("resync", {}))


def pending_commands():
    rows = db().execute(
        "SELECT id,op,slot,name FROM commands WHERE applied=0 ORDER BY id"
    ).fetchall()
    out = []
    for r in rows:
        c = {"id": r["id"], "op": r["op"], "user": r["slot"]}
        if r["op"] == "rename":
            c["name"] = r["name"]
        out.append(c)
    return out


def users_payload():
    pend = {}
    for c in pending_commands():
        pend[c["user"]] = c["op"]  # the newest wins (older ones are superseded on creation)
    rows = db().execute("SELECT slot,name,enrolled,samples FROM users ORDER BY slot").fetchall()
    return [
        {
            "user": r["slot"],
            "name": r["name"],
            "enrolled": bool(r["enrolled"]),
            "samples": r["samples"],
            "pending": pend.get(r["slot"]),
        }
        for r in rows
    ]


def is_online():
    return (time.monotonic() - S.last_seen) < config.ONLINE_WINDOW_S if S.last_seen else False


def state_payload():
    return {
        "online": is_online(),
        "wio_ip": S.wio_ip,
        "users": users_payload(),
        "screen": S.screen,
        "server_time": time.time(),
    }


def event_row(r):
    d = json.loads(r["data"]) if r["data"] else {}
    return {"id": r["id"], "ts": r["ts"], "ev": r["ev"], "d": d}


def check_token(x_token):
    if not x_token or not hmac.compare_digest(x_token.encode(), S.token.encode()):
        raise HTTPException(status_code=401, detail="bad token")


def touch(request: Request):
    S.last_seen = time.monotonic()
    S.wio_ip = request.client.host if request.client else ""
    if not S.online:
        S.online = True
        broadcast("online", {"online": True, "wio_ip": S.wio_ip})


# --------------------------------------------------------------------------- ingest
def apply_users_snapshot(users):
    cur = db()
    for u in users:
        try:
            slot = int(u["user"])
            if not 1 <= slot <= config.NUM_USERS:
                continue
            name = str(u.get("name", "User %d" % slot))[: config.NAME_MAX]
            cur.execute(
                "UPDATE users SET name=?, enrolled=?, samples=? WHERE slot=?",
                (name, 1 if u.get("enrolled") else 0, int(u.get("samples", 0)), slot),
            )
        except (KeyError, ValueError, TypeError):
            continue
    cur.commit()
    broadcast("users", {"users": users_payload()})


def ingest(events, boot_id, now_ms):
    """Store a batch of events. Returns the last seq stored for this boot."""
    if boot_id != S.boot_id:
        S.boot_id = boot_id
        S.last_seq = 0
    recv = time.time()
    for e in sorted(events, key=lambda x: int(x.get("seq", 0))):
        seq = int(e.get("seq", 0))
        if seq <= S.last_seq:
            continue  # already stored (the Wio re-sent a batch)
        S.last_seq = seq
        ev = str(e.get("ev", "?"))
        t_ms = int(e.get("t", 0))
        data = {k: v for k, v in e.items() if k not in ("seq", "t", "ev")}

        if ev == "screen_changed":
            S.screen = data
            broadcast("screen", data)
            continue
        if ev == "users_snapshot":
            apply_users_snapshot(data.get("users", []))
            continue

        # Real time of the event = arrival time minus how long it waited on the Wio.
        ts = recv - max(0, (now_ms - t_ms)) / 1000.0 if now_ms else recv
        cur = db().execute(
            "INSERT INTO events(ts,t_ms,ev,data) VALUES(?,?,?,?)",
            (ts, t_ms, ev, json.dumps(data, separators=(",", ":"))),
        )
        db().execute(
            "DELETE FROM events WHERE id <= ?", (cur.lastrowid - config.MAX_LOG_ROWS,)
        )
        if "cmd" in data:  # the Wio confirms a command from the page
            db().execute("UPDATE commands SET applied=1 WHERE id=?", (int(data["cmd"]),))
            broadcast("users", {"users": users_payload()})
        db().commit()
        broadcast("event", {"id": cur.lastrowid, "ts": ts, "ev": ev, "d": data})
        print("%s  <%s> %s" % (time.strftime("%H:%M:%S", time.localtime(ts)), ev, data))
    return S.last_seq


def mark_applied(ids):
    changed = False
    for i in ids:
        try:
            db().execute("UPDATE commands SET applied=1 WHERE id=?", (int(i),))
            changed = True
        except (ValueError, TypeError):
            pass
    if changed:
        db().commit()
        broadcast("users", {"users": users_payload()})


# --------------------------------------------------------------------------- app
app = FastAPI(title="Smart Lock", docs_url=None, redoc_url=None, openapi_url=None)


@app.middleware("http")
async def no_cache(request: Request, call_next):
    resp = await call_next(request)
    resp.headers["Cache-Control"] = "no-store"
    return resp


# ---- Wio API (token required) ----
@app.post("/api/events")
async def api_events(request: Request, x_token: str = Header(default="")):
    check_token(x_token)
    try:
        body = await request.json()
    except Exception:
        raise HTTPException(status_code=400, detail="bad json")
    touch(request)
    ack = ingest(body.get("events", []), body.get("boot"), int(body.get("now", 0)))
    mark_applied(body.get("applied", []))
    return {"ack": ack, "commands": pending_commands()}


@app.post("/api/sync")
async def api_sync(request: Request, x_token: str = Header(default="")):
    check_token(x_token)
    try:
        body = await request.json()
    except Exception:
        body = {}
    touch(request)
    mark_applied(body.get("applied", []))
    return {"ack": S.last_seq if body.get("boot") == S.boot_id else 0,
            "commands": pending_commands()}


# ---- page API (no password, by decision) ----
@app.get("/api/state")
async def api_state():
    return state_payload()


@app.get("/api/users")
async def api_users():
    return users_payload()


def _user_row(n):
    if not 1 <= n <= config.NUM_USERS:
        raise HTTPException(status_code=404, detail="no such user")
    return db().execute("SELECT * FROM users WHERE slot=?", (n,)).fetchone()


def _queue(op, slot, name=None):
    # A new action replaces any older unapplied one for the same user.
    db().execute("UPDATE commands SET applied=2 WHERE slot=? AND applied=0", (slot,))
    cur = db().execute(
        "INSERT INTO commands(op,slot,name,created) VALUES(?,?,?,?)", (op, slot, name, time.time())
    )
    db().commit()
    broadcast("users", {"users": users_payload()})
    return cur.lastrowid


@app.put("/api/users/{n}")
async def api_rename(n: int, payload: dict = Body(...)):
    row = _user_row(n)
    if not row["enrolled"]:
        raise HTTPException(status_code=409, detail="user is not enrolled")
    name = str(payload.get("name", "")).strip()
    if not NAME_RE.match(name):
        raise HTTPException(
            status_code=422,
            detail="name: 1-%d characters, letters, digits, space, . _ -" % config.NAME_MAX,
        )
    return {"command": _queue("rename", n, name), "online": is_online()}


@app.delete("/api/users/{n}")
async def api_delete(n: int):
    row = _user_row(n)
    if not row["enrolled"]:
        raise HTTPException(status_code=409, detail="user is not enrolled")
    return {"command": _queue("delete", n), "online": is_online()}


@app.get("/api/events")
async def api_events_list(limit: int = 200):
    limit = max(1, min(limit, 1000))
    rows = db().execute("SELECT * FROM events ORDER BY id DESC LIMIT ?", (limit,)).fetchall()
    return [event_row(r) for r in reversed(rows)]  # oldest first; the page prepends


@app.post("/api/log/clear")
async def api_log_clear():
    db().execute("DELETE FROM events")
    db().commit()
    broadcast("cleared", {})
    return {"ok": True}


@app.get("/api/stream")
async def api_stream(request: Request):
    q = asyncio.Queue(maxsize=300)
    S.subs.add(q)

    async def gen():
        try:
            yield sse("hello", state_payload())
            while True:
                if await request.is_disconnected():
                    break
                try:
                    yield await asyncio.wait_for(q.get(), timeout=10)
                except asyncio.TimeoutError:
                    yield ": ping\n\n"
        finally:
            S.subs.discard(q)

    return StreamingResponse(
        gen(),
        media_type="text/event-stream",
        headers={"Cache-Control": "no-cache", "X-Accel-Buffering": "no"},
    )


@app.get("/favicon.ico")
async def favicon():
    return Response(status_code=204)


@app.get("/")
async def index():
    return FileResponse(config.STATIC_DIR / "index.html")


app.mount("/static", StaticFiles(directory=str(config.STATIC_DIR)), name="static")


# --------------------------------------------------------------------------- background
def local_ipv4s():
    ips = set()
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ips.add(info[4][0])
    except OSError:
        pass
    try:  # address of the default route
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))
        ips.add(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    return sorted(i for i in ips if not i.startswith(("127.", "169.254.")))


def broadcast_targets(ip):
    """Directed broadcast addresses for the usual masks. An iPhone hotspot is 172.20.10.0/28 (broadcast .15),
    so a plain 'a.b.c.255' is not enough; extra addresses are harmless."""
    import ipaddress
    out = []
    for prefix in (24, 25, 26, 27, 28, 29):
        b = str(ipaddress.ip_network("%s/%d" % (ip, prefix), strict=False).broadcast_address)
        if b not in out and b != ip:
            out.append(b)
    return out


def send_beacons(ips):
    for ip in ips:
        msg = ("SMARTLOCK %s %d %d" % (ip, config.HTTPS_PORT if config.HTTPS_ENABLED else 0, config.HTTP_PORT)).encode()
        targets = ["255.255.255.255"] + broadcast_targets(ip)
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
            s.bind((ip, 0))  # leave through the interface that owns this IP
            for t in targets:
                try:
                    s.sendto(msg, (t, config.BEACON_PORT))
                except OSError:
                    pass
        except OSError:
            pass
        finally:
            s.close()


async def beacon_task():
    known = None
    while True:
        ips = local_ipv4s()
        if ips != known:
            print("Server addresses:", ", ".join(ips) or "(none)")
            if known is not None and S.ssl_ctx is not None:
                try:  # new network: issue a certificate with the new IPs
                    pem, key = certs.issue_leaf(config.CERT_DIR, ips)
                    S.ssl_ctx.load_cert_chain(str(pem), str(key))
                    print("Certificate re-issued for the new addresses")
                except Exception as exc:  # keep running with the old one
                    print("Could not re-issue the certificate:", exc)
            known = ips
        send_beacons(ips)
        await asyncio.sleep(config.BEACON_PERIOD_S)


async def monitor_task():
    """Tell the pages when the Wio goes offline."""
    while True:
        await asyncio.sleep(1.0)
        now = is_online()
        if now != S.online:
            S.online = now
            broadcast("online", {"online": now, "wio_ip": S.wio_ip})
            print("Wio is now", "ONLINE" if now else "OFFLINE")


# --------------------------------------------------------------------------- main
@contextlib.contextmanager
def _no_signals():
    yield  # uvicorn must not install its own handlers: we run two servers


def _stop(sig, frame):
    for sv in S.servers:
        if sv.should_exit:
            sv.force_exit = True  # second Ctrl+C: do not wait for open pages
        sv.should_exit = True


async def serve():
    ips = local_ipv4s()
    S.servers = []
    if config.HTTPS_ENABLED:
        pem, key = certs.issue_leaf(config.CERT_DIR, ips)
        https = uvicorn.Server(
            uvicorn.Config(
                app,
                host="0.0.0.0",
                port=config.HTTPS_PORT,
                ssl_certfile=str(pem),
                ssl_keyfile=str(key),
                log_level="warning",
                timeout_keep_alive=30,
                timeout_graceful_shutdown=2,
            )
        )
        https.capture_signals = _no_signals
        https.config.load()
        S.ssl_ctx = https.config.ssl
        if S.ssl_ctx is not None:
            # The Wio's TLS library is TLS 1.2; do not offer 1.3 to it.
            S.ssl_ctx.maximum_version = ssl.TLSVersion.TLSv1_2
        S.servers.append(https)
    if config.HTTP_PORT:
        plain = uvicorn.Server(
            uvicorn.Config(
                app,
                host="0.0.0.0",
                port=config.HTTP_PORT,
                log_level="warning",
                timeout_keep_alive=30,
                timeout_graceful_shutdown=2,
            )
        )
        plain.capture_signals = _no_signals
        S.servers.append(plain)

    print("Smart Lock server")
    if config.HTTPS_ENABLED:
        print("  page (HTTPS): https://localhost:%d/   (accept the certificate warning once)" % config.HTTPS_PORT)
    if config.HTTP_PORT:
        print("  page (HTTP) : http://localhost:%d/" % config.HTTP_PORT)
    for ip in ips:
        print("  from the phone / other PCs: http://%s:%d/" % (ip, config.HTTP_PORT))
    print("  event log cleared; users kept. Ctrl+C to stop.")
    tasks = [asyncio.create_task(beacon_task()), asyncio.create_task(monitor_task())]
    try:
        await asyncio.gather(*(sv.serve() for sv in S.servers))
    finally:
        for t in tasks:
            t.cancel()


def main():
    if not config.TOKEN_FILE.exists() or not config.TOKEN_FILE.read_text().strip():
        print("token.txt is missing. Run:  python make_cert.py")
        return 1
    if config.HTTPS_ENABLED and not (config.CERT_DIR / "ca.pem").exists():
        print("The CA is missing. Run:  python make_cert.py")
        return 1
    if not config.HTTPS_ENABLED and not config.HTTP_PORT:
        print("HTTPS is off and HTTP_PORT is 0: nothing to serve.")
        return 1
    S.token = config.TOKEN_FILE.read_text().strip()
    init_db()
    signal.signal(signal.SIGINT, _stop)
    signal.signal(signal.SIGTERM, _stop)
    try:
        asyncio.run(serve())
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
