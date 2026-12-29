#pragma once

#include <cstdint>

// One Shelf check-in with nothing on screen, shared by the scheduled (timer
// wake) and opportunistic (sleep and wake) check-ins: gate on the server,
// battery and network, join the last-connected network, run
// ShelfCheckIn::run(), and turn Wi-Fi off. See
// docs/development/shelf-deliveries.md.
//
// Needs SD and settings loaded. Blocking; call from the main task.
namespace ShelfHeadlessCheckIn {

struct Options {
  const char* trigger = "Scheduled";  // For the log lines.
  uint32_t joinTimeoutMs = 15000;
  // Stops the whole check-in, join included, this long after it starts.
  // 0 leaves only ShelfCheckIn's own download budget.
  uint32_t budgetMs = 0;
  // Polled during the join and between and during downloads. A true return
  // stops the check-in and reports it interrupted.
  bool (*shouldAbort)(void* context) = nullptr;
  void* context = nullptr;
};

enum class Outcome : uint8_t {
  Skipped,      // No server, no network, or the battery is too low.
  Ran,          // Joined Wi-Fi (or tried to) and checked in.
  Interrupted,  // shouldAbort() returned true.
};

struct Result {
  Outcome outcome = Outcome::Skipped;
  uint8_t saved = 0;  // Books saved or already on the card.
};

// The gate alone: a server has Shelf deliveries on, the battery is above the
// threshold (or USB is in), and there is a last-connected network. Logs why
// not. run() checks it too.
bool ready(const char* trigger);

Result run(const Options& options);

// For a check-in someone is waiting on (a wake, or a Wi-Fi feature closing):
// give up joining sooner, and cap the whole check-in.
constexpr uint32_t kInteractiveJoinTimeoutMs = 10000;
constexpr uint32_t kInteractiveBudgetMs = 45000;

// An Options::shouldAbort for those: true on a power press that starts after
// the button was seen released, so a press still held from waking the reader
// does not count. Pass a fresh NewPress as the context.
struct NewPress {
  bool released = false;
};
bool newPowerPress(void* context);

}  // namespace ShelfHeadlessCheckIn
