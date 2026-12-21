# C4 — Connectivity: "Smart Lock" plan

> Design document. The first implementation (M1-M4 and M6, M2 untested on hardware) was delivered on 21 Dec 2026: see `README_C4.md` for what runs today and section 7 below for the differences from this plan.
> **Language rule: everything is in English** — Wio screens, web page, event names, API, code, comments and logs.

**Status:** M1, M3, M4, M6 done and tested without hardware; M2 written, not yet tried on the board; M5, M7, M8 pending · **Date:** 21 Dec 2026
**Builds on:** `arduino/wio_face_id_en` (English standalone sketch, I2C link to the camera, recognition and SD storage already working).
**Camera firmware:** unchanged. Everything in this stage happens on the Wio and on the PC.

---

## 1. Goal

1. The Wio sends **events** (only changes, never repetitive logs) over Wi-Fi to an **HTTPS server** running on a PC.
2. The PC and the Wio join the same **phone hotspot**.
3. The Wio is controlled **only with the front 5-way joystick** (buttons A, B and C are no longer used).
4. Every Wio screen shows a small **connection light** in the top-right corner: green when connected to the server, red when not.
5. The PC serves a web page, **Smart Lock**, with three blocks: **Events**, **Wio Interface** (a view-only live mirror of the Wio screen) and **Users** (view, rename and delete enrolled users; the change reaches the Wio a few seconds later).

### Decisions (21 Dec 2026)

| Topic | Decision |
| --- | --- |
| Threshold control on the Wio | Left as it is for now; decided later (§6) |
| Web page role | **View only**, plus two actions: **rename** and **delete** users |
| Access | Anyone who opens the page on the hotspot (no password) |
| Enrollment | **Only on the Wio**, because the person must stand in front of the camera. No images are uploaded from the PC |
| Event history | **Always cleared**: on every server start, and with a **Clear log** button on the page |
| Heartbeat | Shown in the log (one line every 60 s) |
| Log line format | `<event_name> description`, e.g. `<person_recognized> ALAN recognized, similarity 0.61` |

```
            phone hotspot (Wi-Fi)
   ┌──────────────┐   HTTPS (JSON)   ┌────────────────────────────┐
   │ Wio Terminal │ ───────────────► │ PC: Smart Lock server      │
   │  + camera    │ ◄─────────────── │  - REST API for the Wio    │
   └──────────────┘  replies carry   │  - web page (3 blocks)     │
         ▲ I2C       pending renames  │  - live push to the browser│
   ┌─────┴────────┐                  └─────────────▲──────────────┘
   │ Grove Vision │                                │ HTTPS
   │ AI V2        │                          browser on the PC
   └──────────────┘                          (or any phone on the hotspot)
```

---

## 2. Changes on the Wio

### 2.1 Controls: joystick only

| Joystick input | Action |
| --- | --- |
| Left / Right | Previous / next window (wraps around) |
| Press (centre) | Run the action of the current window |
| Up / Down | Not used in the menu for now (reserved; see §6) |
| No input for **3 s** | Return to the **Detection** window |

Windows, in carousel order:

| # | Window | Press does |
| --- | --- | --- |
| 1 | **Detection** (home) | Nothing (the 4 states run here: Waiting for camera, No face, Unknown, Person detected) |
| 2 | **Enroll user** | Opens a user picker: left/right choose `User 1..8`, press starts sampling (~20 samples) |
| 3 | **Delete user** | Opens the same picker: press asks "Press again to confirm", second press deletes |
| 4 | **Threshold** | Shows the current value (how it is changed is still open, see §6) |
| 5 | **Network** | Shows Wi-Fi name, Wio IP, server address, last sync; press forces a reconnect |

Rules:
- The 3-second timeout applies to menu windows and pickers. **It does not interrupt sampling**: while 20 samples are being taken, the timeout is paused; a press cancels sampling.
- Recognition keeps running in the background while a menu window is open, so events are still sent.
- Every window has a short title and a hint line, e.g. `< ENROLL USER >` and `PRESS TO START`.

### 2.2 English UI and default names

- All texts in English (already done in `wio_face_id_en`).
- Default names change from `Person N` to **`User N`** (`User 1` … `User 8`).
- Names: ASCII, up to 15 characters, shown in upper case (font limitation).

### 2.3 Connection light

