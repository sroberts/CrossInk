#include "ShelfBriefs.h"

#include <FsHelpers.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <Logging.h>

#include <cstring>

#include "CrossPointState.h"
#include "RecentBooksStore.h"
#include "ShelfBriefName.h"
#include "activities/home/BookActions.h"
#include "sync/BookSyncFile.h"
#include "sync/SyncPending.h"

namespace ShelfBriefs {
namespace {

// Bounds one Home visit after Keep Briefs is lowered a long way; the rest go
// on the next visit.
constexpr int kMaxDeletionsPerRefresh = 16;

struct Pick {
  char date[ShelfBriefName::kDateLength + 1] = {};
  std::string name;
  bool found() const { return !name.empty(); }
};

// One pass over the folder: the dated brief count, the newest, and the oldest
// that may be deleted, which is never the newest or the book last opened.
// Two strings at most, so a folder of a year of briefs costs no more heap than
// a folder of three.
bool scan(const std::string& openPath, int& count, Pick& newest, Pick& oldest) {
  count = 0;
  newest = Pick{};
  oldest = Pick{};
  HalFile dir = Storage.open(kFolder);
  if (!dir) return false;
  if (!dir.isDirectory()) {
    dir.close();
    return false;
  }
  // Shelf's names are ~40 bytes; a longer one is truncated, fails the date
  // check and is left alone.
  char name[128];
  char date[ShelfBriefName::kDateLength + 1];
  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    const bool directory = entry.isDirectory();
    entry.getName(name, sizeof(name));
    entry.close();
    if (directory || name[0] == '.' || !ShelfBriefName::date(name, date)) continue;
    ++count;
    if (!newest.found() || ShelfBriefName::newer(date, name, newest.date, newest.name.c_str())) {
      memcpy(newest.date, date, sizeof(date));
      newest.name = name;
    }
    if (openPath == std::string(kFolder) + "/" + name) continue;
    if (!oldest.found() || ShelfBriefName::newer(oldest.date, oldest.name.c_str(), date, name)) {
      memcpy(oldest.date, date, sizeof(date));
      oldest.name = name;
    }
  }
  const bool ok = !FsHelpers::directoryIterationFailed(dir);
  dir.close();
  if (!ok) LOG_ERR("BRIEF", "Listing %s failed", kFolder);
  // With one deletable brief left, it may be the newest: that one stays.
  if (oldest.found() && oldest.name == newest.name) oldest = Pick{};
  return ok;
}

// The file browser's Delete, minus the UI.
bool deleteBrief(const std::string& path) {
  library::invalidateLibraryIndex();
  BookActions::clearFileMetadata(path);
  if (!Storage.remove(path.c_str())) {
    LOG_ERR("BRIEF", "Could not delete %s", path.c_str());
    return false;
  }
  SyncPending::removePath(path);
  BookSyncFile::onDeleted(path);
  RECENT_BOOKS.removeByPath(path);
  LOG_INF("BRIEF", "Deleted old brief %s", path.c_str());
  return true;
}

}  // namespace

bool refresh(uint8_t keepSetting, std::string& newestPath) {
  newestPath.clear();
  const uint8_t keep = ShelfBriefName::keepCount(keepSetting);
  const std::string& openPath = APP_STATE.openEpubPath;
  int count = 0;
  Pick newest;
  Pick oldest;
  if (!scan(openPath, count, newest, oldest)) return false;

  for (int deleted = 0; keep > 0 && count > keep && oldest.found() && deleted < kMaxDeletionsPerRefresh; ++deleted) {
    if (!deleteBrief(std::string(kFolder) + "/" + oldest.name)) break;
    if (!scan(openPath, count, newest, oldest)) break;
  }

  if (!newest.found()) return false;
  newestPath = std::string(kFolder) + "/" + newest.name;
  return true;
}

}  // namespace ShelfBriefs
