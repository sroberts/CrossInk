#include "ShelfSleepCheckIn.h"

#include <AppCapabilities.h>

#if CROSSINK_APP_CAP_SLEEP_CHECK_IN

#include <HalClock.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <Preferences.h>
#include <TrustedTime.h>

#include <algorithm>
#include <climits>

#include "CrossPointSettings.h"
#include "network/ShelfHeadlessCheckIn.h"
#include "util/ShelfCheckInSchedule.h"

namespace ShelfSleepCheckIn {
namespace {

constexpr char kPrefsNamespace[] = "shelfci";
constexpr char kLastAttemptKey[] = "last";
constexpr char kUnseenKey[] = "unseen";

constexpr uint32_t kSleepJoinTimeoutMs = 15000;

int64_t readLastAttempt() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, /*readOnly=*/true)) return 0;
  const int64_t value = prefs.getLong64(kLastAttemptKey, 0);
  prefs.end();
  return value;
}

// One NVS write per attempt, and one more only when books arrived.
void recordAttempt(const int64_t now, const uint8_t saved) {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, /*readOnly=*/false)) {
    LOG_ERR("SHELF", "Could not open NVS to record the check-in");
    return;
  }
  if (now > 0) prefs.putLong64(kLastAttemptKey, now);
  if (saved > 0) {
    const unsigned unseen = prefs.getUChar(kUnseenKey, 0) + saved;
    prefs.putUChar(kUnseenKey, static_cast<uint8_t>(std::min<unsigned>(unseen, UINT8_MAX)));
  }
  prefs.end();
}

bool due(const ShelfCheckInSchedule::Trigger trigger, const char* name) {
  if (!SETTINGS.shelfCheckIn) return false;
  ShelfCheckInSchedule::DueInputs in;
  in.trigger = trigger;
  in.nowUtc = trustedtime::trustedNow();
  // trustedNow() is also non-zero on a board without an RTC, from the floor
  // saved before power-off; only a running RTC says how long the reader slept.
  in.clockKeptTime = halClock.isAvailable() && in.nowUtc > 0;
  in.lastAttemptUtc = readLastAttempt();
  in.hasLastAttempt = in.lastAttemptUtc > 0;
  in.interval = ShelfCheckInSchedule::intervalSeconds(SETTINGS.shelfCheckInInterval);
  if (!ShelfCheckInSchedule::isDue(in)) return false;
  return ShelfHeadlessCheckIn::ready(name);
}

Outcome finish(const ShelfHeadlessCheckIn::Result& result) {
  switch (result.outcome) {
    case ShelfHeadlessCheckIn::Outcome::Skipped:
      return Outcome::Skipped;
    case ShelfHeadlessCheckIn::Outcome::Interrupted:
      return Outcome::Interrupted;
    case ShelfHeadlessCheckIn::Outcome::Ran:
    default:
      return Outcome::Ran;
  }
}

Outcome runWith(ShelfHeadlessCheckIn::Options& options) {
  // Read the clock before Wi-Fi: the attempt counts from its start.
  const int64_t started = trustedtime::trustedNow();
  const ShelfHeadlessCheckIn::Result result = ShelfHeadlessCheckIn::run(options);
  // Every attempt counts, skipped or not, so a network out of range costs one
  // try per interval rather than one per wake.
  recordAttempt(started, result.saved);
  return finish(result);
}

}  // namespace

bool dueOnSleep() { return due(ShelfCheckInSchedule::Trigger::Sleep, "Sleep"); }

bool dueOnWake() { return due(ShelfCheckInSchedule::Trigger::Wake, "Wake"); }

bool dueOnNetworkExit() { return due(ShelfCheckInSchedule::Trigger::NetworkExit, "Network exit"); }

Outcome runForSleep() {
  // A long-press sleep fires while Power is still held, and this boot follows
  // straight on, so only a press that starts after a release means "wake".
  ShelfHeadlessCheckIn::NewPress press;
  ShelfHeadlessCheckIn::Options options;
  options.trigger = "Sleep";
  options.joinTimeoutMs = kSleepJoinTimeoutMs;
  options.shouldAbort = ShelfHeadlessCheckIn::newPowerPress;
  options.context = &press;
  return runWith(options);
}

// Someone is waiting: the shorter limits, and only a new power press stops it.
static Outcome runInteractive(const char* trigger) {
  ShelfHeadlessCheckIn::NewPress press;
  ShelfHeadlessCheckIn::Options options;
  options.trigger = trigger;
  options.joinTimeoutMs = ShelfHeadlessCheckIn::kInteractiveJoinTimeoutMs;
  options.budgetMs = ShelfHeadlessCheckIn::kInteractiveBudgetMs;
  options.shouldAbort = ShelfHeadlessCheckIn::newPowerPress;
  options.context = &press;
  return runWith(options);
}

Outcome runForWake() { return runInteractive("Wake"); }

Outcome runForNetworkExit() { return runInteractive("Network exit"); }

uint8_t takeUnseen() {
  Preferences prefs;
  // Read-only first: this runs on every wake, and the namespace may not exist yet.
  if (!prefs.begin(kPrefsNamespace, /*readOnly=*/true)) return 0;
  const uint8_t unseen = prefs.getUChar(kUnseenKey, 0);
  prefs.end();
  if (unseen > 0 && prefs.begin(kPrefsNamespace, /*readOnly=*/false)) {
    prefs.putUChar(kUnseenKey, 0);
    prefs.end();
  }
  return unseen;
}

}  // namespace ShelfSleepCheckIn

#else

namespace ShelfSleepCheckIn {
bool dueOnSleep() { return false; }
bool dueOnWake() { return false; }
bool dueOnNetworkExit() { return false; }
Outcome runForSleep() { return Outcome::Skipped; }
Outcome runForWake() { return Outcome::Skipped; }
Outcome runForNetworkExit() { return Outcome::Skipped; }
uint8_t takeUnseen() { return 0; }
}  // namespace ShelfSleepCheckIn

#endif