- An 8×8 px square in the top-right corner of **every** screen, drawn last so it stays on top.
- **Green:** last request to the server succeeded less than 15 s ago.
- **Red:** no Wi-Fi, server not found, TLS error, or last success older than 15 s.
- Optional third state, **amber:** Wi-Fi connected but server not reached yet.
- Only the light is redrawn when the state changes (no full-screen redraw).

### 2.4 Wi-Fi and server discovery

- Library: Seeed `rpcWiFi` (Wi-Fi runs on the Wio's RTL8720DN co-processor). **One-time step:** update the RTL8720DN firmware before first use.
- Hotspot name and password in a config block at the top of the sketch (`WIFI_SSID`, `WIFI_PASS`).
- **Finding the PC:** the hotspot gives the PC a different IP every time. Plan: the server broadcasts a small UDP beacon every 2 s (`SMARTLOCK <ip> <port>`); the Wio listens and learns the address. Fallback: a fixed `SERVER_HOST` in the config block.
- Reconnect automatically, with back-off (1 s, 2 s, 5 s, 10 s).

### 2.5 Sending events

- Events are queued in a **ring buffer** of 32 entries in RAM. If the server is unreachable, events wait; the oldest heartbeat is dropped first when full.
- Every event has `seq` (increasing number) and `t` (ms since boot; real time is added by the server on arrival).
- The Wio sends a **batch** of pending events in one `POST /api/events`. The server answers with the last `seq` it stored, so nothing is sent twice.
- If no event is pending, the Wio still sends `POST /api/sync` every **3 s** (this keeps the light green and is how renames arrive quickly). This sync is not shown in the event log.
- Network calls must not freeze the screen or the camera polling: short timeouts (2 s), one request at a time, never during sampling progress updates.

### 2.6 Events (names and contents)

| Event | Sent when | Fields |
| --- | --- | --- |
| `boot` | Wio starts | `users_enrolled`, `threshold`, `sd` |
| `camera_online` | Camera starts answering over I2C | `fps` |
| `camera_lost` | Camera stops answering or freezes 3 s | `reason`: `no_reply` / `frozen` |
| `heartbeat` | Every 60 s | `uptime_s`, `fps`, `screen`, `i2c_errors` |
| `face_appeared` | A face shows up after no face | — |
| `person_recognized` | Recognition confirms a user (3 vectors in a row) | `user`, `name`, `score`, `second_name`, `second_score` |
| `unknown_face` | An unenrolled face is confirmed | `score`, `closest_name` |
| `person_changed` | Another user replaces the current one | `from`, `to` |
| `face_left` | No face for 1.2 s | `name` (or `unknown`), `duration_s`, `avg_score`, `min_score` |
| `enroll_started` | Sampling starts | `user` |
| `enroll_done` | 20 samples taken | `user`, `samples` |
| `enroll_cancelled` | Sampling cancelled | `user`, `reason`: `button` / `timeout` / `no_camera` |
| `user_deleted` | A user is deleted (on the Wio, or a delete from the web was applied) | `user`, `name`, `source`: `wio` / `web` |
| `user_renamed` | A rename from the web was applied | `user`, `old_name`, `new_name` |
| `threshold_changed` | Threshold changed (final value) | `threshold` |
| `storage` | SD ready / missing / saved / load error | `status` |
| `screen_changed` | The visible Wio screen changes | `screen`, plus what it shows (`name`, `score`, `window`, `picker_user`, `progress`) — used only for the mirror |

Example line:

```json
{"seq":42,"t":183250,"ev":"person_recognized","user":1,"name":"Alan","score":0.61,"second_name":"User 3","second_score":0.22}
```

Not sent: images, embedding vectors (biometric data stays on the Wio).

### 2.7 Users: rename and delete from the web

- The Wio remains the **owner of the face templates**; the server only ever knows slot number, name, whether it is enrolled, and sample count.
- Enrollment is never started from the web: it needs the person in front of the camera, and no images are uploaded from the PC.
- Each `sync` / `events` reply may contain pending commands, e.g.
  `{"commands":[{"id":7,"op":"rename","user":2,"name":"Diego"},{"id":8,"op":"delete","user":5}]}`.
- **Rename:** the Wio applies it, saves it to the SD card, redraws the screen if that user is on it, and answers with `user_renamed`.
- **Delete:** the Wio erases the template and the name goes back to `User N`, saves to SD, and answers with `user_deleted` (`source: web`). If that user is on screen, the Wio returns to Detection.
- Commands carry an `id`; the Wio ignores an `id` it has already applied, so a repeated reply never deletes twice.
- **SD format change:** the current file `/fcdb.bin` (`FCDB0001`) stores no names. New format `FCDB0002` adds a 16-byte name per user. On boot the Wio reads `FCDB0001` files and upgrades them (names become `User N`), so existing enrollments survive.
- After `boot`, the Wio sends its full user list (`users_snapshot`) so the server starts in agreement.

---

## 3. Changes on the PC (server)

### 3.1 Stack

- **Python 3 + FastAPI + Uvicorn** with TLS, one process.
- **HTTPS** with a self-signed certificate created by a helper script (`make_cert.py`). The Wio pins this certificate (or its CA) so it only talks to this server.
- Listens on `0.0.0.0:8443`; a script adds the Windows Firewall rule.
- **Live updates to the browser:** Server-Sent Events (`/api/stream`) — one-way push, simple, works over HTTPS.
- **Storage:** SQLite file `smartlock.db` with three tables: `events` (log), `users` (slot, name, enrolled, samples) and `commands` (pending renames and deletes).
- **The event log is cleared on every server start** and with the page's **Clear log** button. Users and pending commands are kept (they mirror the Wio's SD card).
- Everything served locally: page, fonts and sprites are bundled, so it also works if the hotspot has no internet.

