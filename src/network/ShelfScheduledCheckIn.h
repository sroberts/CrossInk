#pragma once

#include <cstdint>

// The scheduled Shelf check-in: a deep-sleep timer wakes the reader, which
// joins the last-connected Wi-Fi network, runs ShelfCheckIn::run(), and goes
// back to sleep without touching the display. See
// docs/development/shelf-deliveries.md. Everything here is a no-op returning
// "off" unless CROSSINK_APP_CAP_TIMED_WAKE.
namespace ShelfScheduledCheckIn {

// Seconds until the next scheduled check-in, or 0 when it is off. Call when
// arming the deep-sleep timer.
uint32_t secondsUntilNext();

enum class Outcome : uint8_t {
  Skipped,      // Off, nothing configured, or the battery is too low.
  Ran,          // Joined Wi-Fi (or tried to) and checked in.
  Interrupted,  // The power button was pressed: boot normally.
};

// Runs a check-in for a timer wake. Needs SD and settings loaded; must run
// before the display or fonts start. Never shows anything.
Outcome runHeadless();

// Books saved by scheduled check-ins since the last call; resets the count.
uint8_t takeUnseen();

}  // namespace ShelfScheduledCheckIn
