"use strict";
/* Smart Lock web page: event log, Wio interface (same screens and sprites as the Wio), users. */

const $ = (id) => document.getElementById(id);
const NUM_USERS = 8;
const MAX_ROWS = 500;

/* ------------------------------------------------------------------ colours */
const GROUP = {
  boot: "g", camera_online: "g", heartbeat: "g", storage: "g",
  enroll_started: "g", enroll_done: "g", enroll_cancelled: "g",
  user_deleted: "g", user_renamed: "g", threshold_changed: "g",
  camera_lost: "o",
  face_appeared: "b", person_recognized: "b", person_changed: "b", face_left: "b",
  unknown_face: "r",
};

/* ------------------------------------------------------------------ text */
const isDefault = (n) => /^User \d$/.test(n || "");
const nm = (n) => (n == null || n === "" ? "?" : isDefault(n) ? n : String(n).toUpperCase());
const f2 = (v) => (typeof v === "number" ? v.toFixed(2) : "?");
const f1 = (v) => (typeof v === "number" ? v.toFixed(1) : "?");

function fmtUptime(s) {
  s = Math.floor(Number(s) || 0);
  if (s < 60) return s + " s";
  if (s < 3600) return Math.floor(s / 60) + " min";
  return Math.floor(s / 3600) + " h " + String(Math.floor((s % 3600) / 60)).padStart(2, "0") + " min";
}

/* One description per event, see the plan (section 3.3). */
const DESC = {
  boot: (d) => `Wio started, ${d.users_enrolled ?? 0} users enrolled, threshold ${f2(d.threshold)}, SD ${d.sd === true || d.sd === "ok" ? "ok" : "missing"}`,
  camera_online: (d) => "Camera connected" + (typeof d.fps === "number" && d.fps > 0 ? `, ${f1(d.fps)} fps` : ""),
  camera_lost: (d) => `Camera stopped answering (${d.reason === "frozen" ? "frozen" : "no reply"})`,
  heartbeat: (d) => `Alive ${fmtUptime(d.uptime_s)}, ${f1(d.fps)} fps, ${d.i2c_errors ?? 0} I2C errors`,
  face_appeared: () => "Face in front of the camera",
  person_recognized: (d) => `${nm(d.name)} recognized, similarity ${f2(d.score)}`,
  unknown_face: (d) => `Unknown face, closest ${nm(d.closest_name)} (${f2(d.score)})`,
  person_changed: (d) => `${nm(d.from)} replaced by ${nm(d.to)}`,
  face_left: (d) => `${nm(d.name)} left after ${f1(d.duration_s)} s, average similarity ${f2(d.avg_score)}`,
  enroll_started: (d) => `Enrolling ${nm(d.name)}`,
  enroll_done: (d) => `${nm(d.name)} enrolled with ${d.samples ?? "?"} samples`,
  enroll_cancelled: (d) => `Enrollment of ${nm(d.name)} cancelled (${d.reason ?? "?"})`,
  user_deleted: (d) => `${nm(d.name)} deleted from the ${d.source === "web" ? "web" : "Wio"}`,
  user_renamed: (d) =>
    `User ${d.user} renamed to ${nm(d.new_name)}` +
    (d.old_name && !isDefault(d.old_name) ? ` (was ${nm(d.old_name)})` : ""),
  threshold_changed: (d) => `Threshold set to ${f2(d.threshold)}`,
  storage: (d) => `SD card ${d.status ?? "?"}`,
};

function describe(ev, d) {
  const f = DESC[ev];
  if (!f) return JSON.stringify(d);
  try { return f(d || {}); } catch (_) { return JSON.stringify(d); }
}

/* ------------------------------------------------------------------ log */
const logEl = $("log");

function clock(ts) {
  const t = new Date(ts * 1000);
  return [t.getHours(), t.getMinutes(), t.getSeconds()].map((x) => String(x).padStart(2, "0")).join(":");
}

function makeRow(e, fresh) {
  const li = document.createElement("li");
  li.className = (GROUP[e.ev] || "") + (fresh ? " new" : "");
  const t = document.createElement("span"); t.className = "t"; t.textContent = clock(e.ts);
  const tag = document.createElement("span"); tag.className = "tag"; tag.textContent = `<${e.ev}>`;
  const d = document.createElement("span"); d.className = "desc"; d.textContent = describe(e.ev, e.d);
  li.append(t, tag, d);
  return li;
}

