#include "ShelfScheduledCheckIn.h"

#include <AppCapabilities.h>

#if CROSSINK_APP_CAP_TIMED_WAKE

#include <Arduino.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_attr.h>

#include <algorithm>
#include <climits>
#include <ctime>
#include <string>

#include "CrossPointSettings.h"
#include "OpdsServerStore.h"
#include "WifiCredentialStore.h"
#include "network/ShelfCheckIn.h"
#include "network/WifiConnect.h"
#include "util/ShelfCheckInSchedule.h"

namespace ShelfScheduledCheckIn {
namespace {

constexpr uint32_t kJoinTimeoutMs = 15000;

// Kept in RTC memory: survives deep sleep and software resets, not power-off.
// Times are system-clock seconds, which keep running through deep sleep.
struct RtcState {
  uint32_t magic;
  int64_t lastAttempt;
  uint8_t unseen;
};
constexpr uint32_t kRtcMagic = 0x53484C31;  // "SHL1"
RTC_NOINIT_ATTR RtcState rtcState;

RtcState& state() {
  if (rtcState.magic != kRtcMagic) {
    rtcState = {};
    rtcState.magic = kRtcMagic;
  }
  return rtcState;
}

bool powerPressed(void*) { return gpio.isPowerButtonPhysicallyPressed(); }

}  // namespace

uint32_t secondsUntilNext() {
  if (!SETTINGS.shelfCheckIn) return 0;
  const RtcState& rtc = state();
  const int64_t now = time(nullptr);
  ShelfCheckInSchedule::Inputs in;
  in.interval = ShelfCheckInSchedule::intervalSeconds(SETTINGS.shelfCheckInInterval);
  if (rtc.lastAttempt > 0) {
    in.hasLastAttempt = true;
    // A clock that stepped backwards reads as "just attempted", not as a wake loop.
    in.sinceLastAttempt =
        now > rtc.lastAttempt ? static_cast<uint32_t>(std::min<int64_t>(now - rtc.lastAttempt, UINT32_MAX)) : 0;
  }
  in.morningHour = ShelfCheckInSchedule::morningHour(SETTINGS.shelfMorningCheck);
  const int64_t trusted = trustedtime::trustedNow();
  in.wallClockValid = trusted > 0;
  in.nowUtc = trusted;
  in.utcOffset = ShelfCheckInSchedule::utcOffsetSeconds(SETTINGS.clockUtcOffsetQ);
  return ShelfCheckInSchedule::secondsUntilNext(in);
}

Outcome runHeadless() {
  if (!SETTINGS.shelfCheckIn) {
    LOG_INF("SHELF", "Timer wake with scheduled check-in off");
    return Outcome::Skipped;
  }
  // Every timer wake counts as an attempt, skipped or not: a low battery or a
  // network out of range then waits a full interval, never the one-minute floor.
  state().lastAttempt = time(nullptr);
  const OpdsServer* server = ShelfCheckIn::findServer();
  if (!server) {
    LOG_INF("SHELF", "Scheduled check-in: no OPDS server has Shelf deliveries on");
    return Outcome::Skipped;
  }
  const uint8_t minBattery = ShelfCheckInSchedule::minBatteryPercent(SETTINGS.shelfCheckInMinBattery);
  if (minBattery > 0 && !gpio.isUsbConnected()) {
    const uint16_t battery = powerManager.getBatteryPercentage();
    if (battery < minBattery) {
      LOG_INF("SHELF", "Scheduled check-in skipped: battery %u%% < %u%%", static_cast<unsigned>(battery),
              static_cast<unsigned>(minBattery));
      return Outcome::Skipped;
    }
  }
  const std::string ssid = WIFI_STORE.getLastConnectedSsid();
  if (ssid.empty()) {
    LOG_INF("SHELF", "Scheduled check-in: no last-connected network");
    return Outcome::Skipped;
  }

  const unsigned long started = millis();
  if (!WifiConnect::connectSaved(ssid.c_str(), kJoinTimeoutMs, powerPressed)) {
    return gpio.isPowerButtonPhysicallyPressed() ? Outcome::Interrupted : Outcome::Ran;
  }

  ShelfCheckIn::Callbacks callbacks;
  callbacks.shouldCancel = [] { return gpio.isPowerButtonPhysicallyPressed(); };
  const ShelfCheckIn::Result result = ShelfCheckIn::run(*server, callbacks);
  WifiConnect::disconnect();

  RtcState& rtc = state();
  rtc.unseen = static_cast<uint8_t>(std::min<unsigned>(rtc.unseen + result.saved, UINT8_MAX));
  LOG_INF("SHELF", "Scheduled check-in: status %d, saved %u, failed %u%s in %lu ms", static_cast<int>(result.status),
          static_cast<unsigned>(result.saved), static_cast<unsigned>(result.failed), result.more ? ", more queued" : "",
          static_cast<unsigned long>(millis() - started));
  return gpio.isPowerButtonPhysicallyPressed() ? Outcome::Interrupted : Outcome::Ran;
}

uint8_t takeUnseen() {
  RtcState& rtc = state();
  const uint8_t unseen = rtc.unseen;
  rtc.unseen = 0;
  return unseen;
}

}  // namespace ShelfScheduledCheckIn

#else

namespace ShelfScheduledCheckIn {
uint32_t secondsUntilNext() { return 0; }
Outcome runHeadless() { return Outcome::Skipped; }
uint8_t takeUnseen() { return 0; }
}  // namespace ShelfScheduledCheckIn

#endif
