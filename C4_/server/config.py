"""Smart Lock server settings.

Every value can be overridden with an environment variable of the same name
prefixed with SMARTLOCK_ (for example SMARTLOCK_HTTPS_PORT=9443).
"""
import os
from pathlib import Path

HERE = Path(__file__).resolve().parent


def _int(name, default):
    return int(os.environ.get("SMARTLOCK_" + name, default))


# HTTPS port: browser and Wio (pinned certificate).
HTTPS_PORT = _int("HTTPS_PORT", 8443)
# Plain-HTTP port, for debugging and as a fallback if TLS does not work on the Wio.
# Set to 0 to disable it.
HTTP_PORT = _int("HTTP_PORT", 8080)
# UDP port of the discovery beacon ("SMARTLOCK <ip> <https_port> <http_port>").
BEACON_PORT = _int("BEACON_PORT", 47474)
BEACON_PERIOD_S = 2.0

# The Wio is "online" if it was heard from in the last ONLINE_WINDOW_S seconds
# (same rule as the connection light on the Wio).
ONLINE_WINDOW_S = 15

NUM_USERS = 8
NAME_MAX = 15
MAX_LOG_ROWS = 5000

DB_FILE = HERE / "smartlock.db"
TOKEN_FILE = HERE / "token.txt"
CERT_DIR = HERE / "certs"
STATIC_DIR = HERE / "static"
WIO_SKETCH_DIR = HERE.parent / "wio_smartlock"
