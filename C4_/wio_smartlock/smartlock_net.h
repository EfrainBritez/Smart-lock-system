// Wi-Fi link to the Smart Lock server: join the hotspot, find the PC, send events, sync, commands.
// Included by wio_smartlock.ino AFTER the event queue and these hooks are declared:
//   static EventQueue eq;
//   static int  buildSnapshot(char *out, int max, uint32_t seq, uint32_t t);
//   static void onServerCommand(const SrvCmd *c);
//   static bool netMayConnect();            // false while a blocking connect would hurt (sampling)
#pragma once
#include <rpcWiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiUdp.h>
#include "secrets.h"
#if __has_include("server_ca.h")
#include "server_ca.h"
#else
#error "server_ca.h is missing. On the PC run: python make_cert.py (folder C4_/server), then rebuild."
#endif

// ---------------------------------------------------------------------- configuration
#ifndef SMARTLOCK_TLS
#define SMARTLOCK_TLS 2        // 2 = HTTPS, certificate pinned to our CA   (default)
                               // 1 = HTTPS, certificate NOT checked        (only to test the link)
                               // 0 = plain HTTP on SERVER_HTTP_PORT        (only to test the link)
#endif
#ifndef SERVER_HOST
#define SERVER_HOST ""         // fixed server IP, used only if no beacon is heard (e.g. "192.168.43.10")
#endif
#ifndef SERVER_HTTPS_PORT
#define SERVER_HTTPS_PORT 8443
#endif
#ifndef SERVER_HTTP_PORT
#define SERVER_HTTP_PORT 8080
#endif
#ifndef BEACON_PORT
#define BEACON_PORT 47474
#endif
#ifndef SYNC_MS
#define SYNC_MS 3000  // keep-alive / rename delivery
#endif
#ifndef EVENT_MIN_MS
#define EVENT_MIN_MS 300   // minimum gap between two event batches
#endif
#ifndef LIGHT_OK_MS
#define LIGHT_OK_MS 15000 // the light stays green this long after the last good reply
#endif
#ifndef WIFI_JOIN_MS
#define WIFI_JOIN_MS 15000
#endif
#ifndef BEACON_WAIT_MS
#define BEACON_WAIT_MS 6000  // wait this long for a beacon before using SERVER_HOST
#endif
#ifndef HTTP_TIMEOUT_MS
#define HTTP_TIMEOUT_MS 1500
#endif
#ifndef CONNECT_MS
#define CONNECT_MS 4000
#endif

static const uint16_t NET_BACKOFF_MS[] = {1000, 2000, 5000, 10000};

// ---------------------------------------------------------------------- state
enum NetPhase : uint8_t { NP_WIFI_OFF = 0, NP_WIFI_JOINING, NP_DISCOVER, NP_READY };

#if SMARTLOCK_TLS
// The library's default handshake timeout is 120 s; shorten it so an unreachable PC cannot freeze the Wio.
class SmartClient : public WiFiClientSecure {
 public:
  void setConnectMs(int ms) { _timeout = ms; }
};
#else
class SmartClient : public WiFiClient {
 public:
  void setConnectMs(int) {}
};
#endif

static SmartClient netClient;
static WiFiUDP beaconUdp;
static bool beaconOpen = false;
static bool radioStarted = false;

static NetPhase netPhase = NP_WIFI_OFF;
static uint32_t netSince = 0, netNextTry = 0, beaconPollMs = 0;
static uint8_t netBackoff = 0, netFails = 0;
static bool netOpenOk = false;                 // TCP/TLS connection currently open
static char srvIp[16] = "";
static uint16_t srvTlsPort = SERVER_HTTPS_PORT, srvHttpPort = SERVER_HTTP_PORT;
static uint32_t lastOkMs = 0, lastSyncMs = 0, lastSendMs = 0;
static bool everOk = false;
static uint32_t bootId = 0;
static uint32_t netMaxBlockMs = 0, netReqOk = 0, netReqFail = 0;
static uint32_t appliedIds[CMD_MAX * 2];
static uint8_t appliedN = 0;

static char netBody[3000];
static char netResp[800];

static void netLog(const char *msg) { Serial.print("NET: "); Serial.println(msg); }

