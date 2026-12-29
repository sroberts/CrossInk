# Design: Shelf Deliveries and Scheduled Check-In

Status: Phase 1 (Shelf side) implemented on Shelf branch `feat/deliveries`; Phase 2 (manual check-in) implemented on
CrossInk branch `feat/shelf-check-in`; Phase 3 (scheduled check-in) implemented on `feat/shelf-timed-check-in`, not
yet measured on hardware; Phases 4-5 implemented on Shelf branches `feat/auto-deliver` and `feat/morning-brief`;
Phase 6 (X3/X4 check-in) implemented on `feat/shelf-sleep-check-in`, not yet run on hardware; Phase 7 (briefs on
the reader) implemented on `feat/shelf-briefs` and Shelf `feat/morning-brief`. Spans this repo and
`sroberts/shelf`.

## Goal

[Shelf](https://github.com/sroberts/shelf) should be able to put books on the reader without anyone touching
either device. On a fixed schedule (one hour by default) the reader wakes, joins one preferred Wi-Fi network if
it is in range, asks Shelf for anything queued for it, downloads it, and goes back to sleep. The long-term use is a
news brief that Shelf builds every morning and the reader has waiting when it is picked up.

Out of scope for v1: deleting or expiring files on the reader, two-way sync of files, and uploading progress or
stats during a check-in (KOReader sync already covers progress).

## Decisions So Far

| Question | Decision |
| --- | --- |
| Target device | Xteink X4 Pro (ESP32-S3) first; Sticky gets it for free. |
| X3 / X4 (ESP32-C3) | No timer. Check in on the way to sleep and on wake (Phase 6; see below). |
| Protocol | An OPDS acquisition feed of pending deliveries, using the reader account and OPDS client the reader already has. |
| Receipts | The reader confirms each saved file with `POST /opds/deliveries/<id>/ack`. A complete send only marks the item "sent". |
| Folder | Deliveries are saved to `/Shelf` on the SD card. |

## Hardware Constraint That Shapes Everything

- **X3/X4 cannot wake on a timer while on battery.** The C3 sleep path drives the battery latch (GPIO13) LOW
  (`lib/hal/HalPowerManager.cpp:170-182`), and the board profile documents that as the battery power-off
  (`freeink-sdk/libs/hardware/BoardConfig/include/BoardConfig.h:1065-1071`). The next boot is a cold
  `ESP_RST_POWERON` that the firmware treats as a power-button press (`lib/hal/HalGPIO.cpp:472-474`). Nothing is
  running, so no timer can fire.
- **S3 boards stay powered in sleep.** The S3 path holds the latches HIGH through sleep
  (`lib/hal/HalPowerManager.cpp:184-194`), so the RTC timer can be armed next to the power-button wake source.
- **The X4 Pro has the parts the scheduler needs.**
  - A BM8563 RTC gives wall-clock time for a morning check.
  - A CW2017 fuel gauge gives battery percentage for a low-battery skip.
  - Both are in `BoardConfig.h`, in the `XTEINK_X4_PRO` profile starting at line 1936.

## Architecture

```
          Shelf (shelf serve)                                    CrossInk reader (X4 Pro)
 ┌──────────────────────────────────────┐            ┌──────────────────────────────────────────┐
 │ enqueue: CLI / REST / MCP / web UI   │            │ deep sleep ── RTC timer ──► timer wake    │
 │ auto-deliver shelves, morning brief  │            │   headless boot: SD + settings only       │
 │            │                         │            │   join preferred SSID (bounded timeout)   │
 │            ▼                         │   HTTPS    │   GET /opds/deliveries  (Basic auth)      │
 │ progress.db: deliveries table  ◄─────┼────────────┤   GET /opds/book/<sha>.epub  (each item)  │
 │ /opds/deliveries feed (per account)  │            │   validate, write, refresh library index  │
 │ mark delivered on complete send      │            │   arm next timer ──► deep sleep           │
 └──────────────────────────────────────┘            └──────────────────────────────────────────┘
```

The reader always initiates. Shelf may be on the LAN or behind Outpost/Funnel; it never needs to reach the reader,
which is asleep nearly all the time anyway.

---

## Shelf Side

### Deliveries store

- Add a `deliveries` table to `progress.db`, the durable per-account store. The library index is a deletable cache
  (`internal/library/db.go:105-113`), so delivery state must not live there.
- Follow the existing pattern for new tables: `CREATE TABLE IF NOT EXISTS` from a new `ensureDeliveries()` chained
  off `ensureSelfRegistered()` (`internal/kosync/store.go:129-152`), with no schema-version bump.

```sql
CREATE TABLE IF NOT EXISTS deliveries (
  id           INTEGER PRIMARY KEY,
  username     TEXT NOT NULL,          -- reader account
  sha256       TEXT NOT NULL,          -- book identity, as highlights use
  title        TEXT NOT NULL,          -- for listing, even if the book later leaves the index
  source       TEXT NOT NULL,          -- 'manual' | 'shelf:<name>' | 'brief'
  enqueued_at  INTEGER NOT NULL,
  sent_at      INTEGER,                -- last complete send of the file
  delivered_at INTEGER,                -- set by the reader's ack; NULL = pending
  attempts     INTEGER NOT NULL DEFAULT 0,
  UNIQUE (username, sha256)
);
```

- Key by SHA-256, as `highlights` do (`internal/kosync/highlights.go:24-28`). The OPDS acquisition URL already uses
  it (`internal/opds/catalog.go:374-376`).
- A metadata edit changes the hash, so pending rows need re-keying in the same place `MoveHighlights` runs
  (`highlights.go:218-221`).
- `DeleteUser` (`store.go:411`) must also delete the account's delivery rows.

### Feed: `GET /opds/deliveries`

- An acquisition feed of the caller's **pending** (not yet acknowledged) deliveries, oldest first.
- Each entry's acquisition link is `/opds/deliveries/<id>.epub`, not the shared `/opds/book/<sha>` route, so the
  download handler knows which delivery row it is serving and can check that the row belongs to the caller.
- Phase 1 queues EPUBs only. The firmware downloads only `application/epub+zip` links (`compat.go:51-57`), so
  enqueueing a PDF, TXT or XTC is refused with a clear error rather than queued and never fetched.
- Keep within the firmware parser's limits (`internal/opds/compat.go`):
  - at most `DefaultPageSize` (48) entries, with no pagination needed in practice
  - an `application/epub+zip` acquisition link on each entry
  - absolute-path hrefs only
  - the existing byte caps on title, author and id fields
- Each entry's id is `urn:shelf:delivery:<id>`, so the reader can log it.
- The feed needs the account name. Today `authed()` discards it (`internal/opds/server.go:132`, `:138`).
  - Pass the user through the request context.
  - Both `Identify` and Basic auth can set it.
  - Existing handlers ignore it.
- Leave it out of the root navigation feed, or list it only when non-empty. Other OPDS clients then see no change.

### Sent and delivered

- The delivery download handler wraps the `ResponseWriter` to count bytes. It sets `sent_at` only when a non-Range
  `GET` wrote the file's full size without a write error. `http.ServeContent` does not report completion, which is
  why the writer needs wrapping. Every request increments `attempts`.
- **Ack:** `POST /opds/deliveries/<id>/ack`, with the same Basic auth, sets `delivered_at`.
  - The reader sends it only after the file validated and was renamed into place, or after `FILE_EXISTS`.
  - It answers `204` and is idempotent: a repeated ack is also `204`.
  - Another account's id, or an unknown one, gets `404`, so ids cannot be probed.
  - The ack URL comes from the entry id `urn:shelf:delivery:<id>`, which the firmware parser keeps
    (`compat.go:14-19`). The reader builds the URL itself; the feed does not need a second link.
- An item stays in the feed until it is acknowledged. That covers both a truncated transfer and "every byte arrived,
  but the EPUB failed validation or the SD write failed".
- Because `sent_at` and `delivered_at` are separate, Shelf can show "sent, never confirmed" in the delivery list.
  An item stuck there points at the reader side.

### Enqueueing

- Put the logic on `api.Service` (`internal/api/service.go:61-81`), using a new `Deliveries` store field.
- Expose it in four places:
  - **REST:**
    - `POST /v1/deliveries` with `{account, book_id | sha256}`
    - `GET /v1/deliveries?account=` to list
    - `DELETE /v1/deliveries/{id}` to cancel or resend
    - Add the routes to the `routes` table (`internal/api/rest.go:96-149`) and to `openapi.json`;
      `TestOpenAPIMatchesRoutes` enforces both.
  - **MCP:** `deliver_to_reader` and `list_deliveries` tools (`internal/api/mcp.go:218+`).
  - **CLI:** `shelf deliver <query> [--account NAME]`.
  - **Web UI:** a "Send to reader" action on the book view.
- These are admin-only automatically, because reader accounts are refused outside OPDS and kosync
  (`cmd/shelf/cmd_serve.go:138-148`).

### Auto-deliver shelves (Phase 4)

- Add `deliver_to = "<account>"` to a `[[shelf]]` in `shelves.toml` (`internal/library/shelves.go:30-43`).
- After each scan or import (`svc.OnImport` / `poller.OnImport`), enqueue any member not yet in `deliveries`.
- A query shelf such as `series:Mail` then forwards newsletters to the reader without new code.

**As built:**

- Set it with `shelf shelf deliver-to SHELF ACCOUNT` (or `--off`), `--deliver-to` on `shelf shelf create`, or
  `deliver_to` in `shelves.toml`. The index stores it in a new `shelves.deliver_to` column (schema v4, migrated in
  place).
- `Service.AutoDeliver` uses a new `EnqueueNewDelivery`, which inserts only if the book was never queued for that
  account. The manual `EnqueueDelivery` resends a confirmed book, which a pass after every scan would turn into a
  loop. A book the reader confirmed and then deleted stays deleted.
- `shelf serve` runs it after the start-up scan, on every import, and every 15 minutes. The timer catches query
  shelves whose membership changed through a metadata or genre edit, and CLI edits made from another process.
- Skipped: books that aren't EPUB, and books a sync already put on a device whose `reader_account` is that account.

### Keeping `shelf sync` from duplicating deliveries (Phase 4)

The planner matches only by manifest path or exact device path (`internal/sync/plan.go:375-403`). A delivered file
it has never heard of becomes an orphan, and the same book gets uploaded again elsewhere.

- Link a reader account to a configured device: `reader_account = "<name>"` on `[[device]]`.
- When a delivery completes, write a manifest entry for that device. It pins `DevicePath` to where the reader saved
  the file and records the SHA/DocID of the raw bytes served (`internal/sync/manifest.go:43-63`).
- The reader always saves to `/Shelf/<Content-Disposition filename>`. The filename is `Author - Title.epub`
  (`internal/opds/server.go:443-454`), so Shelf can compute the path.
- `/Shelf` is the same folder as Shelf's own on-device state directory `/shelf` (`internal/sync/manifest.go:228-230`),
  because FAT32 ignores case. Books sit beside `device.json` and `manifest.json`, which is harmless. The planner must
  not count delivered books there as orphans, and the manifest pinning above is what prevents that.

**As built, the pinning happens at sync time, not at ack time.** There are two reasons:

1. The firmware cleans the offered name itself (`StringUtils::sanitizeFilename`, which can shorten it), so Shelf
   can't predict the exact path.
2. Writing the manifest from the ack handler would race a running sync, which saves the whole manifest when it
   finishes.

How it works instead:

- Every sync path (`shelf sync`, the web/MCP sync, and the TUI) calls `syncrun.PinDeliveries`. When the device has
  a `reader_account`, it reads that account's confirmed deliveries and lists `/Shelf`.
- `sync.PinDelivered` matches each book by the offered name, ignoring case. Failing that, it accepts the only
  `.epub` there of exactly the book's size; with two candidates it doesn't guess.
- A match gets a manifest entry marked `delivered`.
- Only pinned paths are added to the planner's device map, so nothing else under `/Shelf` (including
  `manifest.json`) can be reported as an orphan or pruned.