### 3.2 API

| Method and path | Used by | Purpose |
| --- | --- | --- |
| `POST /api/events` | Wio | Batch of events; reply = last stored `seq` + pending commands |
| `POST /api/sync` | Wio | Keep-alive every 3 s; reply = pending commands |
| `GET /api/users` | Web page | List of the 8 user slots |
| `PUT /api/users/{n}` | Web page | Rename user `n` (queued for the Wio) |
| `DELETE /api/users/{n}` | Web page | Delete user `n` (queued for the Wio) |
| `GET /api/events?limit=200` | Web page | Events since the last clear, on page load |
| `POST /api/log/clear` | Web page | **Clear log** button: empties the event log for every open page |
| `GET /api/stream` | Web page | Live push: new events, mirror state, user changes, Wio online/offline |

- The Wio authenticates with a shared **API token** in a header (set in the sketch config and in the server config), so other phones on the hotspot cannot post events.
- The web page has **no password**: anyone who opens it on the hotspot can view, rename, delete and clear the log (decision of 21 Dec).
- The server marks the Wio **online** if it heard from it in the last 15 s (same rule as the light).

### 3.3 Web page: "Smart Lock"

Layout:

```
┌──────────────────────────────────────────────────────────────┐
│  SMART LOCK                                    ● Wio online   │  navbar
├──────────────────────┬───────────────────────────────────────┤
│  EVENTS              │  WIO INTERFACE                         │
│                      │  ┌─────────────────────────────────┐  │
│  (live log,          │  │  mirror of the Wio screen        │  │
│   newest on top,     │  │  4:3 (320×240 scaled up)         │  │
│   full height,       │  └─────────────────────────────────┘  │
│   scrolls)           ├───────────────────────────────────────┤
│                      │  USERS                                 │
│                      │  [ User 1 ][ ALAN  ][ User 3 ][ User 4 ]│
│                      │  [ DIEGO  ][ User 6][ User 7 ][ User 8 ]│
└──────────────────────┴───────────────────────────────────────┘
```

**Events block (left, full height)**
- Header: title `EVENTS` and a **Clear log** button (asks "Clear all events?" before clearing). Clearing affects every open page.
- One line per event, newest on top, in the form **`<event_name> description`**, with the time in small grey text before it:

```
17:04:12  <person_recognized> ALAN recognized, similarity 0.61
17:04:26  <face_left> ALAN left after 14.6 s, average similarity 0.58
17:05:03  <unknown_face> Unknown face, closest DIEGO (0.22)
17:05:40  <camera_lost> Camera stopped answering (no reply)
17:06:00  <heartbeat> Alive 25 min, 4.8 fps, 0 I2C errors
17:07:15  <user_renamed> User 2 renamed to DIEGO
17:07:58  <user_deleted> User 5 deleted from the web
```

- Description templates, one per event:

