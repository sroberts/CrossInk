#include "ShelfCheckIn.h"

#include <AppVersion.h>
#include <Arduino.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <OpdsFeedParser.h>
#include <SecureHttpClient.h>
#include <ZipFile.h>

#include <algorithm>
#include <string>

#include "OpdsServerStore.h"
#include "network/HttpDownloader.h"
#include "network/HttpRedirectPolicy.h"
#include "network/OpdsCatalogClient.h"
#include "util/BookCacheUtils.h"
#include "util/OpdsFeedError.h"
#include "util/ShelfBriefs.h"
#include "util/ShelfDeliveryUrls.h"
#include "util/StringUtils.h"
#include "util/UrlUtils.h"

namespace ShelfCheckIn {
namespace {

constexpr char kFolder[] = "/Shelf";
constexpr size_t kDownloadBufferSize = 2048;  // Same as the OPDS browser.
constexpr uint32_t kAckTimeoutMs = 15000;

bool isEpub(const std::string& path) {
  ZipFile zip(path);
  size_t size = 0;
  return zip.getInflatedFileSize("META-INF/container.xml", &size) && size > 0;
}

Status feedStatus(const HttpDownloader::DownloadError error, const HttpRequestDiagnostics& diagnostics) {
  if (error == HttpDownloader::UNAUTHORIZED) return Status::Unauthorized;
  switch (classifyFeedFailure(diagnostics, error != HttpDownloader::OK)) {
    case OpdsFeedError::Unauthorized:
    case OpdsFeedError::Redirected:
      return Status::Unauthorized;
    case OpdsFeedError::Unreachable:
      return Status::Unreachable;
    default:
      return Status::FeedFailed;
  }
}

// POST <download path>/ack. Shelf answers 204 and treats a repeat as a no-op,
// so a lost response only costs one more ack next time. Credentials go only
// to the catalog's own origin, as for every other request to it.
bool acknowledge(const OpdsServer& server, const std::string& url) {
  HttpRedirectPolicy::Url target;
  HttpRedirectPolicy::Url origin;
  if (!HttpRedirectPolicy::parseUrl(url, target) ||
      !HttpRedirectPolicy::parseUrl(UrlUtils::ensureProtocol(server.url), origin)) {
    LOG_ERR("SHELF", "Bad ack URL: %s", UrlUtils::forLog(url).c_str());
    return false;
  }
  freeink::SecureHttpClient http;
  http.setTimeout(kAckTimeoutMs);
  // SecureNet does not expose a CA bundle yet; matches HttpDownloader and KOSync.
  http.setInsecure();
  if (!http.begin(url)) {
    LOG_ERR("SHELF", "Ack URL rejected: %s", UrlUtils::forLog(url).c_str());
    return false;
  }
  http.setUserAgent(AppVersion::userAgent());
  if (HttpRedirectPolicy::shouldSendAuthorization(target, origin, !server.username.empty())) {
    http.setBasicAuth(server.username, server.password);
  }
  const int status = http.sendRequest("POST", std::string());
  http.end();
  if (status < 200 || status >= 300) {
    LOG_ERR("SHELF", "Ack failed (HTTP %d): %s", status, UrlUtils::forLog(url).c_str());
    return false;
  }
  return true;
}

}  // namespace

const OpdsServer* findServer() {
  const auto& servers = OPDS_STORE.getServers();
  const auto it = std::find_if(servers.begin(), servers.end(),
                               [](const OpdsServer& server) { return server.shelfDeliveries && !server.url.empty(); });
  return it == servers.end() ? nullptr : &*it;
}

Result run(const OpdsServer& server, const Callbacks& callbacks) {
  Result result;

  // Heap, not stack: each entry carries a 257-byte description plus strings.
  // Freed when the run returns.
  auto entries = makeUniqueNoThrow<OpdsEntry[]>(kMaxPerCheckIn);
  if (!entries) {
    LOG_ERR("SHELF", "No memory for %u feed entries", static_cast<unsigned>(kMaxPerCheckIn));
    result.status = Status::OutOfMemory;
    return result;
  }

  // DownloadOptions borrows these for each synchronous call below.
  const std::string authorizationOrigin = UrlUtils::ensureProtocol(server.url);
  const std::string feedUrl = ShelfDeliveryUrls::feedUrl(authorizationOrigin);
  std::string finalFeedUrl;
  size_t entryCount = 0;
  {
    OpdsFeedParser parser(entries.get(), kMaxPerCheckIn);
    OpdsCatalogClient client;
    HttpDownloader::DownloadOptions options;
    options.transport = HttpDownloader::Transport::WOLFSSL;
    options.authorizationOrigin = authorizationOrigin;
    options.finalUrl = &finalFeedUrl;
    HttpRequestDiagnostics diagnostics;
    const auto error = client.get(
        feedUrl, [&parser](const uint8_t* data, const size_t length) { return parser.write(data, length) == length; },
        server.username, server.password, std::move(options), &diagnostics);
    parser.flush();
    if (error != HttpDownloader::OK || !parser) {
      LOG_ERR("SHELF", "Feed fetch failed (error %d, HTTP %d, parser %d): %s", static_cast<int>(error),
              diagnostics.status, static_cast<int>(parser.getErrorReason()), UrlUtils::forLog(feedUrl).c_str());
      result.status = error == HttpDownloader::OK ? Status::FeedFailed : feedStatus(error, diagnostics);
      return result;
    }
    entryCount = parser.getEntryCount();
    result.more = parser.wasTruncated();
  }
  if (finalFeedUrl.empty()) finalFeedUrl = feedUrl;
  result.status = Status::Ok;

  uint8_t total = 0;
  for (size_t i = 0; i < entryCount; ++i) {
    if (entries[i].type == OpdsEntryType::BOOK) ++total;
  }
  LOG_INF("SHELF", "%u deliveries waiting%s", static_cast<unsigned>(total), result.more ? " (more queued)" : "");
  if (total == 0) return result;

  if (!Storage.mkdir(kFolder) && !Storage.exists(kFolder)) {
    LOG_ERR("SHELF", "Could not create %s", kFolder);
    result.failed = total;
    return result;
  }

  const unsigned long started = millis();
  uint8_t index = 0;
  bool wroteBook = false;
  for (size_t i = 0; i < entryCount; ++i) {
    const OpdsEntry& entry = entries[i];
    if (entry.type != OpdsEntryType::BOOK) continue;
    ++index;
    if (millis() - started >= kDownloadBudgetMs) {
      LOG_INF("SHELF", "Download budget spent; %u left for next time", static_cast<unsigned>(total - index + 1));
      result.more = true;
      break;
    }
    if (callbacks.shouldCancel && callbacks.shouldCancel()) {
      result.more = true;
      break;
    }

    uint32_t id = 0;
    const std::string downloadUrl = UrlUtils::resolveReference(finalFeedUrl, entry.href);
    std::string ackUrl;
    if (!ShelfDeliveryUrls::parseId(entry.id, id) || !ShelfDeliveryUrls::ackUrl(downloadUrl, id, ackUrl)) {
      // Not something this firmware knows how to confirm, so never fetch it:
      // an unacknowledged download would be fetched again every check-in.
      LOG_ERR("SHELF", "Skipping unrecognised entry %s", entry.id.c_str());
      ++result.failed;
      continue;
    }
    if (callbacks.progress) callbacks.progress(callbacks.context, index, total);

    // Shelf names the file in Content-Disposition; the title is the fallback.
    // A morning brief goes in its own folder, which Home opens and prunes.
    const char* folder = kFolder;
    if (entry.shelfBrief) {
      if (Storage.mkdir(ShelfBriefs::kFolder) || Storage.exists(ShelfBriefs::kFolder)) {
        folder = ShelfBriefs::kFolder;
      } else {
        LOG_ERR("SHELF", "Could not create %s; saving the brief to %s", ShelfBriefs::kFolder, kFolder);
      }
    }
    std::string destination = folder;
    destination += '/';
    destination +=
        StringUtils::sanitizeFilename(entry.title.empty() ? ("delivery-" + std::to_string(id)) : entry.title);
    destination += ".epub";

    HttpDownloader::DownloadOptions options;
    options.shouldCancel = callbacks.shouldCancel;
    options.bufferSize = kDownloadBufferSize;
    options.reserveFullRecord = true;
    options.transport = HttpDownloader::Transport::WOLFSSL;
    options.authorizationOrigin = authorizationOrigin;
    options.stageAsPart = true;
    options.useServerFilename = true;
    options.checkFreeSpace = true;
    options.validate = isEpub;
    std::string resolvedPath;
    options.resolvedPath = &resolvedPath;
    const auto error = HttpDownloader::downloadToFile(downloadUrl, destination, nullptr, nullptr, server.username,
                                                      server.password, options);

    if (error == HttpDownloader::OK) {
      wroteBook = true;
      // A replaced book must not reopen on a stale layout cache.
      if (!clearBookCachePreservingUserState(resolvedPath, true)) {
        LOG_ERR("SHELF", "Saved but cache refresh failed: %s", resolvedPath.c_str());
      }
    } else if (error == HttpDownloader::FILE_EXISTS) {
      // Re-sent after a lost ack, or queued twice: the card already has it.
      LOG_INF("SHELF", "Already on the card: %s", resolvedPath.c_str());
    } else if (error == HttpDownloader::ABORTED) {
      // Cancelled: not a failure, and the rest stay queued.
      result.more = true;
      break;
    } else {
      LOG_ERR("SHELF", "Download failed (%d): %s", static_cast<int>(error), UrlUtils::forLog(downloadUrl).c_str());
      ++result.failed;
      if (error == HttpDownloader::INSUFFICIENT_SPACE) break;  // The next book will not fit either.
      continue;
    }

    if (acknowledge(server, ackUrl)) {
      ++result.saved;
      LOG_INF("SHELF", "Delivered %u: %s", static_cast<unsigned>(id), resolvedPath.c_str());
    } else {
      // The book is saved; the next check-in finds it on the card and acks again.
      ++result.failed;
    }
  }

  if (wroteBook) library::invalidateLibraryIndex();
  return result;
}

}  // namespace ShelfCheckIn
