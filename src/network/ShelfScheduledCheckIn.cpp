#include "ShelfScheduledCheckIn.h"

#include <AppCapabilities.h>

#if CROSSINK_APP_CAP_TIMED_WAKE

#include <Arduino.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <esp_attr.h>

#include <algorithm>
#include <climits>
#include <ctime>

#include "CrossPointSettings.h"
#include "network/ShelfHeadlessCheckIn.h"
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
  ShelfHeadlessCheckIn::Options options;
  options.trigger = "Scheduled";
  options.joinTimeoutMs = kJoinTimeoutMs;
  options.shouldAbort = powerPressed;
  const ShelfHeadlessCheckIn::Result result = ShelfHeadlessCheckIn::run(options);
  RtcState& rtc = state();
  rtc.unseen = static_cast<uint8_t>(std::min<unsigned>(rtc.unseen + result.saved, UINT8_MAX));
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

bool dueOnNetworkExit() {
  if (!SETTINGS.shelfCheckIn) return false;
  const RtcState& rtc = state();
  ShelfCheckInSchedule::DueInputs in;
  in.trigger = ShelfCheckInSchedule::Trigger::NetworkExit;
  // The system clock keeps running through deep sleep; a power-off clears the
  // RTC state too, which reads as "never checked in".
  in.clockKeptTime = true;
  in.nowUtc = time(nullptr);
  in.hasLastAttempt = rtc.lastAttempt > 0;
  in.lastAttemptUtc = rtc.lastAttempt;
  in.interval = ShelfCheckInSchedule::intervalSeconds(SETTINGS.shelfCheckInInterval);
  return ShelfCheckInSchedule::isDue(in) && ShelfHeadlessCheckIn::ready("Network exit");
}

Outcome runForNetworkExit() {
  state().lastAttempt = time(nullptr);
  ShelfHeadlessCheckIn::NewPress press;
  ShelfHeadlessCheckIn::Options options;
  options.trigger = "Network exit";
  options.joinTimeoutMs = ShelfHeadlessCheckIn::kInteractiveJoinTimeoutMs;
  options.budgetMs = ShelfHeadlessCheckIn::kInteractiveBudgetMs;
  options.shouldAbort = ShelfHeadlessCheckIn::newPowerPress;
  options.context = &press;
  const ShelfHeadlessCheckIn::Result result = ShelfHeadlessCheckIn::run(options);
  RtcState& rtc = state();
  rtc.unseen = static_cast<uint8_t>(std::min<unsigned>(rtc.unseen + result.saved, UINT8_MAX));
  return result.outcome == ShelfHeadlessCheckIn::Outcome::Interrupted ? Outcome::Interrupted
         : result.outcome == ShelfHeadlessCheckIn::Outcome::Skipped   ? Outcome::Skipped
                                                                      : Outcome::Ran;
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
bool dueOnNetworkExit() { return false; }
Outcome runForNetworkExit() { return Outcome::Skipped; }
uint8_t takeUnseen() { return 0; }
}  // namespace ShelfScheduledCheckIn

#endif