- The planner compares a delivered entry against the library file's hash rather than the optimized bytes, so an
  optimizing device doesn't re-upload it.
- The planner never warns about or prunes a delivered entry that isn't on the shelf being synced.
- A pinned delivery whose file has disappeared from the card is forgotten.

### Morning brief (Phase 5)

- Add a scheduled job in `shelf serve`, next to the classifier and mail poller loops
  (`cmd/shelf/cmd_serve.go:325-346`), at a configured local time.
- Gather:
  - the last 24 h of mail-imported items (`internal/mailbox/poller.go:232-275`)
  - optionally, configured feeds
- Summarize with `ai.Client.Chat` (`internal/ai/client.go`, ~:248).
- Build the book with `epub.WriteSimple` (`internal/epub/build.go:18-36`).
  - `WriteSimple` takes plain paragraphs only. A brief needs headings, and probably links back to the source issues
    in the library, so extend `SimpleBook` with sections first.
- Import it to `Briefs/{date}`, then enqueue with `source='brief'`.
- Schedule the reader's morning check-in for a little after the brief job (see the next section).

**As built:**

- **Configuration:** `[brief]` in Shelf's `config.toml`:
  - `time` ("HH:MM"; unset means off)
  - `timezone` (IANA name; default is the server's zone)
  - `account` (default is `[kosync] user`, or the only account)
  - `title`
  - `lookback` (default 24h)
- **Code:** it lives in Shelf's `internal/brief`. `shelf serve` runs it, and `shelf brief` builds one by hand.
- **Sources:** mail books, found by their `urn:shelf:mail:` identifier, imported within the lookback, oldest first,
  up to 40.
- **Layout:** each issue is a section with its title, its sender, and the summary written when it was imported.
  An issue without a summary gets the start of its text instead.
  - With an LLM configured, one `Chat` call writes an opening overview. Without one, or if it fails, the brief
    opens with a count of the issues.
  - `SimpleBook` gained `Sections`, which become `h2` headings with nested table-of-contents entries. A book
    without sections builds exactly as before.
- **No links:** the brief doesn't link to the issues, because a link to another EPUB on the card isn't something
  the reader follows. Each section says the full issue is in the library.
- **Storage:** briefs are imported to `Briefs/` (series `Briefs`) with identifier `urn:shelf:brief:YYYY-MM-DD`,
  one per local day, and queued with source `brief`.
  - A day with no mail builds nothing.
  - A restart within 4 h after the brief time builds that day's brief late; a later restart skips it.
- **Feeds:** configured feeds are not a source yet.
- **Feed marker (Phase 7):** a brief's feed entry carries `<category scheme="urn:shelf:source" term="brief"/>`
  (`opds.SourceScheme`), so the reader can file it apart. Other deliveries carry no source category.
- **Reader setting:** set the reader's Morning Check to the hour after `[brief] time`. With `time = "05:30"`, a
  6 AM Morning Check finds it waiting.

---

## CrossInk Side

### Capability gate

- Add `CROSSINK_APP_CAP_TIMED_WAKE` to `include/AppCapabilities.h`.
  - On for S3 boards whose latches stay held in sleep: X4 Pro and Sticky.
  - Off for C3, and off in the simulator unless the smoke test forces it.
- Activities and settings read the capability helper, not raw device macros.
- The manual "Check Shelf now" action and its download code are **not** gated, and must stay within C3 heap limits.
  Phase 6 runs the same code on X3/X4.

### Settings

- New fields in `CrossPointSettings`, persisted as usual. Each one also needs its Settings UI row (`SettingsList`)
  and `tr(STR_*)` strings in `lib/I18n/translations/english.yaml`.
- Location: **Settings > System > Shelf** (as built; see Phase 3 below).

| Setting | Values | Default |
| --- | --- | --- |
| Check-in | Off / On | Off |
| Interval | 15 min, 30 min, 1 h, 2 h, 4 h | 1 h |
| Network | one of the saved SSIDs (`WifiCredentialStore`, max 8) | last connected |
| Morning check | Off / HH:MM local | Off |
| Skip below battery | Off, 10%, 20%, 30% | 20% |

- The server is not a setting here. Each OPDS server has a **Shelf Deliveries** toggle (`OpdsServer::shelfDeliveries`,
  on the device and in the web portal), and check-in uses the first server that has it on. This avoids storing an
  index that shifts when servers are removed, and keeps the credentials in one place. (Phase 2.)
- The feed URL is `<server root>/deliveries`, a fixed convention shared with Shelf. Discovering it from the root
  feed would cost one extra request on every check-in.

### Wake source and boot path

1. **Wake reason.** Add `HalGPIO::WakeupReason::Timer` for `ESP_RST_DEEPSLEEP` + `ESP_SLEEP_WAKEUP_TIMER`
   (`lib/hal/HalGPIO.cpp:462-484`). Today that combination falls through to `Other` and performs a full boot.

2. **Arming.** Add `HalPowerManager::setTimerWake(uint32_t seconds)` (0 = none). `startDeepSleep()` calls
   `esp_sleep_enable_timer_wakeup()` just before `esp_deep_sleep_start()` (`lib/hal/HalPowerManager.cpp:209-213`).
   Arming happens after `esp_sleep_config_gpio_isolate()`, so it cannot disturb the power-button wake set up there.

3. **Next-wake computation.** A pure function `ShelfCheckIn::secondsUntilNext(nowUtc, lastAttemptUtc, settings)`
   returns the sooner of two times:
   - `lastAttempt + interval`
   - the next local morning-check time, from the BM8563 via `halClock` / `trustedtime`

   `enterDeepSleep()` (`src/main.cpp:1236`) and the headless path both use it. A manual wake that checked in
   therefore resets the clock. Keep it pure so it gets a native CTest.

4. **Headless check-in.** In `setup()` (`src/main.cpp`), right after storage, `SETTINGS`, `APP_STATE`, and the
   OPDS/Wi-Fi stores load (~:1615-1625), and **before** `setupDisplayAndFonts()`:

   ```cpp
   if (wakeupReason == HalGPIO::WakeupReason::Timer && appCaps::timedWake()) {
     ShelfCheckIn::runHeadless();          // bounded; never touches display, frontlight, touch
     storage shutdown + setTimerWake(next) + powerManager.startDeepSleep(gpio);
   }
   ```

   - The panel was put to sleep showing the sleep screen. Without `display.begin()` it keeps showing it, so a check-in
     is invisible.
   - `SLEEP_FRAME_FILE` and `APP_STATE.showBootScreen` are left alone, so the next real wake looks exactly as it
     would have.
   - `startDeepSleep()` re-holds the display RESET and the rails through `powerDownRailsForSleep()`, so skipping
     display init leaves the pins in their sleep state.
   - **Power button during a check-in:** GPIO wake is not armed while awake. `runHeadless()` polls the power pin
     between steps. On a press it disconnects Wi-Fi, shuts storage down and `ESP.restart()`s. The restart boots as
     `Other`, which is a normal boot. A half-written download stays a `.part` file (`stageAsPart`), and the next
     check-in replaces it.

5. **Timer wake while on USB.** It behaves the same. The `AfterUSBPower` route is unrelated, because it covers
   cold `POWERON` resets only.

### `ShelfCheckIn::runHeadless()` — `src/network/ShelfCheckIn.{h,cpp}`

A plain function module, not an Activity: nothing is shown, and there is no render task yet.

1. **Gate.** Return early unless every check passes:
   - The feature is on.
   - A server and SSID are configured.
   - The battery is at or above the threshold, or USB is connected.
   - The interval has elapsed. This guards against a stray early wake.
2. **Join the preferred network.**
   - Factor the radio setup out of `WifiSelectionActivity::attemptConnection()`
     (`src/activities/network/WifiSelectionActivity.cpp:654-720`): STA mode, `persistent(false)`, all-channel scan,
     the `CrossPoint-Reader-<MAC>` hostname, and `begin()`.
   - Move it into a UI-free helper, `src/network/WifiConnect.{h,cpp}`, with
     `bool connectSaved(const char* ssid, uint32_t timeoutMs)`, so both paths share it.
   - Timeout 15 s. Hold a `WifiPowerSaveGuard` (`src/network/WifiPowerSaveGuard.h`) only for the downloads.
   - Do not scan for, or fall back to, other saved networks. Joining an unexpected network every hour is the
     surprise to avoid.
3. **Fetch the feed.**
   - `HttpDownloader::fetchUrl` streams the response into `OpdsParser`, with the WOLFSSL transport and Basic auth
     from `OpdsServer`.
   - This is the same pairing `OpdsBookBrowserActivity` uses (`src/activities/browser/OpdsBookBrowserActivity.cpp:674-705`).
4. **Download each entry**, at most 5 per check-in and with a total budget of 120 s.
   - Use `HttpDownloader::downloadToFile` with the options the OPDS browser uses (`:1070-1091`):
     - `stageAsPart`
     - `checkFreeSpace`
     - `reserveFullRecord`
     - `validate` (checks for `META-INF/container.xml`)
     - `useServerFilename` (so Shelf can predict the path)
   - Save into `/Shelf`, whatever the server's OPDS download folder is set to.
   - `shouldCancel` returns true when the power pin is pressed or the budget is spent.
   - `FILE_EXISTS` counts as success: the reader already has it. Because Shelf marks a row delivered only on a
     complete send, a retry after a lost acknowledgement does not create a duplicate.
   - After an overwrite, call `clearBookCachePreservingUserState(path, true)` (as at `:1111-1122`).
5. **Finish.**
   - `library::invalidateLibraryIndex()`.
   - Write `/.crosspoint/shelf_checkin.json` with:
     - last attempt and last success (UTC)
     - last result code
     - the paths of new items not yet seen (bounded to 8)
   - Wi-Fi off.
   - Before the index refresh, send `POST .../deliveries/<id>/ack` for each item that validated and was
     saved, or that already existed. A failed ack is only logged; the item comes back in the next feed, hits
     `FILE_EXISTS`, and is acknowledged then.

- **Heap:** no display buffers, fonts, or activity stack are loaded yet, so this runs with more free heap than any
  in-app network screen. No new long-lived allocations are needed: parser and download buffers are scoped to the
  call and freed before sleep.
- **Stack:** this runs on the main task, at the same depth as the OPDS browser's download path.
- **C3 constraint:** the same code runs on the C3 in Phase 6 from a minimal network boot. Do not use PSRAM-only
  buffers.

### Morning briefs on the reader (Phase 7) — implemented

- **Filing:** `OpdsParser` sets `OpdsEntry::shelfBrief` from the feed marker, which fits in the entry's existing
  padding. `ShelfCheckIn` saves those entries to `/Shelf/Briefs` instead of `/Shelf`.
- **Order:** Shelf names a brief `<author> - <title> YYYY-MM-DD.epub`. `util/ShelfBriefName.h` reads the date before
  the extension, so the order survives a changed `[brief] title`, and it doesn't depend on the X4's lagging clock.
  A file without that date is never opened or deleted.
- **Home:** `ShelfBriefs::refresh()` runs in `HomeActivity::onEnter()`. It finds the newest brief for a `Morning
  Brief` entry after Library, in the list and minimal layouts. The cover-grid layout has a fixed menu and doesn't
  show it.
- **Retention:** the same pass deletes the oldest briefs beyond **System > Shelf > Keep Briefs** (3, 7, 14, 30 or
  all; 7 by default).
  - It cleans up the way the file browser's Delete does: cache, bookmarks, clippings, sync state and the Recent
    entry.
  - It never deletes the newest brief or the book last opened, and deletes at most 16 per visit.
  - It runs in the full app rather than in a headless check-in boot, so every store it touches is loaded and the C3's
    network boot heap is left alone.
  - Each scan holds two names, not the folder's listing, so a year of briefs costs no more heap than three.

### Surfacing new items

- On the next real wake, if `shelf_checkin.json` lists unseen items, Home shows one toast ("2 new from Shelf") and
  clears the list.
- New files already appear in Recent/Library through the index refresh.
- Drawing a badge on the sleep screen during the headless wake was considered and rejected for v1. It would need
  display and font init on every check-in, which costs power, and partial refreshes would wear on the retained
  sleep image.

### Manual "Check Shelf now" (Phase 2, all devices) — implemented

- **Settings > System > Shelf > Check Shelf Now** (moved into the Shelf submenu in Phase 3) reboots into the
  minimal network boot (`NetworkBootTarget::SHELF_CHECKIN`) and opens `ShelfCheckInActivity` (`src/activities/network/`). If no server has Shelf Deliveries on, it says so
  before asking for Wi-Fi. Otherwise it joins Wi-Fi through the usual `WifiSelectionActivity`, then shows
  "Checking Shelf...", "Downloading N of M", and a result line. Back cancels between and during downloads.
- `ShelfCheckIn::run(server, callbacks)` (`src/network/ShelfCheckIn.{h,cpp}`) does steps 3-5 above and is what the
  headless path will call in Phase 3. It skips, and never downloads, an entry whose id is not
  `urn:shelf:delivery:<n>` or whose link is not `.../<n>.epub`: an item that can never be acknowledged would
  otherwise be fetched on every check-in.
- **Ack URL.** Derived from the download URL (`.../<n>.epub` becomes `.../<n>/ack`, `src/util/ShelfDeliveryUrls.h`)
  rather than from the server root, so it stays right behind a proxy that mounts Shelf under a path prefix.
  Basic credentials go with it only when it is on the catalog's own origin.
- **Deferred to Phase 3:** the UI-free `WifiConnect` helper (the manual path reuses `WifiSelectionActivity`),
  `shelf_checkin.json` and the Home toast (the manual screen shows the result itself), and a Quick Action.

### Scheduled check-in (Phase 3, X4 Pro and Sticky) — implemented

What shipped, and where it differs from the plan above:

- **Capability.** `CROSSINK_APP_CAP_TIMED_WAKE` (`include/AppCapabilities.h`) is 1 for X4 Pro and Sticky firmware,
  0 elsewhere and in every simulator profile. All timer code compiles out on the C3.
- **Settings** live under **Settings > System > Shelf**, next to Check Shelf Now: Check In Automatically, Check
  Every (15 min to 4 h, default 1 h), Morning Check (Off or 5-9 AM local, on the hour; shown only with an RTC), and
  Skip Below Battery (Never/10/20/30%, default 20%). Tables: `src/util/ShelfCheckInSchedule.h`.
  - **Network:** the last-connected saved network (`WIFI_STORE.getLastConnectedSsid()`), not a separate setting.
    It never falls back to another network.
  - **Server:** the first OPDS server with Shelf Deliveries on (Phase 2), not a separate setting.
- **Timer.** `HalPowerManager::setTimerWakeIn(seconds)` stores a deadline in `RTC_NOINIT` memory against
  `esp_rtc_get_time_us()`. Every `startDeepSleep()` arms the remaining time next to the power-button source, so a
  sleep that never recomputes it (a rejected power-button wake) still wakes on time. A power-on reset clears it;
  the delay is capped at 24 h against a corrupted deadline.
- **Next wake.** `ShelfCheckInSchedule::secondsUntilNext()` is pure and native-tested. The interval counts from the
  last attempt (kept in `RTC_NOINIT`, system-clock seconds); the morning time needs `trustedtime::trustedNow()`.
  The result is clamped to [60 s, interval]. A morning time within 10 min after an attempt is ignored, so a timer
  that fires a few seconds early cannot check in twice. Every timer wake counts as an attempt, including skips for
  low battery or missing setup, so nothing can fall into a one-minute wake loop.
- **Boot path.** `HalGPIO::WakeupReason::Timer` (deep-sleep reset + timer cause). On it, `setup()` skips
  `display.startBegin()`, loads SD, settings and state as usual, then `runTimedCheckInAndSleep()`:
  `ShelfScheduledCheckIn::runHeadless()`, re-save the library-scan token, record the battery log Sleep row, shut SD
  down, sleep the tilt sensor, re-arm, sleep. The battery log's Wake row carries route `Timer`, which stands in
  for the planned `CheckIn` event.
- **Wi-Fi.** `WifiConnect::connectSaved()` (`src/network/WifiConnect.{h,cpp}`) repeats the radio setup of
  `WifiSelectionActivity::attemptConnection()` with a 15 s timeout. `WifiSelectionActivity` itself was not moved
  onto it yet.
- **Power button.** Polled (`gpio.isPowerButtonPhysicallyPressed()`) during the join and between and during
  downloads. A press stops the check-in, shuts SD down, arms a one-shot RTC token (`UsbSleepWakeToken`) and
  restarts; the next boot treats it as a verified power-button wake.
- **Failures.** SD fails to mount on a timer wake: sleep and retry in an hour (the schedule is on the card). SD
  fails to shut down after a check-in: boot normally rather than cut power on an unflushed card.
- **Surfacing.** Instead of `shelf_checkin.json` and a Home toast, the count of books saved while asleep is kept in
  `RTC_NOINIT` and shown once on the next real wake through the existing pending-alert screen ("2 new from Shelf /
  Saved to the Shelf folder."). A silent restart keeps the count; power-off loses it, but the books are already in
  the library. This adds no SD writes per check-in.
- **Not done:** the power measurement below, and a simulator smoke test for the headless path (deep sleep is a
  no-op there, and the capability is off).

### Opportunistic check-in (Phase 6, X3 and X4) — implemented

You chose to check in both on the way to sleep and on wake. The X4 has no battery-backed clock, so it checks in on
every sleep.

- **Capability.** `CROSSINK_APP_CAP_SLEEP_CHECK_IN` is 1 for C3 firmware (X3/X4) and 0 elsewhere and in every
  simulator profile. `CROSSINK_APP_CAP_AUTO_CHECK_IN` (either kind) gates the shared settings.
- **Settings.** The same `Settings > System > Shelf` rows as Phase 3, minus Morning Check, which needs a timer.
  Check Every is shown only where a clock makes it meaningful: X3 yes, X4 no.
- **When it is due.** `ShelfCheckInSchedule::isDue()` is pure and native-tested.
  - Without a battery-backed clock (X4), every sleep is due and no wake is. `trustedtime` restores a floor after
    power-off, but that floor says nothing about how long the reader was off.
  - With one (X3's DS3231), both triggers are due once the interval has passed since the last attempt.
  - A clock that reads earlier than the last attempt has been reset, so it counts as due.
  - Every attempt counts, including skips for battery or a failed join.
- **On the way to sleep.** `enterDeepSleep()` decides while SD is still up, then does everything a sleep does: sleep
  screen, state saved, SD shut down, `display.deepSleep()`. Instead of cutting power, it arms an RTC token
  (`shelfSleepCheckInToken`) and restarts. That boot (`ESP_RST_SW` plus the token) never starts the display. It
  loads SD and settings, runs `ShelfSleepCheckIn::runForSleep()`, shuts SD down and powers off. The restart gives
  TLS a fresh heap, for the same reason every C3 network screen restarts into a minimal boot.
- **On wake.** After a verified power-button wake, and before the display starts, `runForWake()` checks in if one
  is due. It gives up joining after 10 s and stops the whole check-in after 45 s. Only a *new* power press stops
  it, not the press that woke the reader. It never runs after a silent restart, or after a check-in that power
  interrupted.
- **Shared runner.** `ShelfHeadlessCheckIn::run()` holds the gate (server, battery, last-connected network), the
  join, `ShelfCheckIn::run()` and the Wi-Fi shutdown. The timer path (Phase 3) now uses it too.
- **State.** The last attempt and the count of unseen books are kept in NVS (`shelfci`), because power-off clears
  RTC memory. That is one NVS write per attempt, and one more when books arrive. The count is shown once on the
  next real wake, through the same alert as Phase 3.
- **Power button during the sleep check-in.** Same as Phase 3: stop, shut SD down, arm `shelfCheckInWakeToken`,
  restart into a normal wake.
- **When a Wi-Fi feature closes (every board with automatic check-in).** Each Wi-Fi feature runs in a minimal
  network boot and `silentRestart()`s back to Home or the reader when it closes, usually after turning Wi-Fi off.
  `restartWithSilentToken()` is the shared exit hook.
  - **Decide before the restart.** If this boot was a network boot (anything except Check Shelf Now), the target is
    Home or the reader, and a check-in is due, it draws "Checking Shelf..." instead of "Loading" and sets
    `SILENT_REBOOT_SHELF_CHECK_IN` in the restart token.
  - **Check in on the next boot.** That boot checks in before the display starts, so the popup stays up meanwhile.
    It uses the wake limits: 10 s to join, 45 s in all, and only a new power press stops it. Then the alert
    shows the count.
  - **Why the next boot.** A check-in in place would run on a heap the feature fragmented, often after Wi-Fi is
    already off. The next boot starts fresh, and it rejoins the same network the feature just used.
  - **When it is due.** On the X3, X4 Pro and Sticky, once the interval has passed since the last attempt, as
    their clocks show. On the X4, the clock ran only while the reader was on, so it undercounts and the check-in
    happens less often than the interval; the next sleep checks in anyway.
  - **On timer boards** it counts as an attempt, so the next timer wake moves out a full interval.
- **Not done:** any hardware run.

---

## Power Budget (X4 Pro) — to be measured, not assumed

Hourly cost ≈ (time awake × current awake) + (sleep current × 1 h).

- **Unmeasured inputs:**
  - The time for a check-in with nothing queued: boot to SD to associate to one TLS GET to sleep. Probably several
    seconds.
  - The X4 Pro's deep-sleep current with the rails as `powerDownRailsForSleep()` leaves them.
- **Run before Phase 3 ships:** measure both on a USB power meter, with Check-in on vs off over 24 h, and pick the
  default interval from the result.
- **Tracking:** the battery diagnostic log (`BatteryDiagnosticLog`) should record a `CheckIn` event so drain can be
  tracked on real units.

## Phases

| # | Repo | Deliverable | Verifiable by |
| --- | --- | --- | --- |
| 1 | shelf | `deliveries` table, `/opds/deliveries` feed and download, ack endpoint, `shelf deliver` CLI + REST + MCP | `curl -u reader:pw .../opds/deliveries`; Go tests incl. a `firmware_test.go` parity case |
| 2 | CrossInk | `ShelfCheckIn` module, per-server Shelf Deliveries toggle, manual "Check Shelf now" | Simulator smoke test against a local `shelf serve`; device: queue a book, run the action |
| 3 | CrossInk | `WifiConnect` helper, `WakeupReason::Timer`, timer arming, headless boot path, settings, new-books alert (implemented) | X4 Pro serial log over a few hours; power meter |
| 4 | shelf | Auto-deliver shelves; device-manifest pinning for delivered files (implemented) | `shelf sync --dry-run` shows no duplicate after a delivery |
| 5 | shelf | Morning brief job + richer `SimpleBook` (implemented) | Brief appears in the feed at the configured time |
| 6 | CrossInk | X3/X4 opportunistic check-in (implemented) | X4 device test |
| 7 | both | Brief feed marker; `/Shelf/Briefs`, Home entry, Keep Briefs (implemented) | Home opens the newest brief; the eighth is pruned |

## Testing

- **Native CTest (`test/`):**
  - `secondsUntilNext()`: interval only, morning time ahead or behind, DST/UTC-offset edges (see the TZ sign note in
    `.claude/CONTEXT.md`), and a clock that has never been set.
  - Feed-entry filtering and the item cap.
- **Simulator:** `esp_deep_sleep_start()` is a no-op there, so add an `OpdsCatalogSmokeTest`-style smoke test that
  calls `ShelfCheckIn::runHeadless()` directly against a fixture feed.
- **Hardware (X4 Pro):**
  1. Queue a book in Shelf.
  2. Set Interval to 15 min and put the reader to sleep.
  3. Expect `Wake route: TIMER`, then the `SHELF` check-in log lines, then `Entering deep sleep` within about 20 s,
     with the sleep screen unchanged.
  4. Wake the reader: the toast shows and the book is in Recent.
  5. Repeat with Shelf stopped: the timeout path still sleeps.
  6. Repeat out of Wi-Fi range: it gives up after 15 s.
  7. Repeat with a power-button press mid-download: normal boot, and a `.part` file that the next check-in replaces.
- **Cache:** no EPUB cache format changes, so no cache reset is needed.

## Open Questions

1. **Retention.** Resolved in Phase 7: the reader keeps the last N briefs in `/Shelf/Briefs` (Keep Briefs, 7 by
   default) and deletes older ones when Home opens, not during a check-in. Only that folder is touched.
2. **C3 trigger.** Resolved in Phase 6: on the way to sleep, on wake, and when a Wi-Fi feature closes, with every
   sleep on the X4.
