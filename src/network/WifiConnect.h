#pragma once

#include <cstdint>

// Joins one saved Wi-Fi network without any UI, for background work such as
// the scheduled Shelf check-in. The radio setup mirrors
// WifiSelectionActivity::attemptConnection(): station mode, no SDK NVS
// credentials, an all-channel scan that picks the strongest BSSID, and the
// CrossPoint-Reader-<MAC> hostname. It never falls back to another network.
namespace WifiConnect {

// Blocks until connected with an IP, the timeout passes, or shouldAbort()
// returns true (polled every 100 ms). On failure the radio is turned off.
bool connectSaved(const char* ssid, uint32_t timeoutMs, bool (*shouldAbort)(void*) = nullptr, void* context = nullptr);

// Disconnect and turn the radio off.
void disconnect();

}  // namespace WifiConnect
