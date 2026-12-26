#pragma once

#include <cstdint>

// When the next scheduled Shelf check-in should wake the reader. Pure so boot
// code, sleep code, and host tests share one rule.
//
// The next wake is the sooner of:
//   - the interval after the last attempt, and
//   - the next local "morning check" time, when one is set and the wall clock
//     is trustworthy.
// The result is clamped to [kMinimumDelaySeconds, interval], so a stale last
// attempt or a clock jump can never schedule a wake loop or skip a whole day.
namespace ShelfCheckInSchedule {

constexpr uint32_t kSecondsPerDay = 24 * 60 * 60;
constexpr uint32_t kMinimumDelaySeconds = 60;
// A morning time this close after an attempt belongs to that attempt: the
// timer can fire a few seconds early, and the check-in must not run twice.
constexpr uint32_t kMorningGuardSeconds = 10 * 60;

// Settings values index these tables; keep them in step with SettingsList.
constexpr uint32_t kIntervalSeconds[] = {15 * 60, 30 * 60, 60 * 60, 2 * 60 * 60, 4 * 60 * 60};
constexpr uint8_t kIntervalCount = sizeof(kIntervalSeconds) / sizeof(kIntervalSeconds[0]);
constexpr uint8_t kDefaultInterval = 2;  // 1 hour
// 0 = off; otherwise the local hour (on the hour) of the morning check.
constexpr uint8_t kMorningHours[] = {0, 5, 6, 7, 8, 9};
constexpr uint8_t kMorningCount = sizeof(kMorningHours) / sizeof(kMorningHours[0]);
// 0 = never skip.
constexpr uint8_t kMinBatteryPercent[] = {0, 10, 20, 30};
constexpr uint8_t kMinBatteryCount = sizeof(kMinBatteryPercent) / sizeof(kMinBatteryPercent[0]);
constexpr uint8_t kDefaultMinBattery = 2;  // 20%

constexpr uint32_t intervalSeconds(const uint8_t index) {
  return kIntervalSeconds[index < kIntervalCount ? index : kDefaultInterval];
}

constexpr uint8_t morningHour(const uint8_t index) { return index < kMorningCount ? kMorningHours[index] : 0; }

constexpr uint8_t minBatteryPercent(const uint8_t index) {
  return kMinBatteryPercent[index < kMinBatteryCount ? index : kDefaultMinBattery];
}

// Settings stores the UTC offset in quarter hours biased by 48 (48 = UTC+0).
constexpr int32_t utcOffsetSeconds(const uint8_t offsetQ) { return (static_cast<int32_t>(offsetQ) - 48) * 15 * 60; }

struct Inputs {
  // Seconds since the last check-in attempt. Without one, the interval counts
  // from now.
  bool hasLastAttempt = false;
  uint32_t sinceLastAttempt = 0;
  uint32_t interval = kIntervalSeconds[kDefaultInterval];
  // Local hour of the morning check; 0 = off.
  uint8_t morningHour = 0;
  // Wall clock, only consulted for the morning check.
  bool wallClockValid = false;
  int64_t nowUtc = 0;
  int32_t utcOffset = 0;
};

constexpr uint32_t secondsUntilMorning(const int64_t nowUtc, const int32_t utcOffset, const uint8_t hour) {
  const int64_t local = nowUtc + utcOffset;
  int64_t secondOfDay = local % kSecondsPerDay;
  if (secondOfDay < 0) secondOfDay += kSecondsPerDay;
  int64_t delta = static_cast<int64_t>(hour) * 3600 - secondOfDay;
  if (delta <= 0) delta += kSecondsPerDay;  // Already past (or exactly at) today's: tomorrow's.
  return static_cast<uint32_t>(delta);
}

constexpr uint32_t secondsUntilNext(const Inputs& in) {
  const uint32_t interval = in.interval >= kMinimumDelaySeconds ? in.interval : kMinimumDelaySeconds;
  uint32_t next = interval;
  if (in.hasLastAttempt) next = in.sinceLastAttempt >= interval ? 0 : interval - in.sinceLastAttempt;
  if (in.morningHour > 0 && in.morningHour < 24 && in.wallClockValid) {
    const uint32_t morning = secondsUntilMorning(in.nowUtc, in.utcOffset, in.morningHour);
    const bool justChecked = in.hasLastAttempt && in.sinceLastAttempt < kMorningGuardSeconds;
    if (!(justChecked && morning <= kMorningGuardSeconds) && morning < next) next = morning;
  }
  if (next < kMinimumDelaySeconds) next = kMinimumDelaySeconds;
  if (next > interval) next = interval;
  return next;
}

// Opportunistic check-ins. Boards that power off in sleep (X3/X4) cannot wake
// on a timer, so they check in on the way to sleep and on a power-button wake.
// Every board with automatic check-in also checks in when a Wi-Fi feature
// closes, because its network was just in use.
enum class Trigger : uint8_t { Sleep, Wake, NetworkExit };

struct DueInputs {
  Trigger trigger = Trigger::Sleep;
  // A battery-backed clock kept time while the reader was off. Without one the
  // reader cannot tell how long it slept.
  bool clockKeptTime = false;
  bool hasLastAttempt = false;
  int64_t nowUtc = 0;
  int64_t lastAttemptUtc = 0;
  uint32_t interval = kIntervalSeconds[kDefaultInterval];
};

// Without a clock that kept time, every sleep checks in (it may be a long
// one) and a wake never does (the sleep just before it already checked). A
// Wi-Fi feature closing still counts the interval: the clock ran only while
// the reader was on, so it undercounts and errs toward checking less, and a
// reading behind the last attempt is that lag, not a reset.
//
// With a clock that kept time, every trigger checks in once the interval has
// passed. A reading behind the last attempt means the clock was reset, so it
// counts as due.
constexpr bool isDue(const DueInputs& in) {
  if (!in.clockKeptTime) {
    if (in.trigger == Trigger::Sleep) return true;
    if (in.trigger == Trigger::Wake) return false;
    if (!in.hasLastAttempt) return true;
    if (in.nowUtc < in.lastAttemptUtc) return false;
  } else if (!in.hasLastAttempt || in.nowUtc < in.lastAttemptUtc) {
    return true;
  }
  return in.nowUtc - in.lastAttemptUtc >= static_cast<int64_t>(in.interval);
}

}  // namespace ShelfCheckInSchedule