// ---------------------------------------------------------------------- helpers
static bool netLightOn(uint32_t now) { return everOk && (now - lastOkMs) < LIGHT_OK_MS; }

static uint16_t netPort() {
#if SMARTLOCK_TLS
  return srvTlsPort;
#else
  return srvHttpPort;
#endif
}

static void netClose() {
  netClient.stop();
  netOpenOk = false;
}

static void netFailed(uint32_t now, const char *why) {
  netClose();
  netReqFail++;
  if (netFails < 250) netFails++;
  uint8_t i = netBackoff < 3 ? netBackoff : 3;
  netNextTry = now + NET_BACKOFF_MS[i];
  if (netBackoff < 3) netBackoff++;
  Serial.print("NET: request failed ("); Serial.print(why); Serial.print("), fails="); Serial.println((int)netFails);
  if (netFails >= 3) {            // the PC may have a new address: listen for the beacon again
    srvIp[0] = 0;
    netPhase = NP_DISCOVER;
    netSince = now;
  }
}

static bool netOpen() {
  netClose();
  netClient.setConnectMs(CONNECT_MS);
#if SMARTLOCK_TLS == 2
  netClient.setCACert(SERVER_CA_PEM);
#endif
  if (!netClient.connect(srvIp, netPort())) return false;
  netOpenOk = true;
  return true;
}

static bool netWriteAll(const char *p, int n) {
  while (n > 0) {
    int c = n > 512 ? 512 : n;
    size_t w = netClient.write((const uint8_t *)p, c);
    if (w == 0) return false;
    p += w;
    n -= (int)w;
  }
  return true;
}

// Reads one line (without CR/LF) into `line`; false on timeout or a closed connection.
static bool netReadLine(char *line, int max, uint32_t deadline) {
  int n = 0;
  while ((int32_t)(deadline - millis()) > 0) {
    if (netClient.available() > 0) {
      int c = netClient.read();
      if (c < 0) return false;
      if (c == '\n') { line[n] = 0; return true; }
      if (c != '\r' && n < max - 1) line[n++] = (char)c;
    } else {
      if (!netClient.connected()) return false;       // the server closed the connection
      delay(1);
    }
  }
  return false;
}

static bool startsWithNoCase(const char *s, const char *prefix) {
  for (; *prefix; s++, prefix++) {
    char a = *s, b = *prefix;
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    if (a != b) return false;
  }
  return true;
}

// POST `body` to `path`. Returns the HTTP status (200, 401, ...) or -1 on an I/O error.
// The reply body ends up in netResp.
static int netPost(const char *path, const char *body, int blen) {
  if (!netOpenOk && !netOpen()) return -1;
  char hdr[256];
  int h = snprintf(hdr, sizeof(hdr),
                   "POST %s HTTP/1.1\r\nHost: %s\r\nX-Token: %s\r\nContent-Type: application/json\r\n"
                   "Content-Length: %d\r\nConnection: keep-alive\r\n\r\n",
                   path, srvIp, API_TOKEN, blen);
  if (!netWriteAll(hdr, h) || !netWriteAll(body, blen)) return -1;

  uint32_t deadline = millis() + HTTP_TIMEOUT_MS;
  char line[96];
  if (!netReadLine(line, sizeof(line), deadline)) return -1;       // "HTTP/1.1 200 OK"
  int status = -1;
  const char *sp = strchr(line, ' ');
  if (sp) status = atoi(sp + 1);
  int clen = 0;
  bool close = false;
  for (;;) {
    if (!netReadLine(line, sizeof(line), deadline)) return -1;
    if (line[0] == 0) break;                                       // end of headers
    if (startsWithNoCase(line, "content-length:")) clen = atoi(line + 15);
    else if (startsWithNoCase(line, "connection:") && strstr(line, "close")) close = true;
  }
  int n = 0;
  while (n < clen && (int32_t)(deadline - millis()) > 0) {
    if (netClient.available() > 0) {
      int c = netClient.read();
      if (c < 0) break;
      if (n < (int)sizeof(netResp) - 1) netResp[n++] = (char)c;
      else n++;                                                    // too long: counted, not stored
    } else {
      if (!netClient.connected()) break;
      delay(1);
    }
  }
  if (n < clen) return -1;
  netResp[n < (int)sizeof(netResp) - 1 ? n : (int)sizeof(netResp) - 1] = 0;
  if (close) netClose();
  return status;
}

