#pragma once

#include <cstdint>
#include <functional>

struct OpdsServer;

// Fetches what a Shelf server has queued for this reader and saves it.
//
// Shelf (github.com/sroberts/shelf) serves an account's pending deliveries as
// an OPDS feed at <catalog root>/deliveries. A check-in downloads each entry
// into /Shelf on the SD card and then POSTs <download path>/ack so Shelf drops
// it from the feed. A book that fails to download is not acknowledged and
// comes back next time. See docs/development/shelf-deliveries.md.
//
// Blocking: call with Wi-Fi already connected, from the main loop task.
namespace ShelfCheckIn {

// Deliveries saved per check-in. The rest stay queued for the next one.
constexpr uint8_t kMaxPerCheckIn = 5;
// Wall-clock budget for the downloads. A run that hits it stops between books.
constexpr uint32_t kDownloadBudgetMs = 120000;

enum class Status : uint8_t {
  Ok,            // The feed was read; see the counts for what happened to each book.
  Unauthorized,  // Shelf refused the username or password.
  Unreachable,   // No answer from the server.
  FeedFailed,    // Any other failure to fetch or parse the feed.
  OutOfMemory,
};

struct Result {
  Status status = Status::FeedFailed;
  uint8_t saved = 0;   // Downloaded and acknowledged (or already on the card).
  uint8_t failed = 0;  // Left queued on Shelf: download or ack failed.
  bool more = false;   // Shelf has more than this run fetched.
};

// progress(index, total) runs before each download, index counted from 1.
struct Callbacks {
  void (*progress)(void* context, uint8_t index, uint8_t total) = nullptr;
  void* context = nullptr;
  std::function<bool()> shouldCancel;  // HttpDownloader's cancel hook takes a std::function.
};

// The first OPDS server with Shelf deliveries turned on, or nullptr.
const OpdsServer* findServer();

Result run(const OpdsServer& server, const Callbacks& callbacks);

}  // namespace ShelfCheckIn
