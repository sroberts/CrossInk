#include "WifiConnect.h"

#include <Arduino.h>
#include <Logging.h>
#include <WiFi.h>
#ifndef SIMULATOR
#include <esp_mac.h>
#endif

#include <cstdio>

#include "WifiCredentialStore.h"

namespace WifiConnect {
namespace {
constexpr uint32_t kPollMs = 100;

void setHostname() {
  uint8_t mac[6] = {};
#ifndef SIMULATOR
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    LOG_ERR("WIFI", "Failed to read station MAC for hostname");
    return;
  }
#else
  WiFi.macAddress(mac);
#endif
  char hostname[sizeof("CrossPoint-Reader-") + 12];
  snprintf(hostname, sizeof(hostname), "CrossPoint-Reader-%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
  WiFi.setHostname(hostname);
}
}  // namespace

bool connectSaved(const char* ssid, const uint32_t timeoutMs, bool (*shouldAbort)(void*), void* context) {
  if (!ssid || !ssid[0]) {
    LOG_ERR("WIFI", "No network to join");
    return false;
  }
  const auto credential = WIFI_STORE.findCredential(ssid);
  if (!credential) {
    LOG_ERR("WIFI", "No saved credentials for %s", ssid);
    return false;
  }

  WiFi.persistent(false);  // Credentials are managed by WifiCredentialStore.
  if (!WiFi.mode(WIFI_STA)) {
    LOG_ERR("WIFI", "Failed to set station mode for %s", ssid);
    return false;
  }
  if (!WiFi.disconnect(true, true)) LOG_ERR("WIFI", "WiFi reset before begin failed; continuing");
  delay(100);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  setHostname();

  const unsigned long started = millis();
  if (credential->password.empty()) {
    WiFi.begin(credential->ssid.c_str());
  } else {
    WiFi.begin(credential->ssid.c_str(), credential->password.c_str());
  }
  while (millis() - started < timeoutMs) {
    if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
      LOG_INF("WIFI", "Joined %s in %lu ms", ssid, static_cast<unsigned long>(millis() - started));
      return true;
    }
    if (shouldAbort && shouldAbort(context)) {
      LOG_INF("WIFI", "Join of %s abandoned", ssid);
      break;
    }
    delay(kPollMs);
  }
  if (millis() - started >= timeoutMs) {
    LOG_INF("WIFI", "Could not join %s within %lu ms (status %d)", ssid, static_cast<unsigned long>(timeoutMs),
            static_cast<int>(WiFi.status()));
  }
  disconnect();
  return false;
}

void disconnect() {
  if (WiFi.getMode() == WIFI_MODE_NULL) return;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

}  // namespace WifiConnect
