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
| M2 Wio Wi-Fi + connection light + server discovery | done, **not yet tried on the real board** |
| M3 Event queue, batches, all events of the plan | done, tested on a PC with a fake camera |
| M4 Web page: events log (colours, `<event> description`), Clear log, live push | done |
| M6 Users: rename and delete from the web, names stored on the SD card (`FCDB0002`) | done |
| M5 Live mirror of the Wio screen | next (the canvas is a placeholder) |
| M7 Joystick-only menu (no A/B/C), 3 s timeout, Network window | next |
| M8 30-minute test on the hotspot | after M5 and M7 |

Until M7, the Wio keeps its current controls (A/B/C buttons for enrollment, joystick up/down for the threshold).

## One-time setup

### 1. PC (folder `C4_/server`)

```
pip install -r requirements.txt
python make_cert.py
```

`make_cert.py` creates a private certificate authority and a token. It writes `wio_smartlock/server_ca.h` (public CA certificate) and puts the token into `wio_smartlock/secrets.h`. Run it once; running it again changes nothing.

Then, **once, as administrator**, double-click `open_firewall_windows.bat` (opens TCP 8443 and 8080).

### 2. Phone hotspot

- Turn on the hotspot of the phone (name `Pixel7`, already written in `secrets.h`).
- Prefer the 2.4 GHz band ("extended compatibility" on a Pixel).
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
4. Browser on the PC: `https://localhost:8443` (accept the certificate warning once). Another phone on the hotspot can use `https://<PC address>:8443`; the server prints its addresses when it starts.

The connection light (top-right of every Wio screen) is **green** when the server answered in the last 15 seconds, **red** otherwise.

## Try the server without the Wio

```
python server.py            # terminal 1
python simulate_wio.py      # terminal 2: a fake Wio sends events, applies rename/delete
python selftest.py          # automatic check of the whole API (21 checks)
```

## If something does not work

Open the Arduino Serial Monitor at 115200 baud. All network lines start with `NET:`.

| You see | Meaning and fix |
| --- | --- |
| `Wi-Fi join timed out` | Hotspot off, wrong name or password in `secrets.h`, or the RTL8720DN firmware is old. |
| `Wi-Fi connected` but no `server found` | The beacon does not arrive. Firewall rule missing, or the phone isolates clients. Set `SERVER_HOST` (the PC address printed by the server) at the top of the sketch as a fallback. |
| `request failed (no reply)` repeating | TLS handshake or connection failed. Server not running, port blocked, or the certificate is not the one in `server_ca.h` (see the TLS modes below). |
| `401 bad token` | `API_TOKEN` in `secrets.h` differs from `server/token.txt`. Run `python make_cert.py` and upload again. |
| Light stays red, page says "Wio offline" | Same as above; also check that PC and Wio are on the same hotspot. |

**Test modes for the TLS link.** If HTTPS does not work on the board, find out whether the problem is TLS or the network by building with `#define SMARTLOCK_TLS 1` (HTTPS without checking the certificate) or `0` (plain HTTP on port 8080) at the top of `wio_smartlock.ino`. Mode 2 (default) is the secure one; use 0 and 1 only to diagnose, and go back to 2.

`NET: ok=... failed=... longest request=... ms` is printed every minute. If `longest request` is large (several hundred ms) the screen animation pauses that long each time; tell me the numbers.

## Privacy and git

- `wio_smartlock/secrets.h` (hotspot password, token) and `server/certs/`, `server/token.txt`, `server/smartlock.db` are listed in `C4_/.gitignore`. **Never commit them.**
- `wio_smartlock/server_ca.h` is a public certificate and can be committed.
- The event log is emptied every time the server starts and with the **Clear log** button. The page has no password: anyone on the hotspot can open it, rename or delete users and clear the log.
- Enrollment is done only on the Wio, in front of the camera.
