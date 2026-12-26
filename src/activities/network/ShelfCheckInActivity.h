#pragma once

#include "I18nKeys.h"
#include "activities/Activity.h"
#include "activities/ScreenTransitionRefresh.h"
#include "network/ShelfCheckIn.h"

// "Check Shelf Now": joins Wi-Fi, fetches what Shelf has queued for this reader
// and saves it to /Shelf. Launched after a minimal network boot
// (NetworkBootTarget::SHELF_CHECKIN), so it exits through silentRestart().
class ShelfCheckInActivity : public Activity {
  enum State : uint8_t { WIFI_SELECTION, CHECKING, DOWNLOADING, DONE, FAILED };

  State state = WIFI_SELECTION;
  ScreenTransitionRefresh screenTransitionRefresh;
  StrId failureMessage = StrId::STR_FETCH_FEED_FAILED;
  ShelfCheckIn::Result result;
  uint8_t downloadIndex = 0;
  uint8_t downloadTotal = 0;
  bool cancelRequested = false;

  void onWifiSelectionComplete(bool connected);
  void runCheckIn();
  void fail(StrId message);
  bool pollCancel();

 public:
  explicit ShelfCheckInActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ShelfCheckIn", renderer, mappedInput) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == CHECKING || state == DOWNLOADING; }
  bool skipLoopDelay() override { return true; }
};
