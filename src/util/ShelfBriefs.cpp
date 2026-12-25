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

struct Scan {
  // Dated briefs in the folder, the open one included.
  int count = 0;
  // The book last opened is one of them, and how many are newer than it.
  bool openFound = false;
  int newerThanOpen = 0;
  Pick newest;
  // Oldest deletable: never the newest or the open one.
  Pick oldest;

  // Briefs past Keep Briefs. When the open brief is older than the newest
  // `keep`, it is kept on top of them, so it never costs a newer one its place.
  int excess(const uint8_t keep) const {
    const bool openKeptExtra = openFound && newerThanOpen >= keep;
    return count - (openKeptExtra ? 1 : 0) - keep;
  }
};

// The open book's name when it is a dated brief directly in kFolder, else "".
const char* openBriefName(const std::string& openPath) {
  constexpr size_t kPrefix = sizeof(kFolder) - 1;
  if (openPath.size() <= kPrefix + 1 || openPath.compare(0, kPrefix, kFolder) != 0 || openPath[kPrefix] != '/') {
    return "";
  }
  const char* name = openPath.c_str() + kPrefix + 1;
  return strchr(name, '/') ? "" : name;
}

// One pass over the folder: the dated brief count, the newest, and the oldest
// that may be deleted, which is never the newest or the book last opened.
// Two strings at most, so a folder of a year of briefs costs no more heap than
// a folder of three.
bool scan(const std::string& openPath, Scan& result) {
  result = Scan{};
  Pick& newest = result.newest;
  Pick& oldest = result.oldest;
  const char* openName = openBriefName(openPath);
  char openDate[ShelfBriefName::kDateLength + 1] = {};
  const bool openDated = openName[0] != '\0' && ShelfBriefName::date(openName, openDate);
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
    ++result.count;
    if (!newest.found() || ShelfBriefName::newer(date, name, newest.date, newest.name.c_str())) {
      memcpy(newest.date, date, sizeof(date));
      newest.name = name;
    }
    if (openDated && strcmp(name, openName) == 0) {
      result.openFound = true;
      continue;
    }
    if (openDated && ShelfBriefName::newer(date, name, openDate, openName)) ++result.newerThanOpen;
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
  Scan state;
  if (!scan(openPath, state)) return false;

  for (int deleted = 0; keep > 0 && state.excess(keep) > 0 && state.oldest.found() && deleted < kMaxDeletionsPerRefresh;
       ++deleted) {
    if (!deleteBrief(std::string(kFolder) + "/" + state.oldest.name)) break;
    if (!scan(openPath, state)) break;
  }

  if (!state.newest.found()) return false;
  newestPath = std::string(kFolder) + "/" + state.newest.name;
  return true;
}

}  // namespace ShelfBriefs
