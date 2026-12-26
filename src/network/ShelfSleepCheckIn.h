#pragma once

#include <cstdint>

// The opportunistic Shelf check-in for boards that power off in sleep (X3/X4)
// and so cannot wake on a timer. See docs/development/shelf-deliveries.md.
//
// - On the way to sleep, when one is due, the reader restarts with the sleep
//   screen still up, checks in without starting the display, and powers off.
//   A restart gives the check-in a fresh heap, as every network screen on the
//   C3 has.
// - On a power-button wake, when the clock shows an interval has passed, it
//   checks in before the display starts.
// - When a Wi-Fi feature closes and an interval has passed, it checks in on
//   the boot that follows, before the display starts.
// - Without a battery-backed clock (X4) it cannot tell how long it slept, so
//   every sleep checks in and no wake does.
//
// The last attempt and the count of unseen books live in NVS: power-off clears
// RTC memory. Everything here is a no-op returning "not due" unless
// CROSSINK_APP_CAP_SLEEP_CHECK_IN.
namespace ShelfSleepCheckIn {

// Call with SD up and settings loaded. Logs why when the gate stops it.
bool dueOnSleep();
bool dueOnWake();
bool dueOnNetworkExit();

enum class Outcome : uint8_t {
  Skipped,      // Nothing configured, or the battery is too low.
  Ran,          // Joined Wi-Fi (or tried to) and checked in.
  Interrupted,  // The power button was pressed.
};

// The check-in for the restart on the way to sleep. Power stops it.
Outcome runForSleep();

// The check-in on a power-button wake. Shorter limits, because someone is
// waiting; a new power press (after the wake press is released) stops it.
Outcome runForWake();

// The check-in on the boot after a Wi-Fi feature closes, with the same limits
// as a wake.
Outcome runForNetworkExit();

// Books saved by these check-ins since the last call; resets the count.
uint8_t takeUnseen();

}  // namespace ShelfSleepCheckIn
