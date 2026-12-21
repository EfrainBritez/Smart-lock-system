// Wi-Fi diagnostic for the Wio Terminal (RTL8720DN). Upload THIS sketch alone, open the Serial Monitor at 115200.
// It does, every ~20 s:  1) scan the networks   2) join the hotspot (shows how long it takes and the status code)
//                        3) listen for the PC beacon   4) open a plain TCP connection to the PC (port 8080)
// Every step prints PASS / FAIL and what to check. Nothing here touches the camera or the face database.
#include <rpcWiFi.h>
#include <WiFiUdp.h>
#include "secrets.h"            // WIFI_SSID and WIFI_PASS (copy of wio_smartlock/secrets.h, never commit it)

#ifndef TEST_SERVER_IP
#define TEST_SERVER_IP ""       // optional: PC address, e.g. "192.168.43.10". Empty = learn it from the beacon.
#endif
#define BEACON_PORT 47474
#define HTTP_PORT   8080

static WiFiUDP beacon;
static bool beaconOpen = false;
static uint32_t round_no = 0;
static int32_t g_chan = 0;       // 2.4 GHz channel of the hotspot (information only)

static const char *wlName(int s) {
  switch (s) {
    case 0: return "IDLE";            case 1: return "NO_SSID_AVAIL (network not seen)";
    case 2: return "SCAN_COMPLETED";  case 3: return "CONNECTED";
    case 4: return "CONNECT_FAILED";  case 5: return "CONNECTION_LOST";
    case 6: return "DISCONNECTED";    default: return "?";
  }
}

void setup() {
  Serial.begin(115200);
  uint32_t t = millis();
  while (!Serial && millis() - t < 5000) {}
  Serial.println();
  Serial.println("=== Wio Terminal Wi-Fi test ===");
  Serial.print("Target network: \""); Serial.print(WIFI_SSID); Serial.println("\"");
  char *ver = rpc_system_version();            // firmware of the RTL8720DN radio chip
  Serial.print("RTL8720DN firmware: "); Serial.println(ver ? ver : "(no answer: update the firmware, see README_C4.md)");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(200);
}

static bool stepScan() {
  Serial.println("\n[1/4] Scan (takes up to 10 s)...");
  uint32_t t0 = millis();
  int n = WiFi.scanNetworks();
  Serial.print("      "); Serial.print(n); Serial.print(" network(s) in "); Serial.print(millis() - t0); Serial.println(" ms");
  bool seen = false;
  int best = -1000;
  g_chan = 0;
  for (int i = 0; i < n && i < 25; i++) {
    bool me = (WiFi.SSID(i) == WIFI_SSID);
    if (me) seen = true;
    if (me && WiFi.channel(i) >= 1 && WiFi.channel(i) <= 14 && WiFi.RSSI(i) > best) { best = WiFi.RSSI(i); g_chan = WiFi.channel(i); }
    Serial.print("      "); Serial.print(WiFi.SSID(i)); Serial.print("   rssi "); Serial.print(WiFi.RSSI(i));
    Serial.print("   channel "); Serial.print(WiFi.channel(i)); Serial.print("   security code "); Serial.print((int)WiFi.encryptionType(i));
    if (me) Serial.print("   <== your hotspot");
    Serial.println();
  }
  WiFi.scanDelete();
  if (n <= 0) Serial.println("      FAIL: no network at all. Radio firmware problem? Update the RTL8720DN firmware (README_C4.md).");
  else if (!seen) Serial.println("      FAIL: your hotspot is not in the list. Turn it on, keep the hotspot screen open on the phone, and use the 2.4 GHz band.");
  else {
    Serial.println("      PASS: the hotspot is visible.");
    if (g_chan) { Serial.print("      the hotspot is on the 2.4 GHz channel "); Serial.println(g_chan); }
    else Serial.println("      only a 5 GHz copy was seen: enable 'Extend compatibility' on the phone.");
  }
  return seen;
}

