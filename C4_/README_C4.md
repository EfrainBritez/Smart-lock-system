# C4 - Connectivity: Smart Lock (setup and use)

The Wio Terminal sends **events** over Wi-Fi to a small **HTTPS server** on your PC. The PC shows them in a web page called **Smart Lock** and lets you rename or delete enrolled users. No image and no embedding vector ever leaves the Wio.

```
C4_/
  PLAN_C4_Connectivity.md   design and milestones
  README_C4.md              this file
  server/                   PC side (Python)
  wio_smartlock/            Wio side (Arduino sketch)
```

## What works in this version

| Milestone | Status |
| --- | --- |
| M1 Server: HTTPS, SQLite, `/api/events`, `/api/sync`, token, beacon | done, tested with a simulated Wio |
| M2 Wio Wi-Fi + connection light + server discovery | done, works on the real board (plain HTTP, iPhone hotspot) |
| M3 Event queue, batches, all events of the plan | done |
| M4 Web page: events log (colours, `<event> description`), Clear log, live push | done |
| M5 "Wio Interface": the page changes state with the Wio, same screens and sprites (view only) | done (not a live video: the Wio sends only the screen name, the person name and the score) |
| M6 Users: rename and delete from the web, names stored on the SD card (`FCDB0002`) | done |
| M7 Joystick-only controls (the three top buttons are not used any more) | done, see below |
| M8 30-minute test on the hotspot | pending |

### Wio controls (5-way joystick only)

| Where | Action |
| --- | --- |
| Detection screen | **PRESS** = open the enrollment menu; **UP / DOWN** = threshold +0.01 / -0.01 |
| Enrollment menu | **LEFT / RIGHT** = choose person (1..8); **PRESS** = start enrollment; **HOLD PRESS 1.5 s** = delete that person; **UP / DOWN** = exit |
| Enrollment menu, no input for 3 s | back to the Detection screen |
| While enrolling | **PRESS** or **UP** = cancel |

The three buttons on top of the Wio (A, B, C) are not read any more, so the Wio can stay inside a case.

**Web "Wio Interface" panel.** The Wio sends a small hidden event `screen_changed` every time its screen changes (`waiting`, `no_face`, `known` with name and score, `unknown` with score, `menu`, `enrolling` with progress, `message`). The page draws that screen again with the same sprites (`static/sprites.js` is generated from the sketch) and the same animations. If the Wio goes offline, the last screen is dimmed and marked WIO OFFLINE.

## One-time setup

### 1. PC (folder `C4_/server`)

```
pip install -r requirements.txt
```

**Simple mode (default): plain HTTP on port 8080, no certificates.** The Wio and the web page both use `http://<PC address>:8080`. This is meant for a demo on a private hotspot: the traffic (events and the token) is not encrypted. `token.txt` must match `API_TOKEN` in `wio_smartlock/secrets.h`; `python make_cert.py` creates the token and writes it into `secrets.h` (it also makes the certificates, which simple mode does not use).

*Optional secure mode:* start the server with the environment variable `SMARTLOCK_HTTPS=1` (adds HTTPS on 8443) and build the Wio with `#define SMARTLOCK_TLS 2`.

Then, **once, as administrator**, double-click `open_firewall_windows.bat` (opens TCP 8080 and 8443; simple mode only needs 8080).

### 2. Phone hotspot

- Turn on the hotspot of the phone (name `Pixel7`, already written in `secrets.h`).
- Use the **2.4 GHz** band ("Extend compatibility" on a Pixel) and **WPA2-Personal** security (not WPA3). Keep the hotspot screen open while the Wio joins, and disable "turn off hotspot automatically".
- Join the **PC** to the same hotspot.

### 3. Wio Terminal

1. **Update the RTL8720DN Wi-Fi firmware** (one time). In PowerShell, with the Wio connected and on:
   ```
   cd ~
   git clone https://github.com/Seeed-Studio/ambd_flash_tool
   cd ambd_flash_tool
   .\ambd_flash_tool.exe erase      # first time only; do not close the window
   .\ambd_flash_tool.exe flash
   ```
