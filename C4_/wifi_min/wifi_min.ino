// Minimal Wi-Fi test for the Wio Terminal: the SAME steps as the Seeed example (no scan, no forced channel).
// Edit WIFI_SSID / WIFI_PASS in secrets.h (this folder) to the network you want to test (e.g. the iPhone hotspot).
// Upload, open the Serial Monitor at 115200. Before testing: UNPLUG the Wio from USB for 5 s and plug it again,
// because the Wi-Fi chip (RTL8720DN) keeps its state when you upload a new sketch.
#include <rpcWiFi.h>
#include "secrets.h"

void setup() {
  Serial.begin(115200);
  uint32_t t = millis();
  while (!Serial && millis() - t < 5000) {}
  delay(500);
  Serial.println("\n=== Minimal Wi-Fi test ===");
  char *ver = rpc_system_version();
  Serial.print("RTL8720DN firmware: "); Serial.println(ver ? ver : "(no answer)");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(2000);
  Serial.print("Connecting to \""); Serial.print(WIFI_SSID); Serial.println("\" (blocks until it works or fails)...");
  uint32_t t0 = millis();
  wl_status_t r = WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("WiFi.begin returned after "); Serial.print(millis() - t0); Serial.print(" ms, code "); Serial.println((int)r);
  for (int i = 0; i < 20 && WiFi.status() != WL_CONNECTED; i++) {
    delay(500);
    Serial.print("status "); Serial.println((int)WiFi.status());   // 3 = connected, 4 = failed, 6 = disconnected
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("CONNECTED. IP "); Serial.print(WiFi.localIP());
    Serial.print("  gateway "); Serial.print(WiFi.gatewayIP());
    Serial.print("  rssi "); Serial.println(WiFi.RSSI());
  } else {
    Serial.println("NOT CONNECTED.");
  }
}

void loop() {
  delay(5000);
  Serial.print("status "); Serial.print((int)WiFi.status());
  Serial.print("  rssi "); Serial.println(WiFi.RSSI());
}
