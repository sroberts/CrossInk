#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// URL rules for Shelf deliveries, kept free of Arduino and network types so
// they can be tested natively.
//
// Shelf serves an account's pending deliveries as an OPDS feed at
// <catalog root>/deliveries. Each entry's <id> is urn:shelf:delivery:<n>, its
// acquisition link ends in /<n>.epub, and the reader confirms a saved book by
// POSTing to the same path with /ack in place of .epub. Deriving the ack from
// the download URL rather than from the catalog root keeps it right behind a
// proxy that mounts Shelf under a path prefix.
namespace ShelfDeliveryUrls {

constexpr std::string_view kIdPrefix = "urn:shelf:delivery:";
constexpr std::string_view kEpubSuffix = ".epub";

// <catalog root>/deliveries, with any trailing slash on the root dropped.
inline std::string feedUrl(std::string_view catalogRoot) {
  while (!catalogRoot.empty() && catalogRoot.back() == '/') catalogRoot.remove_suffix(1);
  std::string url(catalogRoot);
  url += "/deliveries";
  return url;
}

// The delivery number in an entry id, or false for anything that is not one.
inline bool parseId(std::string_view entryId, uint32_t& id) {
  if (entryId.substr(0, kIdPrefix.size()) != kIdPrefix) return false;
  const std::string_view digits = entryId.substr(kIdPrefix.size());
  if (digits.empty() || digits.size() > 9) return false;  // fits in uint32_t
  uint32_t value = 0;
  for (const char c : digits) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + static_cast<uint32_t>(c - '0');
  }
  if (value == 0) return false;
  id = value;
  return true;
}

// The ack URL for a delivery's download URL: ".../<id>.epub" becomes
// ".../<id>/ack". False when the download URL does not name that delivery,
// so a feed that changed shape is never acknowledged against the wrong book.
inline bool ackUrl(std::string_view downloadUrl, uint32_t id, std::string& out) {
  if (downloadUrl.size() < kEpubSuffix.size() ||
      downloadUrl.substr(downloadUrl.size() - kEpubSuffix.size()) != kEpubSuffix) {
    return false;
  }
  std::string_view stem = downloadUrl.substr(0, downloadUrl.size() - kEpubSuffix.size());
  const std::string idText = std::to_string(id);
  if (stem.size() <= idText.size() || stem.substr(stem.size() - idText.size()) != idText ||
      stem[stem.size() - idText.size() - 1] != '/') {
    return false;
  }
  out.assign(stem);
  out += "/ack";
  return true;
}

}  // namespace ShelfDeliveryUrls
