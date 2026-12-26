#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// Pure rules for Shelf morning briefs saved under /Shelf/Briefs. Shelf names
// each one "<author> - <title> YYYY-MM-DD.epub", so the date just before the
// extension orders them even if the brief's title is changed on the server.
namespace ShelfBriefName {

constexpr size_t kDateLength = 10;  // YYYY-MM-DD

// Keep Briefs setting index -> how many to keep; 0 keeps them all.
inline uint8_t keepCount(uint8_t setting) {
  static constexpr uint8_t kCounts[] = {3, 7, 14, 30, 0};
  return setting < sizeof(kCounts) ? kCounts[setting] : 7;
}

// Copies the YYYY-MM-DD that ends the name before ".epub" (any case) into
// out. A name without one is not a brief this firmware dates, so it is never
// opened as the newest or pruned.
inline bool date(const char* name, char (&out)[kDateLength + 1]) {
  if (!name) return false;
  const size_t length = strlen(name);
  constexpr size_t kExtension = 5;  // ".epub"
  if (length < kDateLength + kExtension) return false;
  const char* ext = name + length - kExtension;
  static constexpr char kEpub[] = ".epub";
  for (size_t i = 0; i < kExtension; ++i) {
    char c = ext[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != kEpub[i]) return false;
  }
  const char* d = ext - kDateLength;
  for (size_t i = 0; i < kDateLength; ++i) {
    const bool dash = i == 4 || i == 7;
    if (dash ? d[i] != '-' : (d[i] < '0' || d[i] > '9')) return false;
  }
  memcpy(out, d, kDateLength);
  out[kDateLength] = '\0';
  return true;
}

// Newest first: later date, then (two briefs on one day) the later name.
inline bool newer(const char* dateA, const char* nameA, const char* dateB, const char* nameB) {
  const int byDate = strcmp(dateA, dateB);
  if (byDate != 0) return byDate > 0;
  return strcmp(nameA, nameB) > 0;
}

}  // namespace ShelfBriefName