static bool stepJoin() {
  Serial.println("\n[2/4] Join the hotspot (this call blocks; a failure can take 80 s or more)...");
  uint32_t t0 = millis();
  wl_status_t r = WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("      WiFi.begin returned after "); Serial.print(millis() - t0); Serial.print(" ms, code ");
  Serial.print((int)r); Serial.print(" = "); Serial.println(wlName((int)r));
  for (int i = 0; i < 15 && WiFi.status() != WL_CONNECTED; i++) {   // the IP address can arrive a bit later
    delay(1000);
    Serial.print("      waiting for IP... status "); Serial.println(wlName((int)WiFi.status()));
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("      FAIL: not connected. Check on the phone: hotspot ON, security WPA2-Personal (NOT WPA3), band 2.4 GHz,");
    Serial.println("            'turn off hotspot automatically' disabled, and that the password in secrets.h is exact.");
    return false;
  }
  Serial.print("      PASS: connected. IP "); Serial.print(WiFi.localIP());
  Serial.print("  gateway "); Serial.print(WiFi.gatewayIP());
  Serial.print("  mask "); Serial.print(WiFi.subnetMask());
  Serial.print("  rssi "); Serial.println(WiFi.RSSI());
  return true;
}

static bool stepBeacon(char *ip) {   // ip must hold at least 16 bytes
  Serial.println("\n[3/4] Listen for the PC beacon on UDP 47474 (10 s)...");
  if (!beaconOpen) beaconOpen = beacon.begin(BEACON_PORT);
  ip[0] = 0;
  uint32_t t0 = millis();
  while (millis() - t0 < 10000) {
    int n = beacon.parsePacket();
    if (n > 0) {
      char msg[64];
      int k = beacon.read((unsigned char *)msg, sizeof(msg) - 1);
      if (k < 0) k = 0;
      msg[k] = 0;
      Serial.print("      got: "); Serial.println(msg);
      if (strncmp(msg, "SMARTLOCK ", 10) == 0 && sscanf(msg + 10, "%15s", ip) == 1) {
        Serial.print("      PASS: the server PC is at "); Serial.println(ip);
        return true;
      }
    }
    delay(50);
  }
  Serial.println("      FAIL: no beacon. Is the server running (run_server.bat) and is the PC on the SAME hotspot?");
  Serial.println("            The phone may block device-to-device traffic: try a different hotspot or the SERVER_HOST fallback.");
  return false;
}

static bool stepTcp(const char *ip) {
  Serial.print("\n[4/4] TCP connect to "); Serial.print(ip); Serial.print(":"); Serial.print(HTTP_PORT); Serial.println(" (plain HTTP, 4 s limit)...");
  WiFiClient c;
  uint32_t t0 = millis();
  if (!c.connect(ip, HTTP_PORT, 4000)) {
    Serial.print("      FAIL after "); Serial.print(millis() - t0);
    Serial.println(" ms. Most likely the Windows firewall: run open_firewall_windows.bat as administrator, or the server is not running.");
    return false;
  }
  c.print("GET /api/state HTTP/1.1\r\nHost: wio\r\nConnection: close\r\n\r\n");
  String first;
  uint32_t w = millis();
  while (millis() - w < 3000 && first.length() < 80) {
    while (c.available() && first.length() < 80) {
      char ch = (char)c.read();
      if (ch == '\r' || ch == '\n') { w = 0; break; }
      first += ch;
    }
    if (w == 0) break;
    delay(20);
  }
  c.stop();
  Serial.print("      PASS: connected in "); Serial.print(millis() - t0); Serial.print(" ms, server answered: "); Serial.println(first);
  return true;
}

void loop() {
  round_no++;
  Serial.print("\n------------------ round "); Serial.print(round_no); Serial.println(" ------------------");
  bool seen = stepScan();
  bool joined = false;
  if (seen) joined = stepJoin();
  else Serial.println("\n[2/4] Join skipped: a join to a network that is not visible can block for 80 s or more.");
  char ip[20] = "";
  bool haveIp = false, tcp = false;
  if (joined) {
    haveIp = stepBeacon(ip);
    if (!haveIp && TEST_SERVER_IP[0]) { strncpy(ip, TEST_SERVER_IP, sizeof(ip) - 1); ip[sizeof(ip) - 1] = 0; haveIp = true; }
    if (haveIp) tcp = stepTcp(ip);
  }
  Serial.println("\nSUMMARY");
  Serial.print("  hotspot visible : "); Serial.println(seen ? "yes" : "NO");
  Serial.print("  joined          : "); Serial.println(joined ? "yes" : "NO");
  Serial.print("  PC found        : "); Serial.println(haveIp ? "yes" : "NO");
  Serial.print("  PC reachable    : "); Serial.println(tcp ? "yes" : "NO");
  if (joined && haveIp && tcp) Serial.println("  ==> Wi-Fi is fine. Go back to wio_smartlock.");
  if (joined) WiFi.disconnect();                 // start every round from scratch
  delay(20000);
}
