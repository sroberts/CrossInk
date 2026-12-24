#pragma once

#include <cstdint>
#include <string>

// Shelf morning briefs on the card. A check-in saves each brief to kFolder
// (the feed marks them); Home opens the newest and keeps only the last few.
namespace ShelfBriefs {

constexpr char kFolder[] = "/Shelf/Briefs";

// Finds the newest dated brief in kFolder and, when keepSetting (the Keep
// Briefs index) allows fewer than are there, deletes the oldest along with
// their cache, bookmarks, clippings and Recent entry. The book last opened is
// never deleted. Returns false when there is no brief; newestPath is then
// empty. Runs in the full app (Home), not in a headless check-in boot, so every
// store it touches is available.
bool refresh(uint8_t keepSetting, std::string& newestPath);

}  // namespace ShelfBriefs
