#include <gtest/gtest.h>

#include "ShelfCheckInSchedule.h"

using namespace ShelfCheckInSchedule;

namespace {
constexpr uint32_t kHour = 3600;
// 2026-12-21 00:00:00 UTC.
constexpr int64_t kMidnightUtc = 1797811200;

Inputs hourly() {
  Inputs in;
  in.interval = kHour;
  return in;
}
}  // namespace

TEST(ShelfCheckInSchedule, IntervalCountsFromNowWithoutAnAttempt) { EXPECT_EQ(secondsUntilNext(hourly()), kHour); }

TEST(ShelfCheckInSchedule, IntervalCountsFromTheLastAttempt) {
  Inputs in = hourly();
  in.hasLastAttempt = true;
  in.sinceLastAttempt = 0;
  EXPECT_EQ(secondsUntilNext(in), kHour);
  in.sinceLastAttempt = 20 * 60;
  EXPECT_EQ(secondsUntilNext(in), 40 * 60u);
}

TEST(ShelfCheckInSchedule, OverdueAttemptWaitsTheMinimumNotZero) {
  Inputs in = hourly();
  in.hasLastAttempt = true;
  in.sinceLastAttempt = 5 * kHour;
  EXPECT_EQ(secondsUntilNext(in), kMinimumDelaySeconds);
}

TEST(ShelfCheckInSchedule, MorningCheckWinsWhenSooner) {
  Inputs in = hourly();
  in.morningHour = 6;
  in.wallClockValid = true;
  in.nowUtc = kMidnightUtc + 5 * kHour + 45 * 60;  // 05:45 UTC
  EXPECT_EQ(secondsUntilNext(in), 15 * 60u);
}

TEST(ShelfCheckInSchedule, MorningCheckUsesLocalTime) {
  Inputs in;
  in.interval = 4 * kHour;
  in.morningHour = 6;
  in.wallClockValid = true;
  in.nowUtc = kMidnightUtc + 13 * kHour;        // 13:00 UTC
  in.utcOffset = utcOffsetSeconds(48 - 4 * 8);  // UTC-8: 05:00 local
  EXPECT_EQ(in.utcOffset, -8 * 3600);
  EXPECT_EQ(secondsUntilNext(in), kHour);
}

TEST(ShelfCheckInSchedule, MorningAlreadyPassedMeansTomorrow) {
  EXPECT_EQ(secondsUntilMorning(kMidnightUtc + 7 * kHour, 0, 6), 23 * kHour);
  EXPECT_EQ(secondsUntilMorning(kMidnightUtc + 6 * kHour, 0, 6), 24 * kHour);
  // A negative local time (offset west of a pre-1970 instant) still wraps into the day.
  EXPECT_EQ(secondsUntilMorning(0, -kHour, 6), 7 * kHour);
}

TEST(ShelfCheckInSchedule, MorningIgnoredWithoutATrustedClockOrWhenOff) {
  Inputs in = hourly();
  in.morningHour = 6;
  in.nowUtc = kMidnightUtc + 5 * kHour + 55 * 60;
  EXPECT_EQ(secondsUntilNext(in), kHour) << "clock not trusted";
  in.wallClockValid = true;
  in.morningHour = 0;
  EXPECT_EQ(secondsUntilNext(in), kHour) << "morning check off";
}

TEST(ShelfCheckInSchedule, EarlyMorningWakeDoesNotCheckInTwice) {
  Inputs in = hourly();
  in.morningHour = 6;
  in.wallClockValid = true;
  in.hasLastAttempt = true;
  in.sinceLastAttempt = 5;
  in.nowUtc = kMidnightUtc + 6 * kHour - 3;  // Woke 3 s early, just checked in.
  EXPECT_EQ(secondsUntilNext(in), kHour - 5);
  // Without that attempt the same near morning is honoured (minimum delay).
  in.hasLastAttempt = false;
  EXPECT_EQ(secondsUntilNext(in), kMinimumDelaySeconds);
}