function updateEmpty() { $("log-empty").hidden = logEl.children.length > 0; }

function addEvent(e, fresh = true) {
  logEl.prepend(makeRow(e, fresh)); // newest on top
  while (logEl.children.length > MAX_ROWS) logEl.lastChild.remove();
  updateEmpty();
}

async function loadHistory() {
  const r = await fetch("/api/events?limit=300");
  const list = await r.json();
  logEl.replaceChildren();
  for (const e of list) addEvent(e, false); // oldest first, each prepended
  updateEmpty();
}

/* ------------------------------------------------------------------ toast, dialogs */
let toastTimer;
function toast(msg, bad = false) {
  const t = $("toast");
  t.textContent = msg; t.className = "toast" + (bad ? " bad" : ""); t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => (t.hidden = true), 4500);
}

function confirmDialog(title, text, okLabel = "OK") {
  return new Promise((resolve) => {
    const dlg = $("dlg-confirm");
    $("confirm-title").textContent = title;
    $("confirm-text").textContent = text;
    $("confirm-ok").textContent = okLabel;
    dlg.addEventListener("close", () => resolve(dlg.returnValue === "ok"), { once: true });
    dlg.returnValue = "cancel";
    dlg.showModal();
  });
}

/* ------------------------------------------------------------------ users */
let users = [];
let online = false;
let wioIp = "";

function renderUsers() {
  const box = $("tiles");
  box.replaceChildren();
  for (let n = 1; n <= NUM_USERS; n++) {
    const u = users.find((x) => x.user === n) || { user: n, name: "User " + n, enrolled: false, pending: null };
    const b = document.createElement("button");
    b.type = "button";
    b.className = "tile " + (u.enrolled ? "on" : "free");
    b.textContent = u.enrolled ? u.name : "User " + n;
    if (!u.enrolled) { b.disabled = true; b.setAttribute("aria-label", `User ${n}, not enrolled`); }
    else {
      b.title = "Rename or delete " + u.name;
      b.addEventListener("click", () => openUser(u));
    }
    if (u.pending) {
      const p = document.createElement("span");
      p.className = "badge";
      p.textContent = u.pending === "delete" ? "DELETING" : "RENAMING";
      b.append(p);
    }
    box.append(b);
  }
}

let editing = null;

function openUser(u) {
  editing = u;
  $("dlg-user-title").textContent = `USER ${u.user}`;
  $("in-name").value = u.name;
  $("dlg-user-err").hidden = true;
  $("dlg-user").showModal();
  $("in-name").select();
}

async function api(method, url, body) {
  const r = await fetch(url, {
    method,
    headers: body ? { "Content-Type": "application/json" } : {},
    body: body ? JSON.stringify(body) : undefined,
  });
  let data = {};
  try { data = await r.json(); } catch (_) { /* empty body */ }
  if (!r.ok) throw new Error(typeof data.detail === "string" ? data.detail : "request failed (" + r.status + ")");
  return data;
}

$("form-user").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const name = $("in-name").value.trim();
  try {
    const r = await api("PUT", `/api/users/${editing.user}`, { name });
    $("dlg-user").close();
    toast(r.online ? `Renaming user ${editing.user}...` : "Wio is offline: the new name will be applied when it reconnects");
  } catch (e) {
    $("dlg-user-err").textContent = e.message; $("dlg-user-err").hidden = false;
  }
});
$("btn-cancel").addEventListener("click", () => $("dlg-user").close());
$("btn-delete").addEventListener("click", async () => {
  const u = editing;
  $("dlg-user").close();
  const ok = await confirmDialog(
    "DELETE USER",
    `Delete ${nm(u.name)}? The face template will be erased on the Wio.`,
    "Delete"
  );
  if (!ok) return;
  try {
    const r = await api("DELETE", `/api/users/${u.user}`);
    toast(r.online ? `Deleting user ${u.user}...` : "Wio is offline: the user will be deleted when it reconnects");
  } catch (e) { toast(e.message, true); }
});

