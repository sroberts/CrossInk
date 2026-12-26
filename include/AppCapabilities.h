#pragma once

// The app deliberately has a build-time touch capability, separate from a
// runtime probe. Button-only images must not retain the touch UI merely because
// the shared source tree also builds for Sticky.
#ifndef CROSSINK_APP_CAP_TOUCH
#error "Define CROSSINK_APP_CAP_TOUCH as 0 or 1 in the PlatformIO environment"
#endif

#if CROSSINK_APP_CAP_TOUCH != 0 && CROSSINK_APP_CAP_TOUCH != 1
#error "CROSSINK_APP_CAP_TOUCH must be 0 or 1"
#endif

#ifndef CROSSINK_APP_CAP_USB_DRIVE
#error "Define CROSSINK_APP_CAP_USB_DRIVE as 0 or 1 in the PlatformIO environment"
#endif

#if CROSSINK_APP_CAP_USB_DRIVE != 0 && CROSSINK_APP_CAP_USB_DRIVE != 1
#error "CROSSINK_APP_CAP_USB_DRIVE must be 0 or 1"
#endif

// Native simulator BoardConfig intentionally exposes only simulated runtime
// profiles, so keep this firmware-image identity available at the app layer.
#if defined(FREEINK_DEVICE_X4CLASSIC) && FREEINK_DEVICE_X4CLASSIC
#define CROSSINK_APP_DEVICE_X4CLASSIC 1
#else
#define CROSSINK_APP_DEVICE_X4CLASSIC 0
#endif

// Native simulator BoardConfig deliberately has no FREEINK_CAP_TOUCH macro.
// Firmware builds must keep the app and SDK capability selections in lockstep.
#if !defined(SIMULATOR)
#include <BoardConfig.h>
#if CROSSINK_APP_CAP_TOUCH != FREEINK_CAP_TOUCH
#error "CROSSINK_APP_CAP_TOUCH must match FREEINK_CAP_TOUCH"
#endif
#if CROSSINK_APP_CAP_USB_DRIVE != FREEINK_CAP_USB_MSC
#error "CROSSINK_APP_CAP_USB_DRIVE must match FREEINK_CAP_USB_MSC"
#endif
#endif

// Scheduled deep-sleep timer wakes (Shelf check-in). Only S3 boards whose
// power latches stay held through sleep can wake on the RTC timer; the C3 sleep
// path releases the battery latch, which is a full power-off. The simulator has
// its own HAL and a no-op deep sleep, so it stays off there.
#if !defined(SIMULATOR) && (FREEINK_DEVICE_X4PRO || FREEINK_DEVICE_STICKY)
#define CROSSINK_APP_CAP_TIMED_WAKE 1
#else
#define CROSSINK_APP_CAP_TIMED_WAKE 0
#endif

// Opportunistic Shelf check-in for boards that cannot wake on a timer: the C3
// (X3/X4) checks in on the way to sleep, from a display-less restart, and on a
// power-button wake when its clock shows an interval has passed. Off in the
// simulator, where deep sleep is a no-op.
#if !defined(SIMULATOR) && FREEINK_MCU_C3
#define CROSSINK_APP_CAP_SLEEP_CHECK_IN 1
#else
#define CROSSINK_APP_CAP_SLEEP_CHECK_IN 0
#endif

// Either kind of automatic check-in: gates the shared settings.
#define CROSSINK_APP_CAP_AUTO_CHECK_IN (CROSSINK_APP_CAP_TIMED_WAKE || CROSSINK_APP_CAP_SLEEP_CHECK_IN)

// Every button-only reader uses the full-screen menu and its bounded sample preview.
#define CROSSINK_APP_READER_SAMPLE_PREVIEW (!CROSSINK_APP_CAP_TOUCH)