// ---------------------------------------------------------------------- one exchange with the server
static int addStr(char *buf, int len, int cap, const char *s) {
  int n = (int)strlen(s);
  if (len + n >= cap) return -1;
  memcpy(buf + len, s, n);
  buf[len + n] = 0;
  return len + n;
}

// kind: true = batch of events, false = plain sync. Returns true when the server answered 200.
static bool netExchange(uint32_t now, bool withEvents) {
  char tmp[700];
  int len = snprintf(netBody, sizeof(netBody), "{\"boot\":%lu,\"now\":%lu,\"applied\":[",
                     (unsigned long)bootId, (unsigned long)now);
  for (int i = 0; i < appliedN; i++) {
    len += snprintf(netBody + len, sizeof(netBody) - len, "%s%lu", i ? "," : "", (unsigned long)appliedIds[i]);
  }
  len += snprintf(netBody + len, sizeof(netBody) - len, "]");
  int sent = 0;
  if (withEvents) {
    len = addStr(netBody, len, sizeof(netBody), ",\"events\":[");
    uint32_t after = eq.acked;
    for (;;) {
      EqSlot *s = eq_next(&eq, after);
      if (!s) break;
      const char *js = s->json;
      if (s->kind == EK_SNAPSHOT) { buildSnapshot(tmp, sizeof(tmp), s->seq, s->t); js = tmp; }
      int need = (int)strlen(js) + 4;
      if (len + need + 4 >= (int)sizeof(netBody)) break;          // batch full: the rest goes next time
      if (sent) netBody[len++] = ',';
      len = addStr(netBody, len, sizeof(netBody), js);
      after = s->seq;
      sent++;
      if (sent >= 12) break;
    }
    len = addStr(netBody, len, sizeof(netBody), "]");
  }
  len = addStr(netBody, len, sizeof(netBody), "}");
  if (len < 0) return false;

  uint32_t t0 = millis();
  int status = netPost(withEvents ? "/api/events" : "/api/sync", netBody, len);
  uint32_t took = millis() - t0;
  if (took > netMaxBlockMs) netMaxBlockMs = took;
  if (status == 401) { netFailed(now, "401 bad token: check API_TOKEN in secrets.h"); return false; }
  if (status != 200) { netFailed(now, status < 0 ? "no reply" : "http error"); return false; }

  long ack = 0;
  if (js_int(netResp, "ack", &ack) && ack > 0) eq_ack(&eq, (uint32_t)ack);
  appliedN = 0;                                  // the server has seen the confirmations
  netFails = 0;
  netBackoff = 0;
  netReqOk++;
  if (!everOk || (now - lastOkMs) >= LIGHT_OK_MS) {
    netLog("server connected");
    if (!eq_has_kind(&eq, EK_SNAPSHOT)) eq_push(&eq, EK_SNAPSHOT, now, "users_snapshot", NULL);
  }
  everOk = true;
  lastOkMs = millis();

  SrvCmd cmds[CMD_MAX];
  int nc = parse_commands(netResp, cmds, CMD_MAX);
  for (int i = 0; i < nc; i++) onServerCommand(&cmds[i]);
  return true;
}

// Remember a command id so the next request confirms it to the server.
static void netConfirmCommand(uint32_t id) {
  if (appliedN < sizeof(appliedIds) / sizeof(appliedIds[0])) appliedIds[appliedN++] = id;
}

// ---------------------------------------------------------------------- discovery beacon
static bool parseBeacon(const char *msg) {
  // "SMARTLOCK 192.168.43.10 8443 8080"
  if (strncmp(msg, "SMARTLOCK ", 10) != 0) return false;
  char ip[20];
  unsigned tls = 0, http = 0;
  if (sscanf(msg + 10, "%15s %u %u", ip, &tls, &http) < 1) return false;
  for (const char *p = ip; *p; p++) if (!((*p >= '0' && *p <= '9') || *p == '.')) return false;
  if (strcmp(ip, srvIp) != 0) {
    strncpy(srvIp, ip, sizeof(srvIp) - 1);
    srvIp[sizeof(srvIp) - 1] = 0;
    netClose();
    Serial.print("NET: server found at "); Serial.println(srvIp);
  }
  if (tls) srvTlsPort = (uint16_t)tls;
  if (http) srvHttpPort = (uint16_t)http;
  return true;
}