/* ------------------------------------------------------------------ clear log */
$("btn-clear").addEventListener("click", async () => {
  if (!(await confirmDialog("CLEAR LOG", "Clear all events?", "Clear"))) return;
  try { await api("POST", "/api/log/clear"); } catch (e) { toast(e.message, true); }
});

/* ------------------------------------------------------------------ navbar state */
function setOnline(on, ip) {
  online = on;
  if (ip !== undefined) wioIp = ip;
  const pill = $("wio-pill");
  pill.className = "pill " + (on ? "on" : "off");
  $("wio-text").textContent = on ? "Wio online" + (wioIp ? " (" + wioIp + ")" : "") : "Wio offline";
  drawScreen();
}

function setServerLost(lost) {
  if (!lost) return;
  const pill = $("wio-pill");
  pill.className = "pill lost";
  $("wio-text").textContent = "Server not reachable";
}

setInterval(() => { $("clock").textContent = clock(Date.now() / 1000); }, 1000);

/* ------------------------------------------------------------------ Wio interface
   The Wio reports which screen it shows (hidden event screen_changed). This page redraws the same
   screen with the same pixel-art sprites (sprites.js, generated from the sketch), animated like the
   real one. It is view-only: no image and no embedding ever reaches the page. */
let screenState = {};
const cv = $("screen");
const cx = cv.getContext("2d");
cx.imageSmoothingEnabled = false;

const rgb = (r, g, b) => "rgb(" + r + "," + g + "," + b + ")";
function box(x, y, w, h, c) { cx.fillStyle = c; cx.fillRect(x, y, w, h); }

function sprite(name, x, y, sc) {
  const s = SPR[name];
  for (let j = 0; j < s.h; j++)
    for (let i = 0; i < s.w; i++) {
      const c = s.px.charCodeAt(j * s.w + i) - 48;
      if (c) box(x + i * sc, y + j * sc, sc, sc, s.pal[c]);
    }
}

// Same layout as the TFT font 1: 6 x 8 px cell times size, centred on cx. Press Start 2P squeezed to 75 %.
function text(str, ccx, y, size, col, shadow) {
  cx.save();
  cx.font = (8 * size) + "px 'Press Start 2P'";
  cx.textBaseline = "top"; cx.textAlign = "center";
  cx.translate(ccx, y); cx.scale(0.75, 1);
  if (shadow) { cx.fillStyle = shadow; cx.fillText(str, 2 / 0.75, 2); }
  cx.fillStyle = col; cx.fillText(str, 0, 0);
  cx.restore();
}

function frame(outer, inner) {
  box(0, 0, 320, 2, outer); box(0, 238, 320, 2, outer); box(0, 0, 2, 240, outer); box(318, 0, 2, 240, outer);
  box(2, 2, 316, 2, inner); box(2, 236, 316, 2, inner); box(2, 2, 2, 236, inner); box(316, 2, 2, 236, inner);
}

function brackets(x0, y0, x1, y1, arm, t, c) {
  box(x0, y0, arm, t, c); box(x0, y0, t, arm, c);
  box(x1 - arm, y0, arm, t, c); box(x1 - t, y0, t, arm, c);
  box(x0, y1 - t, arm, t, c); box(x0, y1 - arm, t, arm, c);
  box(x1 - arm, y1 - t, arm, t, c); box(x1 - t, y1 - arm, t, arm, c);
}

