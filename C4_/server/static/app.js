"use strict";
/* Smart Lock web page: event log, Wio mirror placeholder, users. */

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

/* ------------------------------------------------------------------ Wio mirror
   Milestone M5 will draw the real pixel-art screens here. Until then the canvas
   shows the connection state and the name of the screen the Wio reports. */
let screenState = {};
const cv = $("screen");
const cx = cv.getContext("2d");

function drawScreen() {
  cx.imageSmoothingEnabled = false;
  cx.fillStyle = "#0E1630"; cx.fillRect(0, 0, 320, 240);
  cx.fillStyle = "#16224A"; cx.fillRect(8, 8, 304, 224);
  cx.strokeStyle = "#3A4D94"; cx.lineWidth = 4; cx.strokeRect(8, 8, 304, 224);
  cx.font = "10px 'Press Start 2P'"; cx.textAlign = "center"; cx.fillStyle = "#E8ECFF";
  cx.fillText(online ? "WIO CONNECTED" : "WIO OFFLINE", 160, 104);
  cx.fillStyle = "#8A96C8";
  cx.fillText(online ? (screenState.screen ? "SCREEN: " + String(screenState.screen).toUpperCase() : "") : "WAITING FOR WIO", 160, 128);
  cx.fillText("MIRROR COMES IN M5", 160, 196);
  // connection light, top-right, same place as on the Wio
  cx.fillStyle = online ? "#3CDC6E" : "#FF4B5C";
  cx.fillRect(320 - 8 - 8 - 6, 14, 8, 8);
}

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