static bool pollBeacon() {
  bool got = false;
  int n;
  while (beaconOpen && (n = beaconUdp.parsePacket()) > 0) {
    char msg[64];
    int r = beaconUdp.read((unsigned char *)msg, sizeof(msg) - 1);
    if (r <= 0) break;
    msg[r] = 0;
    if (parseBeacon(msg)) got = true;
  }
  return got;
}

// ---------------------------------------------------------------------- state machine
static void netBegin() {
  bootId = (uint32_t)micros() ^ ((uint32_t)millis() << 12) ^ 0x5A17u;
  bootId &= 0x7FFFFFFF;
  if (bootId == 0) bootId = 1;
  eq_init(&eq);                                  // the radio itself is started later, in netStep()
}

// Call from loop(). Does at most one request per call.
static void netStep(uint32_t now) {
  switch (netPhase) {
    case NP_WIFI_OFF:
      if ((int32_t)(now - netNextTry) < 0) return;
      if (!radioStarted) {                       // first use: wake the RTL8720DN radio
        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
        delay(100);
        radioStarted = true;
      }
      Serial.print("NET: joining Wi-Fi \""); Serial.print(WIFI_SSID); Serial.println("\"");
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      netPhase = NP_WIFI_JOINING;
      netSince = now;
      return;

    case NP_WIFI_JOINING:
      if (WiFi.status() == WL_CONNECTED) {
        Serial.print("NET: Wi-Fi connected, IP "); Serial.println(WiFi.localIP());
        if (!beaconOpen) beaconOpen = beaconUdp.begin(BEACON_PORT);
        netPhase = NP_DISCOVER;
        netSince = now;
        netBackoff = 0;
      } else if (now - netSince > WIFI_JOIN_MS) {
        WiFi.disconnect();
        uint8_t i = netBackoff < 3 ? netBackoff : 3;
        netNextTry = now + NET_BACKOFF_MS[i];
        if (netBackoff < 3) netBackoff++;
        netLog("Wi-Fi join timed out (is the hotspot on?)");
        netPhase = NP_WIFI_OFF;
      }
      return;

    case NP_DISCOVER:
      if (WiFi.status() != WL_CONNECTED) { netPhase = NP_WIFI_OFF; netNextTry = now; return; }
      if (now - beaconPollMs >= 200) {
        beaconPollMs = now;
        pollBeacon();
      }
      // With no beacon, fall back to SERVER_HOST. After the server was lost, wait longer between
      // blind attempts: a connect to a PC that is off blocks for several seconds.
      if (srvIp[0] == 0 && SERVER_HOST[0] && now - netSince > (everOk ? 15000UL : (unsigned long)BEACON_WAIT_MS)) {
        strncpy(srvIp, SERVER_HOST, sizeof(srvIp) - 1);
        srvIp[sizeof(srvIp) - 1] = 0;
        Serial.print("NET: no beacon, using SERVER_HOST "); Serial.println(srvIp);
      }
      if (srvIp[0]) { netPhase = NP_READY; lastSyncMs = 0; }
      return;

    case NP_READY:
      break;
  }

  // NP_READY
  if (WiFi.status() != WL_CONNECTED) {
    netClose();
    netLog("Wi-Fi lost");
    netPhase = NP_WIFI_OFF;
    netNextTry = now;
    return;
  }
  if (now - beaconPollMs >= 1000) {            // learn about a changed PC address
    beaconPollMs = now;
    pollBeacon();
  }
  if ((int32_t)(now - netNextTry) < 0) return;                       // back-off after a failure
  if (!netOpenOk && !netMayConnect()) return;                        // no blocking connect while sampling

  bool dueEvents = eq_pending(&eq) > 0 && (now - lastSendMs) >= EVENT_MIN_MS;
  bool dueSync = (now - lastSyncMs) >= SYNC_MS || lastSyncMs == 0;
  if (dueEvents) {
    lastSendMs = lastSyncMs = now;
    netExchange(now, true);
  } else if (dueSync) {
    lastSyncMs = now;
    netExchange(now, false);
  }
}
