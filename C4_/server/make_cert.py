"""One-time setup for the Smart Lock server.

Run once on the PC:   python make_cert.py

It
  1. creates the private CA (certs/ca.pem, certs/ca.key) if missing,
  2. creates the shared API token (token.txt) if missing,
  3. writes the CA certificate for the Wio  -> ../wio_smartlock/server_ca.h
  4. fills the token into                    -> ../wio_smartlock/secrets.h

It never prints the token or any password. Re-running it is safe: existing
files are kept, so the Wio does not need to be re-flashed.
"""
import secrets
import sys

import certs
import config

PLACEHOLDER = "CHANGE_ME_TOKEN"


def main():
    created = certs.ensure_ca(config.CERT_DIR)
    print("CA certificate:", "created" if created else "already exists")

    if config.TOKEN_FILE.exists() and config.TOKEN_FILE.read_text().strip():
        token = config.TOKEN_FILE.read_text().strip()
        print("API token: already exists (token.txt)")
    else:
        token = secrets.token_urlsafe(24)
        config.TOKEN_FILE.write_text(token + "\n")
        print("API token: created (token.txt)")

    sketch = config.WIO_SKETCH_DIR
    sketch.mkdir(parents=True, exist_ok=True)
    certs.ca_as_c_header(config.CERT_DIR / "ca.pem", sketch / "server_ca.h")
    print("Wrote", sketch / "server_ca.h")

    secrets_h = sketch / "secrets.h"
    example = sketch / "secrets.example.h"
    if not secrets_h.exists():
        if not example.exists():
            print("ERROR: secrets.h and secrets.example.h are both missing in", sketch)
            return 1
        secrets_h.write_text(example.read_text())
        print("Created secrets.h from secrets.example.h - edit WIFI_SSID / WIFI_PASS in it.")
    text = secrets_h.read_text()
    if PLACEHOLDER in text:
        secrets_h.write_text(text.replace(PLACEHOLDER, token))
        print("Token written into secrets.h")
    elif token not in text:
        print("WARNING: secrets.h has an API_TOKEN that differs from token.txt.")
        print("         Put the same value in both, or delete token.txt and re-run.")
        return 1
    else:
        print("secrets.h already has the right token")
    print("\nDone. Next: open_firewall_windows.bat (as administrator), then run_server.bat")
    return 0


if __name__ == "__main__":
    sys.exit(main())