2. Arduino IDE: board package **Seeed SAMD Boards 1.8.1 or newer**, board "Seeed Wio Terminal".
3. Libraries (Library Manager): `Seeed_Arduino_rpcWiFi`, `Seeed_Arduino_rpcUnified`, `Seeed_Arduino_mbedtls`, `Seeed_Arduino_FS`, `Seeed_Arduino_SFUD`, `Seeed_Arduino_LCD` (TFT_eSPI).
4. Open `wio_smartlock/wio_smartlock.ino` and upload. Keep `secrets.h` and `server_ca.h` in the same folder.

Source of the firmware and library steps: Seeed wiki, "Wio Terminal Network Overview".

## Every day

1. Phone: hotspot on. PC: joined to it.
2. PC: double-click `server/run_server.bat` (or `python server.py`).
3. Power the Wio (it joins the hotspot by itself and finds the PC through a UDP beacon).
4. Browser on the PC: `http://localhost:8080`. Another phone on the hotspot can use `http://<PC address>:8080`; the server prints its addresses when it starts.

The connection light (top-right of every Wio screen) is **green** when the server answered in the last 15 seconds, **red** otherwise.

## Try the server without the Wio

```
python server.py            # terminal 1
python simulate_wio.py      # terminal 2: a fake Wio sends events, applies rename/delete
python selftest.py          # automatic check of the whole API (21 checks)
```

## If something does not work

**First, test the Wi-Fi alone.** Upload `wifi_test/wifi_test.ino` (it has its own copy of `secrets.h`, git-ignored). It does not touch the camera. It scans, joins, listens for the PC beacon and opens a TCP connection to the server, and prints PASS or FAIL with the likely cause for each step. When it says "Wi-Fi is fine", go back to `wio_smartlock`.

**Why the Wio paused.** `WiFi.begin()` of the Seeed library blocks until the join succeeds or fails, and a failure was measured at about 80 s. `wio_smartlock` therefore scans first and calls `WiFi.begin()` only if the hotspot is visible, only while the Detection screen shows no face, and 4 s after boot at the earliest. If the hotspot is not visible it scans again after 15 s, 30 s, 60 s, then every 120 s. If the join fails it waits 2 min, 5 min, then 10 min. To check that the recognition is fast again, remove the `//` from the line `// #define SMARTLOCK_NET 0` near the top of `wio_smartlock.ino` (no Wi-Fi at all).

Open the Arduino Serial Monitor at 115200 baud. All network lines start with `NET:`.

| You see | Meaning and fix |
| --- | --- |
| `Wi-Fi join failed, next try in ...` | Hotspot off, 5 GHz band or WPA3 security, wrong name or password in `secrets.h`, or the RTL8720DN firmware is old. The sketch prints a scan of the networks once; run `wifi_test` (below) to see which. |
| `Wi-Fi connected` but no `server found` | The beacon does not arrive. Firewall rule missing, or the phone isolates clients. Set `SERVER_HOST` (the PC address printed by the server) at the top of the sketch as a fallback. |
| `request failed (no reply)` repeating | TLS handshake or connection failed. Server not running, port blocked, or the certificate is not the one in `server_ca.h` (see the TLS modes below). |
| `401 bad token` | `API_TOKEN` in `secrets.h` differs from `server/token.txt`. Run `python make_cert.py` and upload again. |
| Light stays red, page says "Wio offline" | Same as above; also check that PC and Wio are on the same hotspot. |

**Test modes for the TLS link.** If HTTPS does not work on the board, find out whether the problem is TLS or the network by removing the `//` of `// #define SMARTLOCK_TLS 2` near the top of `wio_smartlock.ino` (needs `SMARTLOCK_HTTPS=1` on the server). The default, 0, is plain HTTP.

`NET: ok=... failed=... longest request=... ms` is printed every minute. If `longest request` is large (several hundred ms) the screen animation pauses that long each time; tell me the numbers.

## Privacy and git

- `wio_smartlock/secrets.h` (hotspot password, token) and `server/certs/`, `server/token.txt`, `server/smartlock.db` are listed in `C4_/.gitignore`. **Never commit them.**
- `wio_smartlock/server_ca.h` is a public certificate and can be committed.
- The event log is emptied every time the server starts and with the **Clear log** button. The page has no password: anyone on the hotspot can open it, rename or delete users and clear the log.
- Enrollment is done only on the Wio, in front of the camera.