| Event | Description |
| --- | --- |
| `boot` | `Wio started, {n} users enrolled, threshold {t}, SD {ok/missing}` |
| `camera_online` | `Camera connected, {fps} fps` |
| `camera_lost` | `Camera stopped answering ({no reply / frozen})` |
| `heartbeat` | `Alive {uptime}, {fps} fps, {i2c_errors} I2C errors` |
| `face_appeared` | `Face in front of the camera` |
| `person_recognized` | `{NAME} recognized, similarity {score}` |
| `unknown_face` | `Unknown face, closest {NAME} ({score})` |
| `person_changed` | `{FROM} replaced by {TO}` |
| `face_left` | `{NAME} left after {s} s, average similarity {avg}` |
| `enroll_started` | `Enrolling {NAME}` |
| `enroll_done` | `{NAME} enrolled with {samples} samples` |
| `enroll_cancelled` | `Enrollment of {NAME} cancelled ({reason})` |
| `user_deleted` | `{NAME} deleted from the {Wio / web}` |
| `user_renamed` | `User {n} renamed to {NEW}` (was `{OLD}`) |
| `threshold_changed` | `Threshold set to {t}` |
| `storage` | `SD card {ready / missing / saved / load error}` |

- Colours:

| Group | Events | Colour |
| --- | --- | --- |
| System events | `boot`, `camera_online`, `heartbeat`, `storage`, `enroll_*`, `user_deleted`, `user_renamed`, `threshold_changed` | **Green** |
| Camera lost | `camera_lost` | **Orange** |
| Presence and recognition | `face_appeared`, `person_recognized`, `person_changed`, `face_left` | **Dark blue** |
| Unknown face | `unknown_face` | **Red** |

- The event name inside `< >` takes the colour of its group; the description stays light so the log reads easily on the dark background.
- `heartbeat` **is shown** (one line every 60 s). `screen_changed` is not listed (it only drives the mirror).

**Wio Interface block (top right)**
- **View only:** it cannot control the Wio.
- A canvas with the Wio's 4:3 aspect ratio (320×240 drawn at 2× or 3×, pixel-perfect scaling).
- Redraws the **same pixel-art screens** as the Wio (same sprites, colours and texts), driven by `screen_changed` events, including menu windows, the picker and the enrollment progress bar.
- Same animations (blinking LED, scrolling stripes, sparkles) run in the browser.
- Same connection light in the top-right corner, reflecting whether the Wio is online.
- Sprites are exported from `arduino/wio_terminal/gen_sprites.py` to a JSON file, so Wio and web share one source.

**Users block (below the mirror)**
- 8 tiles in a 4×2 grid.
- **Not enrolled:** white tile, dark text, `User N`, flat (not clickable).
- **Enrolled:** green tile, white text, raised border so it looks like a button. Click → small dialog with:
  - a name field (15 characters max, ASCII) and **Save**;
  - a **Delete user** button, which asks "Delete NAME? The face template will be erased on the Wio." before sending.
- After an action, the tile shows a "pending" mark until the Wio confirms with `user_renamed` or `user_deleted` (normally within 3 s). A deleted user's tile turns white and reads `User N` again.
- If the Wio is offline, actions stay queued and are applied when it reconnects; the dialog says so.
- There is no "enroll" action on the web.
- The tiles update live when users are enrolled or deleted on the Wio.

**Style**
- Matches the Wio pixel-art look: dark navy background (`#0E1630`, from the Waiting screen), pixel font (bundled locally), hard 2 px shadows, 4 px two-colour frames, the same green (`#3CDC6E`), red and blue used on the Wio screens.
- Event colours above use the same palette.

---

## 4. Work plan (milestones)

| # | Milestone | Where | Done when |
| --- | --- | --- | --- |
| M1 | Server skeleton: HTTPS, cert script, SQLite, `/api/events`, `/api/sync`, token | PC | `curl` can post an event and see it stored |
| M2 | Wio Wi-Fi: RTL8720DN firmware update, hotspot join, UDP discovery, connection light | Wio | Light turns green with the server running, red when it stops |
| M3 | Wio events: ring buffer, batching, the event list of §2.6 | Wio | Events arrive once each, in order, after a disconnection too |
| M4 | Web page: navbar, 3-block layout, Events log (`<event> description`, colours), Clear log button, live stream | PC | Log updates live with the right colours and clears on button and on restart |
| M5 | Mirror: sprites JSON, canvas renderer, `screen_changed` | Both | Web mirror matches the Wio screen within ~1 s |
| M6 | Users: tiles, rename and delete dialog, pending commands, `FCDB0002`, `user_renamed` / `user_deleted` | Both | A rename or delete on the web reaches the Wio in ≤ 5 s and survives a reboot |
| M7 | Joystick-only UI: carousel, pickers, 3 s timeout, confirm on delete | Wio | All features usable without A/B/C |
| M8 | Test run: 30 min on the hotspot, unplug/replug server, walk out of range | Both | No freezes, no lost events, light always correct |

