#include "ShelfCheckInActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>

#include <cstdio>

#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "SdCardFontSystem.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/CompactHeader.h"
#include "components/TouchHeaderBackButton.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
bool hasActiveWifiConnection() { return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0); }

StrId messageFor(const ShelfCheckIn::Status status) {
  switch (status) {
    case ShelfCheckIn::Status::Unauthorized:
      return StrId::STR_FEED_UNAUTHORIZED;
    case ShelfCheckIn::Status::Unreachable:
      return StrId::STR_FEED_UNREACHABLE;
    case ShelfCheckIn::Status::OutOfMemory:
      return StrId::STR_ERROR_GENERAL_FAILURE;
    case ShelfCheckIn::Status::Ok:
    case ShelfCheckIn::Status::FeedFailed:
      break;
  }
  return StrId::STR_FETCH_FEED_FAILED;
}
}  // namespace

void ShelfCheckInActivity::onEnter() {
  Activity::onEnter();
  sdFontSystem.releaseLoadedFont(renderer);
  // Say so before asking for Wi-Fi: there is nothing to connect for.
  if (!ShelfCheckIn::findServer()) {
    LOG_INF("SHELF", "No OPDS server has Shelf deliveries turned on");
    fail(StrId::STR_SHELF_NOT_CONFIGURED);
    return;
  }
  if (hasActiveWifiConnection()) {
    onWifiSelectionComplete(true);
    return;
  }
  WiFi.mode(WIFI_STA);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& r) { onWifiSelectionComplete(!r.isCancelled); });
}

void ShelfCheckInActivity::onExit() {
  Activity::onExit();
  // Reached through a minimal network boot: restart to free the network stack,
  // as the other Wi-Fi activities do.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
  }
  silentRestart();
}

void ShelfCheckInActivity::fail(const StrId message) {
  {
    RenderLock lock(*this);
    failureMessage = message;
    state = FAILED;
  }
  requestUpdate(true);
}

void ShelfCheckInActivity::onWifiSelectionComplete(const bool connected) {
  if (!connected) {
    LOG_ERR("SHELF", "Wi-Fi connection failed, exiting");
    finish();
    return;
  }
  runCheckIn();
}

bool ShelfCheckInActivity::pollCancel() {
  if (cancelRequested) return true;
  mappedInput.update();
  if (mappedInput.wasPressed(MappedInputManager::Button::Back) || mappedInput.wasHomeGesture()) {
    LOG_INF("SHELF", "Check-in cancelled");
    cancelRequested = true;
  }
  return cancelRequested;
}

void ShelfCheckInActivity::runCheckIn() {
  const OpdsServer* server = ShelfCheckIn::findServer();
  if (!server) {
    fail(StrId::STR_SHELF_NOT_CONFIGURED);
    return;
  }
  {
    RenderLock lock(*this);
    state = CHECKING;
  }
  if (requestUpdateAndWait() != RequestUpdateResult::Rendered) {
    LOG_ERR("SHELF", "Checking screen could not be rendered; aborting check-in");
    fail(StrId::STR_ERROR_GENERAL_FAILURE);
    return;
  }

  ShelfCheckIn::Callbacks callbacks;
  callbacks.context = this;
  callbacks.progress = [](void* context, const uint8_t index, const uint8_t total) {
    auto* self = static_cast<ShelfCheckInActivity*>(context);
    {
      RenderLock lock(*self);
      self->state = DOWNLOADING;
      self->downloadIndex = index;
      self->downloadTotal = total;
    }
    // immediate: the main loop is blocked inside the check-in until it returns.
    self->requestUpdate(true);
  };
  callbacks.shouldCancel = [this] { return pollCancel(); };

  const ShelfCheckIn::Result outcome = ShelfCheckIn::run(*server, callbacks);
  LOG_INF("SHELF", "Check-in: status %d, saved %u, failed %u%s", static_cast<int>(outcome.status),
          static_cast<unsigned>(outcome.saved), static_cast<unsigned>(outcome.failed),
          outcome.more ? ", more queued" : "");
  if (outcome.status != ShelfCheckIn::Status::Ok) {
    fail(messageFor(outcome.status));
    return;
  }
  {
    RenderLock lock(*this);
    result = outcome;
    state = DONE;
  }
  requestUpdate(true);
}

void ShelfCheckInActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);

  renderer.clearScreen();
  const Rect header = TouchHeaderBackButton::headerRect(renderer, mappedInput);
  const bool canGoBack = state == DONE || state == FAILED;
  if (mappedInput.hasTouchHardware()) {
    if (canGoBack) {
      TouchHeaderBackButton::draw(renderer, header, tr(STR_SHELF_DELIVERIES), false);
    } else {
      CompactHeader::drawTitle(renderer, tr(STR_SHELF_DELIVERIES));
    }
  } else {
    GUI.drawHeader(renderer, header, tr(STR_SHELF_DELIVERIES));
  }

  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int top = safe.y + (safe.height - lineHeight) / 2;
  char line[64];

  if (state == CHECKING) {
    UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, top, tr(STR_SHELF_CHECKING));
  } else if (state == DOWNLOADING) {
    snprintf(line, sizeof(line), tr(STR_SHELF_DOWNLOADING_FORMAT), static_cast<unsigned>(downloadIndex),
             static_cast<unsigned>(downloadTotal));
    UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, top, line);
    const int y = top + lineHeight + metrics.verticalSpacing;
    GUI.drawProgressBar(renderer,
                        Rect{safe.x + metrics.contentSidePadding, y, safe.width - metrics.contentSidePadding * 2,
                             metrics.progressBarHeight},
                        downloadIndex > 0 ? downloadIndex - 1 : 0, downloadTotal > 0 ? downloadTotal : 1);
    const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == DONE) {
    if (result.saved == 0 && result.failed == 0) {
      UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, top, tr(STR_SHELF_NOTHING_NEW), true,
                                EpdFontFamily::BOLD);
    } else {
      snprintf(line, sizeof(line), tr(STR_SHELF_RECEIVED_FORMAT), static_cast<unsigned>(result.saved));
      UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, top, line, true, EpdFontFamily::BOLD);
      if (result.failed > 0) {
        snprintf(line, sizeof(line), tr(STR_SHELF_FAILED_FORMAT), static_cast<unsigned>(result.failed));
        UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, top + lineHeight + metrics.verticalSpacing, line);
      }
    }
    const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == FAILED) {
    const Rect bounds{safe.x + metrics.contentSidePadding, top, safe.width - metrics.contentSidePadding * 2,
                      safe.y + safe.height - top};
    UITheme::drawCenteredWrappedText(renderer, bounds, UI_10_FONT_ID, top, I18n::getInstance().get(failureMessage), 3);
    const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
}

void ShelfCheckInActivity::loop() {
  if (state != DONE && state != FAILED) return;
  if (TouchHeaderBackButton::wasTapped(mappedInput, renderer)) {
    finish();
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y)) {
    finish();
  }
}