const SCREENS = {
  waiting(st, now) {
    box(0, 0, 320, 240, rgb(14, 22, 48));
    frame(rgb(70, 110, 220), rgb(30, 50, 120));
    for (let i = 0; i < 14; i++) box((i * 97 + 31) % 280 + 20, (i * 53 + 17) % 190 + 14, 3, 3, rgb(60, 80, 150));
    sprite("CAM", 112, 44, 6);
    text("WAITING FOR", 160, 128, 3, rgb(220, 235, 255), rgb(20, 40, 110));
    text("CAMERA", 160, 158, 3, rgb(120, 190, 255), rgb(20, 40, 110));
    const f = Math.floor(now / 350);
    box(112 + 72, 44 + 24, 12, 6, (Math.floor(f / 2) % 2) ? rgb(255, 60, 60) : rgb(90, 20, 30));
    const active = f % 4;
    for (let i = 0; i < 3; i++) box(131 + i * 24, 196, 10, 10, i < active ? rgb(120, 190, 255) : rgb(34, 52, 100));
  },
  no_face(st, now) {
    box(0, 0, 320, 240, rgb(20, 26, 38));
    frame(rgb(70, 80, 100), rgb(36, 44, 60));
    const f = Math.floor(now / 600);
    brackets(52, 22, 268, 178, 28, 6, (f % 2) ? rgb(230, 235, 245) : rgb(70, 80, 100));
    sprite("GHOST", 118, 40, 6);
    text("NO FACE", 160, 192, 3, rgb(200, 210, 225), rgb(8, 10, 16));
  },
  unknown(st, now) {
    box(0, 0, 320, 240, rgb(48, 10, 18));
    const fb = Math.floor(now / 150);
    for (let band = 0; band < 2; band++) {
      const y0 = band ? 228 : 0;
      for (let r = 0; r < 3; r++) {
        const off = (r * 4 + (band ? -fb : fb) * 4) & 31;
        for (let x = -32; x < 320; x += 32) {
          box(x + off, y0 + r * 4, 16, 4, rgb(210, 40, 55));
          box(x + off + 16, y0 + r * 4, 16, 4, rgb(34, 6, 12));
        }
      }
    }
    sprite("SPY", 100, 22, 6);
    if (Math.floor(now / 500) % 2 === 0) sprite("QMARK", 222, 34, 5);
    text("UNKNOWN", 160, 130, 3, rgb(255, 225, 225), rgb(110, 10, 25));
    if (st.score !== undefined) text("SIMILARITY " + Number(st.score).toFixed(2), 160, 170, 2, rgb(255, 150, 150));
    text("NOT ENROLLED", 160, 198, 2, rgb(255, 200, 80));
  },
  known(st, now) {
    box(0, 0, 320, 240, rgb(8, 38, 26));
    frame(rgb(60, 220, 110), rgb(24, 110, 60));
    text("PERSON DETECTED", 160, 14, 2, rgb(150, 255, 170), rgb(4, 20, 12));
    sprite("HAPPY", 120, 36, 5);
    sprite("CHECK", 190, 92, 3);
    const nm = String(st.name || "?");
    const size = Math.max(1, Math.min(4, Math.floor(296 / (6 * Math.max(1, nm.length)))));
    text(nm, 160, 128 + (4 - size) * 4, size, rgb(255, 255, 255), rgb(10, 70, 40));
    const sc = Math.max(0, Math.min(1, Number(st.score) || 0));
    const filled = Math.floor(sc * 20 + 0.5);
    for (let i = 0; i < 20; i++) box(21 + i * 14, 174, 12, 14, i < filled ? rgb(80, 255, 120) : rgb(20, 70, 50));
    text("SIMILARITY " + sc.toFixed(2), 160, 198, 2, rgb(150, 255, 170));
    const f = Math.floor(now / 300), SX = [88, 226, 96], SY = [50, 44, 100];
    for (let i = 0; i < 3; i++) {
      const phase = (f + i) % 3;
      if (phase === 1) sprite("SPARK", SX[i] + 3, SY[i] + 3, 2);
      if (phase === 2) sprite("SPARK", SX[i], SY[i], 3);
    }
  },
  menu(st) {
    box(0, 0, 320, 240, rgb(14, 22, 48));
    frame(rgb(90, 150, 255), rgb(30, 60, 130));
    text("ENROLL PERSON", 160, 14, 2, rgb(170, 200, 255), rgb(4, 8, 20));
    const nm = String(st.name || "?");
    text(nm, 160, 52, nm.length <= 12 ? 4 : 2, rgb(255, 255, 255), rgb(10, 30, 70));
    text(st.enrolled ? "ENROLLED (" + st.samples + ")" : "EMPTY SLOT", 160, 106, 2, st.enrolled ? rgb(255, 210, 90) : rgb(120, 255, 160));
    text("LEFT/RIGHT: PERSON", 160, 146, 2, rgb(170, 200, 255));
    text("PRESS: START  UP: EXIT", 160, 168, 2, rgb(170, 200, 255));
    text("HOLD PRESS = DELETE", 160, 190, 2, rgb(255, 140, 140));
    if (!st.sd) text("NO SD CARD: NOT SAVED AT POWER-OFF", 160, 218, 1, rgb(255, 200, 80));
  },
  enrolling(st) {
    box(0, 0, 320, 240, rgb(14, 22, 48));
    frame(rgb(255, 200, 60), rgb(130, 90, 20));
    text("ENROLLING " + (st.name || ""), 160, 14, 2, rgb(255, 225, 140), rgb(30, 20, 4));
    sprite("CAM", 112, 50, 6);
    text("LOOK AT THE CAMERA", 160, 140, 2, rgb(255, 255, 255));
    text("TURN YOUR HEAD SLIGHTLY", 160, 162, 2, rgb(170, 200, 255));
    text("PRESS: CANCEL", 160, 216, 1, rgb(255, 140, 140));
    const of = st.of || 20, w = Math.floor(296 / of);
    for (let i = 0; i < of; i++) box(12 + i * w, 188, w - 2, 14, i < (st.n || 0) ? rgb(255, 200, 60) : rgb(50, 44, 24));
  },
  message(st) {
    const col = st.ok ? rgb(120, 255, 160) : rgb(255, 200, 80);
    box(0, 0, 320, 240, rgb(14, 22, 48));
    frame(col, rgb(30, 40, 70));
    text(st.l1 || "", 160, 90, 3, rgb(255, 255, 255), rgb(4, 8, 20));
    if (st.l2) text(st.l2, 160, 136, 2, col);
  },
};