TEST(ShelfCheckInSchedule, SettingIndexesAreBounded) {
  EXPECT_EQ(intervalSeconds(kDefaultInterval), kHour);
  EXPECT_EQ(intervalSeconds(200), kHour);
  EXPECT_EQ(morningHour(0), 0);
  EXPECT_EQ(morningHour(2), 6);
  EXPECT_EQ(morningHour(200), 0);
  EXPECT_EQ(minBatteryPercent(kDefaultMinBattery), 20);
  EXPECT_EQ(minBatteryPercent(200), 20);
  EXPECT_EQ(utcOffsetSeconds(48), 0);
  EXPECT_EQ(utcOffsetSeconds(48 + 23), 5 * 3600 + 45 * 60);  // Nepal
}

namespace {
DueInputs dueInputs(const Trigger trigger) {
  DueInputs in;
  in.trigger = trigger;
  in.clockKeptTime = true;
  in.interval = kHour;
  in.nowUtc = kMidnightUtc;
  return in;
}
}  // namespace

TEST(ShelfCheckInScheduleDue, WithoutAClockEverySleepChecksInAndNoWake) {
  for (const bool hasLast : {false, true}) {
    DueInputs sleep = dueInputs(Trigger::Sleep);
    sleep.clockKeptTime = false;
    sleep.hasLastAttempt = hasLast;
    sleep.lastAttemptUtc = kMidnightUtc;  // "Just now" by a clock that cannot be trusted.
    EXPECT_TRUE(isDue(sleep));
    DueInputs wake = sleep;
    wake.trigger = Trigger::Wake;
    EXPECT_FALSE(isDue(wake));
  }
}

TEST(ShelfCheckInScheduleDue, FirstCheckInIsDue) {
  EXPECT_TRUE(isDue(dueInputs(Trigger::Sleep)));
  EXPECT_TRUE(isDue(dueInputs(Trigger::Wake)));
}

TEST(ShelfCheckInScheduleDue, WaitsOneIntervalAfterAnAttempt) {
  for (const Trigger trigger : {Trigger::Sleep, Trigger::Wake, Trigger::NetworkExit}) {
    DueInputs in = dueInputs(trigger);
    in.hasLastAttempt = true;
    in.lastAttemptUtc = kMidnightUtc - (kHour - 1);
    EXPECT_FALSE(isDue(in));
    in.lastAttemptUtc = kMidnightUtc - kHour;
    EXPECT_TRUE(isDue(in));
  }
}

TEST(ShelfCheckInScheduleDue, ClockBehindTheLastAttemptIsDue) {
  DueInputs in = dueInputs(Trigger::Wake);
  in.hasLastAttempt = true;
  in.lastAttemptUtc = kMidnightUtc + 5 * kHour;
  EXPECT_TRUE(isDue(in));
}

TEST(ShelfCheckInScheduleDue, NetworkExitWithoutAClockCountsTheInterval) {
  DueInputs in = dueInputs(Trigger::NetworkExit);
  in.clockKeptTime = false;
  EXPECT_TRUE(isDue(in));  // Never checked in.
  in.hasLastAttempt = true;
  in.lastAttemptUtc = kMidnightUtc - (kHour - 1);
  EXPECT_FALSE(isDue(in));
  in.lastAttemptUtc = kMidnightUtc - kHour;
  EXPECT_TRUE(isDue(in));
}

TEST(ShelfCheckInScheduleDue, NetworkExitWithoutAClockTreatsALaggingClockAsNotDue) {
  DueInputs in = dueInputs(Trigger::NetworkExit);
  in.clockKeptTime = false;
  in.hasLastAttempt = true;
  in.lastAttemptUtc = kMidnightUtc + 5;  // The floor restored after power-off lags the attempt.
  EXPECT_FALSE(isDue(in));
}