Suggested order: M1 → M2 → M3 → M4 → M7 → M5 → M6 → M8 (the joystick UI before the mirror, so the mirror copies the final screens).

---

## 5. Risks

| Risk | Impact | Mitigation |
| --- | --- | --- |
| **Phone hotspot blocks device-to-device traffic** (client isolation, some phones do this) | Wio cannot reach the PC at all | Test on day one with `ping`; if blocked, use another phone, or let the PC create the hotspot instead |
| HTTPS on the Wio (TLS handshake time, RAM) | Slow requests, UI stutter | Keep-alive connection, pinned self-signed cert, 2 s timeouts, batching |
| `rpcWiFi` calls block | Screen or camera polling freezes | One short request at a time, between camera polls; measure loop time |
| RTL8720DN firmware out of date | Wi-Fi library does not work | One-time firmware update (documented step) |
| PC IP changes on every hotspot session | Wio loses the server | UDP discovery beacon; fixed IP as fallback |
| Wio RAM (192 KB) | Out-of-memory with TLS + database + UI | Measure free RAM after Wi-Fi start; ring buffer kept small |
| Windows Firewall blocks port 8443 / UDP beacon | Nothing connects | Firewall rule script; checklist |
| Privacy: names + times = attendance log | Personal data on the PC | Local only, no cloud; log cleared on every start and with the button; no images or vectors ever sent |
| No password on the page | Anyone on the hotspot can rename or delete users | Accepted for now: the hotspot itself is password-protected; delete asks for confirmation |

---

## 6. Open questions

1. **Threshold (deferred):** with only left/right/press, how is it changed? Options: (a) up/down inside the Threshold window, (b) press cycles through preset values, (c) from the web page. To be decided later; the Threshold window shows the value meanwhile.

The other questions were answered on 21 Dec 2026 (see "Decisions" in §1).

---

## 7. Implementation notes (differences from the plan)

| Topic | What was built |
| --- | --- |
| Server ports | HTTPS on 8443 as planned, plus plain HTTP on 8080 (debugging and fallback; `SMARTLOCK_HTTP_PORT=0` disables it). Extra endpoint `GET /api/state`. |
| Certificate | A private CA is created once (`make_cert.py`); only its public certificate is pinned in the Wio (`server_ca.h`). At every start the server issues a certificate with the PC's current IP addresses, because the hotspot changes the IP. Validity starts in 1970 because the Wio has no real-time clock. |
| TLS test modes | `SMARTLOCK_TLS` 2 = pinned CA (default), 1 = HTTPS without checking, 0 = plain HTTP. Only 2 is secure; 0 and 1 exist to tell TLS problems from network problems on the real board. |
| Batches | Each request carries a random `boot` id and `now` (Wio milliseconds) so the server can order events and place them in time after an outage; the reply carries `ack` and `commands`. |
| Users | The Wio sends a hidden `users_snapshot` event after boot, after any change, and when the server link comes back. The page builds the tiles from it. |
| Commands | Each has an `id`. The Wio confirms it with an `applied` list in its next request and with `cmd` in the `user_renamed` / `user_deleted` event, and remembers the last 4 ids so a repeat is never applied twice. A newer command for the same user replaces an older unapplied one. |
| Names | 1-15 characters from letters, digits, space, `.`, `_`, `-`. A user deleted on the Wio or on the web goes back to `User N`. |
| Light | Two states (green / red). The amber state of section 2.3 is not used. |
| Connecting | The Wio only opens a connection when a beacon has been heard (or `SERVER_HOST` is set): a connect to a PC that is off would freeze the screen for seconds. Requests have a 1.5 s limit and the TLS connect a 4 s limit. |
| Controls | Unchanged until M7: buttons A/B/C for enrollment, joystick up/down for the threshold. |