function drawScreen() {
  const now = performance.now();
  const fn = SCREENS[screenState.screen];
  if (!fn) {
    box(0, 0, 320, 240, rgb(14, 22, 48));
    frame(rgb(70, 110, 220), rgb(30, 50, 120));
    text(online ? "WAITING FOR WIO" : "WIO OFFLINE", 160, 108, 2, rgb(170, 200, 255));
  } else {
    fn(screenState, now);
  }
  if (!online) {                                   // the Wio is not reporting: dim the last known screen
    cx.globalAlpha = 0.65; box(0, 0, 320, 240, rgb(8, 10, 20)); cx.globalAlpha = 1;
    if (fn) text("WIO OFFLINE", 160, 108, 3, rgb(255, 120, 130), rgb(20, 4, 8));
  }
  // connection light, top-right, same place as on the Wio
  box(304, 6, 10, 10, rgb(8, 10, 20));
  box(305, 7, 8, 8, online ? rgb(60, 220, 110) : rgb(255, 75, 92));
}

if (document.fonts && document.fonts.load) document.fonts.load("16px 'Press Start 2P'").then(drawScreen);
setInterval(drawScreen, 100);                      // the animations run at the same pace as on the Wio

/* ------------------------------------------------------------------ live stream */
function connect() {
  const es = new EventSource("/api/stream");
  es.addEventListener("hello", async (m) => {
    const s = JSON.parse(m.data);
    users = s.users; screenState = s.screen || {};
    setOnline(s.online, s.wio_ip);
    renderUsers();
    try { await loadHistory(); } catch (_) { /* keep what we have */ }
  });
  es.addEventListener("event", (m) => addEvent(JSON.parse(m.data)));
  es.addEventListener("users", (m) => { users = JSON.parse(m.data).users; renderUsers(); });
  es.addEventListener("screen", (m) => { screenState = JSON.parse(m.data); drawScreen(); });
  es.addEventListener("online", (m) => { const o = JSON.parse(m.data); setOnline(o.online, o.wio_ip); });
  es.addEventListener("cleared", () => { logEl.replaceChildren(); updateEmpty(); });
  es.addEventListener("resync", () => { es.close(); connect(); });
  es.onerror = () => setServerLost(true); // the browser reconnects by itself
}

renderUsers();
drawScreen();
updateEmpty();
if (document.fonts && document.fonts.load) document.fonts.load("10px 'Press Start 2P'").then(drawScreen);
connect();
