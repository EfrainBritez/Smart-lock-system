"""Automatic check of the server with a fake Wio. Start server.py first.

    python selftest.py [--url https://127.0.0.1:8443]
"""
import argparse, json, ssl, sys, threading, time, urllib.request, urllib.error
from pathlib import Path
import simulate_wio as sim

HERE = Path(__file__).resolve().parent
ap = argparse.ArgumentParser()
ap.add_argument("--url", default="https://127.0.0.1:8443")
args = ap.parse_args()
ctx = ssl.create_default_context(cafile=str(HERE / "certs" / "ca.pem")) if args.url.startswith("https") else None
ok = True


def check(name, cond, extra=""):
    global ok
    print(("PASS " if cond else "FAIL ") + name + (" " + str(extra) if extra and not cond else ""))
    ok = ok and cond


def call(method, path, body=None, token=None):
    h = {"Content-Type": "application/json"}
    if token:
        h["X-Token"] = token
    req = urllib.request.Request(args.url + path, data=json.dumps(body).encode() if body is not None else None,
                                 headers=h, method=method)
    try:
        with urllib.request.urlopen(req, timeout=5, context=ctx) as r:
            return r.status, json.loads(r.read() or b"{}")
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read() or b"{}")


token = (HERE / "token.txt").read_text().strip()
w = sim.FakeWio(args.url, token, HERE / "certs" / "ca.pem")

# 1. auth
check("wrong token rejected", call("POST", "/api/sync", {}, "bad")[0] == 401)
check("no token rejected", call("POST", "/api/events", {"events": []})[0] == 401)

# 2. clear log, boot, events once each, in order, duplicates ignored
call("POST", "/api/log/clear")
w.boot_events(); w.enroll(1, "Alan"); w.enroll(2, "Diego")
w.emit("person_recognized", user=1, name="Alan", score=0.61, second_name="Diego", second_score=0.2)
batch = list(w.queue)
w.exchange()
w.queue = batch  # simulate a lost reply: the Wio re-sends the same batch
w.exchange()
ev = call("GET", "/api/events?limit=50")[1]
names = [e["ev"] for e in ev]
check("events stored once, in order", names == ["boot", "camera_online", "enroll_started", "enroll_done",
      "enroll_started", "enroll_done", "person_recognized"], names)
check("hidden events not in the log", "users_snapshot" not in names and "screen_changed" not in names)
st = call("GET", "/api/state")[1]
check("online after a request", st["online"] is True)
users = {u["user"]: u for u in st["users"]}
check("snapshot applied", users[1]["enrolled"] and users[1]["name"] == "Alan" and not users[3]["enrolled"])

# 3. screen state
w.emit("screen_changed", screen="detection", name="Alan", score=0.61); w.exchange()
check("screen stored", call("GET", "/api/state")[1]["screen"].get("screen") == "detection")

# 4. rename and delete from the page
check("rename unenrolled -> 409", call("PUT", "/api/users/5", {"name": "Zed"})[0] == 409)
check("bad name -> 422", call("PUT", "/api/users/1", {"name": "Al\"an"})[0] == 422)
check("slot 9 -> 404", call("PUT", "/api/users/9", {"name": "Zed"})[0] == 404)
code, r = call("PUT", "/api/users/1", {"name": "Alanito"})
check("rename accepted", code == 200 and r["online"] is True, (code, r))
check("pending shown", {u["user"]: u for u in call("GET", "/api/users")[1]}[1]["pending"] == "rename")
w.exchange()  # picks up the command, queues user_renamed + snapshot
w.exchange()  # delivers them
u1 = {u["user"]: u for u in call("GET", "/api/users")[1]}[1]
check("rename applied, no longer pending", u1["name"] == "Alanito" and u1["pending"] is None, u1)

call("PUT", "/api/users/2", {"name": "Temp"})
code, r = call("DELETE", "/api/users/2")  # supersedes the rename
cmds = call("POST", "/api/sync", {"boot": w.boot, "applied": []}, token)[1]["commands"]
check("delete supersedes rename", [c["op"] for c in cmds] == ["delete"], cmds)
w.exchange(); w.exchange(); w.exchange()
u2 = {u["user"]: u for u in call("GET", "/api/users")[1]}[2]
check("delete applied", not u2["enrolled"] and u2["name"] == "User 2" and u2["pending"] is None, u2)
names = [e["ev"] for e in call("GET", "/api/events?limit=50")[1]]
check("user_renamed and user_deleted logged", "user_renamed" in names and "user_deleted" in names)
check("repeated command not applied twice", names.count("user_deleted") == 1, names)

# 5. new boot id restarts seq
w2 = sim.FakeWio(args.url, token, HERE / "certs" / "ca.pem")
w2.emit("boot", users_enrolled=2, threshold=0.29, sd=True); w2.exchange()
check("new boot id accepted", call("GET", "/api/events?limit=50")[1][-1]["ev"] == "boot")

# 6. clear
call("POST", "/api/log/clear")
check("log cleared", call("GET", "/api/events")[1] == [])
check("users kept after clear", len(call("GET", "/api/users")[1]) == 8)

# 7. SSE gets live events
got = []
def listen():
    req = urllib.request.Request(args.url + "/api/stream")
    with urllib.request.urlopen(req, timeout=8, context=ctx) as r:
        t0 = time.time()
        while time.time() - t0 < 6:
            line = r.readline().decode()
            if line.startswith("event:"): got.append(line.split(":", 1)[1].strip())
            if "event" in got and "hello" in got: return
th = threading.Thread(target=listen, daemon=True); th.start(); time.sleep(0.8)
w2.emit("face_appeared"); w2.exchange(); th.join(7)
check("SSE hello + live event", "hello" in got and "event" in got, got)

print("\nALL PASSED" if ok else "\nSOME CHECKS FAILED")
sys.exit(0 if ok else 1)
