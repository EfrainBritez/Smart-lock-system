// Copy of this file is secrets.h (created by server/make_cert.py if missing).
// secrets.h holds private values and must NEVER be committed to git.
#pragma once

#define WIFI_SSID  "YOUR_HOTSPOT_NAME"
#define WIFI_PASS  "YOUR_HOTSPOT_PASSWORD"

// Shared secret between the Wio and the server. make_cert.py fills it in.
#define API_TOKEN  "CHANGE_ME_TOKEN"
