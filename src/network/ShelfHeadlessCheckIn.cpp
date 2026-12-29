#include "ShelfHeadlessCheckIn.h"

#include <AppCapabilities.h>

#if CROSSINK_APP_CAP_AUTO_CHECK_IN

#include <Arduino.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Logging.h>

#include <string>

#include "CrossPointSettings.h"
#include "WifiCredentialStore.h"
#include "network/ShelfCheckIn.h"
#include "network/WifiConnect.h"
#include "util/ShelfCheckInSchedule.h"

namespace ShelfHeadlessCheckIn {
namespace {

struct AbortState {
  const Options* options;
  unsigned long started;
};

// WifiConnect::connectSaved's abort callback takes void*, so this cannot be const.
// cppcheck-suppress constParameterCallback
bool shouldStop(void* context) {
  const auto* state = static_cast<const AbortState*>(context);
  const Options& options = *state->options;
  if (options.budgetMs > 0 && millis() - state->started >= options.budgetMs) return true;
  return options.shouldAbort && options.shouldAbort(options.context);
}

bool aborted(const Options& options) { return options.shouldAbort && options.shouldAbort(options.context); }

}  // namespace

bool newPowerPress(void* context) {
  auto* press = static_cast<NewPress*>(context);
  const bool pressed = gpio.isPowerButtonPhysicallyPressed();
  if (!pressed) press->released = true;
  return press->released && pressed;
}

bool ready(const char* trigger) {
  if (!ShelfCheckIn::findServer()) {
    LOG_INF("SHELF", "%s check-in: no OPDS server has Shelf deliveries on", trigger);
    return false;
  }
  const uint8_t minBattery = ShelfCheckInSchedule::minBatteryPercent(SETTINGS.shelfCheckInMinBattery);
  if (minBattery > 0 && !gpio.isUsbConnected()) {
    const uint16_t battery = powerManager.getBatteryPercentage();
    if (battery < minBattery) {
      LOG_INF("SHELF", "%s check-in skipped: battery %u%% < %u%%", trigger, static_cast<unsigned>(battery),
              static_cast<unsigned>(minBattery));
      return false;
    }
  }
  if (WIFI_STORE.getLastConnectedSsid().empty()) {
    LOG_INF("SHELF", "%s check-in: no last-connected network", trigger);
    return false;
  }
  return true;
}

Result run(const Options& options) {
  Result result;
  if (!ready(options.trigger)) return result;
  const OpdsServer* server = ShelfCheckIn::findServer();
  const std::string ssid = WIFI_STORE.getLastConnectedSsid();

  AbortState state{&options, millis()};
  if (!WifiConnect::connectSaved(ssid.c_str(), options.joinTimeoutMs, shouldStop, &state)) {
    result.outcome = aborted(options) ? Outcome::Interrupted : Outcome::Ran;
    return result;
  }

  ShelfCheckIn::Callbacks callbacks;
  callbacks.shouldCancel = [&state] { return shouldStop(&state); };
  const ShelfCheckIn::Result checkIn = ShelfCheckIn::run(*server, callbacks);
  WifiConnect::disconnect();

  result.saved = checkIn.saved;
  result.outcome = aborted(options) ? Outcome::Interrupted : Outcome::Ran;
  LOG_INF("SHELF", "%s check-in: status %d, saved %u, failed %u%s in %lu ms", options.trigger,
          static_cast<int>(checkIn.status), static_cast<unsigned>(checkIn.saved), static_cast<unsigned>(checkIn.failed),
          checkIn.more ? ", more queued" : "", static_cast<unsigned long>(millis() - state.started));
  return result;
}

}  // namespace ShelfHeadlessCheckIn

#else

namespace ShelfHeadlessCheckIn {
bool newPowerPress(void*) { return false; }
bool ready(const char*) { return false; }
Result run(const Options&) { return {}; }
}  // namespace ShelfHeadlessCheckIn

#endif
