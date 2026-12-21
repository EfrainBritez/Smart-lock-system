"""Fake Wio Terminal for testing the server and the web page without hardware.

    python simulate_wio.py                      # HTTPS on this PC, CA from certs/ca.pem
    python simulate_wio.py --url http://127.0.0.1:8080
    python simulate_wio.py --duration 60        # stop after 60 s

It behaves like the real firmware: boots with a random boot id, sends a users
snapshot, batches events with increasing `seq`, syncs every 3 s and applies the
rename / delete commands coming back from the page (confirming each one with a
`user_renamed` / `user_deleted` event that carries the command id).
"""
import argparse
import json
import random
import ssl
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent


class FakeWio:
    def __init__(self, url, token, ca=None):
        self.url, self.token = url.rstrip("/"), token
        self.ctx = ssl.create_default_context(cafile=str(ca)) if ca and url.startswith("https") else None
        self.boot = random.getrandbits(31)
        self.t0 = time.monotonic()
        self.seq = 0
        self.queue = []  # events not yet acknowledged
        self.done_cmds = set()
        self.applied = []
        self.users = {n: {"name": "User %d" % n, "enrolled": False, "samples": 0} for n in range(1, 9)}
        self.fps = 4.8

    # -- time and events
    def now_ms(self):
        return int((time.monotonic() - self.t0) * 1000)

    def emit(self, ev, **fields):
        self.seq += 1
        self.queue.append({"seq": self.seq, "t": self.now_ms(), "ev": ev, **fields})

    def snapshot(self):
        self.emit(
            "users_snapshot",
            users=[{"user": n, "name": u["name"], "enrolled": u["enrolled"], "samples": u["samples"]}
                   for n, u in self.users.items()],
        )

    # -- network
    def post(self, path, body):
        req = urllib.request.Request(
            self.url + path,
            data=json.dumps(body, separators=(",", ":")).encode(),
            headers={"Content-Type": "application/json", "X-Token": self.token},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=5, context=self.ctx) as r:
            return json.loads(r.read())

    def exchange(self):
        """Send pending events (or a plain sync) and handle the reply."""
        body = {"boot": self.boot, "now": self.now_ms(), "applied": self.applied}
        if self.queue:
            body["events"] = self.queue
            reply = self.post("/api/events", body)
            self.queue = [e for e in self.queue if e["seq"] > reply["ack"]]
        else:
            reply = self.post("/api/sync", body)
        self.applied = []
        for c in reply.get("commands", []):
            self.apply(c)
        return reply

    def apply(self, c):
        if c["id"] in self.done_cmds:
            return
        n = c["user"]
        u = self.users[n]
        if c["op"] == "rename" and u["enrolled"]:
            old, u["name"] = u["name"], c["name"]
            self.emit("user_renamed", user=n, old_name=old, new_name=c["name"], cmd=c["id"])
        elif c["op"] == "delete" and u["enrolled"]:
            old = u["name"]
            self.users[n] = {"name": "User %d" % n, "enrolled": False, "samples": 0}
            self.emit("user_deleted", user=n, name=old, source="web", cmd=c["id"])
        else:
            self.emit("storage", status="ignored command %d" % c["id"], cmd=c["id"])
        self.done_cmds.add(c["id"])
        self.snapshot()

    # -- scenario
    def boot_events(self):
        self.emit("boot", users_enrolled=0, threshold=0.29, sd=True)
        self.snapshot()
        self.emit("camera_online", fps=self.fps)

    def enroll(self, n, name):
        self.emit("enroll_started", user=n, name=self.users[n]["name"])
        self.users[n] = {"name": name, "enrolled": True, "samples": 20}
        self.emit("enroll_done", user=n, name=name, samples=20)
        self.snapshot()


def scenario_step(w: FakeWio, i: int):
    """A few believable events per call."""
    enrolled = [n for n, u in w.users.items() if u["enrolled"]]
    r = random.random()
    if not enrolled or r < 0.1:
        free = [n for n, u in w.users.items() if not u["enrolled"]]
        if free:
            w.enroll(free[0], random.choice(["Alan", "Diego", "Maria", "Efrain"]))
        return
    n = random.choice(enrolled)
    name = w.users[n]["name"]
    if r < 0.2:
        w.emit("unknown_face", score=round(random.uniform(0.05, 0.25), 2), closest_name=name)
        return
    w.emit("face_appeared")
    sc = round(random.uniform(0.45, 0.75), 2)
    w.emit("person_recognized", user=n, name=name, score=sc, second_name="User 8", second_score=0.12)
    w.emit("face_left", name=name, duration_s=round(random.uniform(2, 20), 1), avg_score=sc, min_score=round(sc - 0.1, 2))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="https://127.0.0.1:8443")
    ap.add_argument("--ca", default=str(HERE / "certs" / "ca.pem"))
    ap.add_argument("--token-file", default=str(HERE / "token.txt"))
    ap.add_argument("--period", type=float, default=3.0, help="seconds between syncs")
    ap.add_argument("--duration", type=float, default=0, help="stop after N seconds (0 = forever)")
    args = ap.parse_args()

    token = Path(args.token_file).read_text().strip()
    w = FakeWio(args.url, token, args.ca if args.url.startswith("https") else None)
    w.boot_events()
    start, last_hb, i = time.monotonic(), time.monotonic(), 0
    print("Fake Wio -> %s (boot id %d)" % (args.url, w.boot))
    try:
        while True:
            now = time.monotonic()
            if args.duration and now - start > args.duration:
                break
            if now - last_hb >= 60:
                w.emit("heartbeat", uptime_s=int(now - start), fps=w.fps, screen="detection", i2c_errors=0)
                last_hb = now
            if i % 3 == 1:
                scenario_step(w, i)
            try:
                w.exchange()
            except Exception as exc:  # server down: keep the queue, retry
                print("sync failed:", exc)
            i += 1
            time.sleep(args.period)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
