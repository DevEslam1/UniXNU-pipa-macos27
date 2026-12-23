// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS 27.3 (26C5035r) HID input driver: exposes Xiaomi Pad 6 Novatek NT36532 touch as a
// standard USB-tablet-style Absolute Mouse/Pointer (0..32767 X/Y + Button 1 click) alongside
// Boot Keyboard and Consumer Control (Power/Volume buttons).
#include "OriginalHidDeviceMacABI.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSIterator.h>
#include <stdint.h>
#include <string.h>
#include "PenChargerBoard.h"
#include "TouchScrollCore.h"
#include <kern/clock.h>

extern "C" void native_hid_input_observed(unsigned, int);
extern "C" void native_touch_set_sink(void (*)(void *), void *) __attribute__((weak_import));
extern "C" void native_buttons_set_sink(void (*)(void *, uint32_t), void *) __attribute__((weak_import));
extern "C" {
extern volatile uint32_t native_legacy_transfer_calls;
extern volatile uint32_t native_touch_seq, native_touch_count, native_touch_hid_reports;
extern volatile int native_touch_xs[12], native_touch_ys[12], native_touch_ids[12];
}

// Xiaomi Smart Pen (NT36532 WGP stylus packet, decoded by PenChargerBoard.h) counters, readable from the kernel log.
extern "C" {
volatile uint32_t native_pen_active_frames, native_pen_none_frames, native_pen_bad_frames, native_pen_other_frames;
}

// Combined HID report descriptor:
//   Report 1: Standard Boot Keyboard (8 bytes)
//   Report 2: Consumer Control (1 byte: Menu/Home, Power, Volume Up, Volume Down)
//   Report 3: Absolute Mouse / Pointer (5 bytes: Buttons 1..3 + pad, Abs X 0..32767, Abs Y 0..32767)
//   Report 4: Wheel and AC Pan (4 bytes, -2000..2000 each, 400 counts per inch), from finger swipes (TouchScrollCore.h)
static const unsigned char kMacHidReportDescriptor[] = {
    // Report 1: Keyboard
    0x05, 0x01,       // Usage Page (Generic Desktop)
    0x09, 0x06,       // Usage (Keyboard)
    0xa1, 0x01,       // Collection (Application)
    0x85, 0x01,       //   Report ID (1)
    0x05, 0x07,       //   Usage Page (Keyboard/Keypad)
    0x19, 0xe0,       //   Usage Minimum (Left Control)
    0x29, 0xe7,       //   Usage Maximum (Right GUI)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x01,       //   Logical Maximum (1)
    0x75, 0x01,       //   Report Size (1)
    0x95, 0x08,       //   Report Count (8)
    0x81, 0x02,       //   Input (Data, Var, Abs)
    0x75, 0x08,       //   Report Size (8)
    0x95, 0x01,       //   Report Count (1)
    0x81, 0x03,       //   Input (Const, Var, Abs)
    0x19, 0x00,       //   Usage Minimum (0)
    0x29, 0x65,       //   Usage Maximum (101)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x65,       //   Logical Maximum (101)
    0x75, 0x08,       //   Report Size (8)
    0x95, 0x06,       //   Report Count (6)
    0x81, 0x00,       //   Input (Data, Array)
    0xc0,             // End Collection

    // Report 2: Consumer Control (hardware buttons)
    0x05, 0x0c,       // Usage Page (Consumer)
    0x09, 0x01,       // Usage (Consumer Control)
    0xa1, 0x01,       // Collection (Application)
    0x85, 0x02,       //   Report ID (2)
    0x09, 0x40,       //   Usage (Menu)
    0x09, 0x30,       //   Usage (Power)
    0x09, 0xe9,       //   Usage (Volume Increment)
    0x09, 0xea,       //   Usage (Volume Decrement)
    0x15, 0x00,       //   Logical Minimum (0)
    0x25, 0x01,       //   Logical Maximum (1)
    0x75, 0x01,       //   Report Size (1)
    0x95, 0x04,       //   Report Count (4)
    0x81, 0x02,       //   Input (Data, Var, Abs)
    0x75, 0x04,       //   Report Size (4)
    0x95, 0x01,       //   Report Count (1)
    0x81, 0x03,       //   Input (Const, Var, Abs)
    0xc0,             // End Collection

    // Report 3: Absolute Mouse / Pointer
    0x05, 0x01,       // Usage Page (Generic Desktop)
    0x09, 0x02,       // Usage (Mouse)
    0xa1, 0x01,       // Collection (Application)
    0x09, 0x01,       //   Usage (Pointer)
    0xa1, 0x00,       //   Collection (Physical)
    0x85, 0x03,       //     Report ID (3)
    0x05, 0x09,       //     Usage Page (Button)
    0x19, 0x01,       //     Usage Minimum (Button 1)
    0x29, 0x03,       //     Usage Maximum (Button 3)
    0x15, 0x00,       //     Logical Minimum (0)
    0x25, 0x01,       //     Logical Maximum (1)
    0x75, 0x01,       //     Report Size (1)
    0x95, 0x03,       //     Report Count (3)
    0x81, 0x02,       //     Input (Data, Var, Abs)
    0x75, 0x05,       //     Report Size (5)
    0x95, 0x01,       //     Report Count (1)
    0x81, 0x03,       //     Input (Const, Var, Abs)
    0x05, 0x01,       //     Usage Page (Generic Desktop)
    0x09, 0x30,       //     Usage (X)
    0x09, 0x31,       //     Usage (Y)
    0x15, 0x00,       //     Logical Minimum (0)
    0x26, 0xff, 0x7f, //     Logical Maximum (32767)
    0x35, 0x00,       //     Physical Minimum (0)
    0x46, 0xff, 0x7f, //     Physical Maximum (32767)
    0x75, 0x10,       //     Report Size (16)
    0x95, 0x02,       //     Report Count (2)
    0x81, 0x02,       //     Input (Data, Var, Abs)
    0x85, 0x04,       //     Report ID (4)
    0x09, 0x38,       //     Usage (Wheel)
    0x16, 0x30, 0xf8, //     Logical Minimum (-2000)
    0x26, 0xd0, 0x07, //     Logical Maximum (2000)
    0x35, 0xfb,       //     Physical Minimum (-5)
    0x45, 0x05,       //     Physical Maximum (5)
    0x65, 0x13,       //     Unit (inch)
    0x95, 0x01,       //     Report Count (1)
    0x81, 0x06,       //     Input (Data, Var, Rel)
    0x05, 0x0c,       //     Usage Page (Consumer)
    0x0a, 0x38, 0x02, //     Usage (AC Pan)
    0x81, 0x06,       //     Input (Data, Var, Rel)
    0xc0,             //   End Collection (Physical)
    0xc0,             // End Collection (Application)
};

// The native touch screen device (offline-hid-input=2; 1 = the default, without it): ten fingers as a Digitizer /
// Touch Screen, which macOS 27's own direct-touch processor takes (BackBoardHIDTouchEventProcessor matches built-in digitizer
// services with usage 4, 1 or 0x20). Descriptor and report layout from drivers/ShengHidInput/NativeHidInput.cpp.
#define FINGER_DESC \
    0x09, 0x22, 0xa1, 0x02, 0x09, 0x42, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x09, 0x47, 0x81, 0x02, \
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03, 0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x26, 0xff, 0x00, 0x81, 0x02, \
    0x05, 0x01, 0x09, 0x30, 0x15, 0x00, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x01, 0x81, 0x02, 0x09, 0x31, 0x81, 0x02, \
    0x05, 0x0d, 0xc0,
#define TOUCH_FINGERS 10
static const unsigned char kTouchScreenDescriptor[] = {
    0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x03,
    FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC
    FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC
    0x09, 0x54, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x26, 0xff, 0x00, 0x81, 0x02, 0xc0
};

// The native pen device (offline-hid-input=3 = touch screen and pen): one Stylus inside a Touch Screen application, so that the same
// service match as the fingers' takes it, while IOHIDEventDriver makes its contact a Stylus transducer, not a Finger. Only contacts are
// sent here: hovering stays on the pointer, because IOHIDEventDriver drops the event of an untouched pen leaving range.
static const unsigned char kPenDescriptor[] = {
    0x05, 0x0d, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x05,     // Digitizer / Touch Screen, Application, Report ID 5
    0x09, 0x20, 0xa1, 0x00,                             //   Stylus, Physical
    0x09, 0x42, 0x09, 0x32, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x81, 0x02,     // Tip Switch, In Range
    0x75, 0x06, 0x95, 0x01, 0x81, 0x03,                                                     // padding
    0x09, 0x51, 0x75, 0x08, 0x95, 0x01, 0x15, 0x00, 0x26, 0xff, 0x00, 0x81, 0x02,           // Contact Identifier
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02, // X, Y
    0x05, 0x0d, 0x09, 0x30, 0x26, 0xff, 0x0f, 0x95, 0x01, 0x81, 0x02,                       // Tip Pressure 0..4095
    0x09, 0x3d, 0x09, 0x3e, 0x15, 0xa6, 0x25, 0x5a, 0x35, 0xa6, 0x45, 0x5a, 0x65, 0x14,     // X Tilt, Y Tilt, -90..90 degrees
    0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
    0xc0, 0xc0
};

static unsigned nativeInputMode(void) {
    unsigned input = 0;
    return PE_parse_boot_argn("offline-hid-input", &input, sizeof(input)) ? input : 0;
}
static bool nativeTouchRequested(void) { const unsigned mode = nativeInputMode(); return mode == 2 || mode == 3; }
static bool nativePenRequested(void) { return nativeInputMode() == 3; }

class PipaMacHidInput;
static PipaMacHidInput *gPenTarget;
static PipaMacHidInput *volatile gStylus;   // the pen device, once its event service is tied to the panel
static volatile bool gPenInRange;       // fingers are ignored while the pen is near, by either device
static void pipaPenDispatch(uint16_t x, uint16_t y, uint8_t flags, uint32_t detail);

class PipaMacHidInput : public IOHIDDevice {
    OSDeclareDefaultStructors(PipaMacHidInput)
    friend void pipaPenDispatch(uint16_t, uint16_t, uint8_t, uint32_t);

    IOWorkLoop *inputLoop = nullptr;
    IOTimerEventSource *accessibilityTimer = nullptr;
    bool shortcutPressed = false;
    unsigned accessibilityFrame = 120;

    static void accessibilityTick(OSObject *owner, IOTimerEventSource *timer) {
        auto *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return;
        if (!self->shortcutPressed && native_legacy_transfer_calls < self->accessibilityFrame) {
            timer->setTimeoutMS(1000);
            return;
        }

        // Send the standard Option-Command-F5 chord and always follow it with a release.
        const bool pressed = !self->shortcutPressed;
        unsigned char report[9] = {1};
        if (pressed) {
            report[1] = 0x0c;  // Left Option and Left Command.
            report[3] = 0x3e;  // F5.
        }
        auto *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        const IOReturn result = buffer
            ? self->handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        IOLog("PipaAccessibility: shortcut %s 0x%x at frame %u\n",
              pressed ? "down" : "up", result, native_legacy_transfer_calls);
        self->shortcutPressed = pressed;
        if (pressed) timer->setTimeoutMS(100);
    }
    // Native touch screen role: this object carries only the digitizer.
    bool touchRole = false;
    bool penRole = false;       // likewise, only the stylus
    int prevIds[TOUCH_FINGERS] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    uint16_t prevX[TOUCH_FINGERS] = {}, prevY[TOUCH_FINGERS] = {};

    // WindowServer hit-tests a touch only if its event service names a display: BKIOHIDService reads "displayUUID" once, when it first
    // sees the service (perf29: "targetIDAtScreenLocation: null displayUUID" on every tap). Properties of this device are not visible
    // there, so the name goes on the event service itself, looked for every 20 ms so that it is in place before the service registers.
    // The value is the one WindowServer gives the internal panel (com.apple.windowserver.displays.plist on the test Data store).
    static constexpr const char *kPanelUUID = "5FD4E93C-DF05-537D-9E08-44E95FB34827";
    IOTimerEventSource *screenTimer = nullptr;
    unsigned screenTries = 0;

    static IORegistryEntry *eventService(IORegistryEntry *parent, unsigned depth) {
        OSIterator *it = depth ? parent->getChildIterator(gIOServicePlane) : nullptr;
        IORegistryEntry *found = nullptr;
        while (it && !found) {
            OSObject *child = it->getNextObject();
            if (!child) break;
            IORegistryEntry *entry = OSDynamicCast(IORegistryEntry, child);
            if (entry) found = entry->metaCast("IOHIDEventService") ? entry : eventService(entry, depth - 1);
        }
        OSSafeReleaseNULL(it);
        return found;
    }

    static void screenTick(OSObject *owner, IOTimerEventSource *timer) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return;
        if (IORegistryEntry *service = eventService(self, 3)) {
            service->setProperty("displayUUID", kPanelUUID);
            if (self->penRole) gStylus = self;
            IOLog("PipaTouch: %s tied to the panel after %u ms\n", self->penRole ? "pen" : "touch screen", self->screenTries * 20u);
            return;
        }
        if (++self->screenTries < 15000) timer->setTimeoutMS(20);   // five minutes
    }

    // detail: pressure in bits 0..15, tilt X in 16..23, tilt Y in 24..31 (signed degrees).
    static IOReturn stylusAction(OSObject *owner, void *a0, void *a1, void *a2, void *a3) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return kIOReturnNotAttached;
        const uintptr_t x = reinterpret_cast<uintptr_t>(a0), y = reinterpret_cast<uintptr_t>(a1), detail = reinterpret_cast<uintptr_t>(a3);
        const bool tip = a2 != nullptr;
        uint16_t pressure = tip ? static_cast<uint16_t>(detail & 0xffffu) : 0u;
        if (pressure > 4095u) pressure = 4095u;
        int8_t tiltX = static_cast<int8_t>((detail >> 16) & 0xffu);
        int8_t tiltY = static_cast<int8_t>((detail >> 24) & 0xffu);
        if (tiltX < -90) tiltX = -90; else if (tiltX > 90) tiltX = 90;
        if (tiltY < -90) tiltY = -90; else if (tiltY > 90) tiltY = 90;
        const unsigned char report[11] = {
            5, static_cast<unsigned char>(tip ? 3 : 0), 1,
            static_cast<unsigned char>(x), static_cast<unsigned char>(x >> 8),
            static_cast<unsigned char>(y), static_cast<unsigned char>(y >> 8),
            static_cast<unsigned char>(pressure & 0xffu), static_cast<unsigned char>((pressure >> 8) & 0x0fu),
            static_cast<unsigned char>(static_cast<uint8_t>(tiltX)),
            static_cast<unsigned char>(static_cast<uint8_t>(tiltY)),
        };
        auto *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        const IOReturn result = buffer ? self->handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        return result;
    }

    void screenSend(unsigned count, const int *ids, const int *xs, const int *ys) {
        unsigned char report[1 + TOUCH_FINGERS * 6 + 1] = {3};
        unsigned slot = 0;
        if (count > TOUCH_FINGERS) count = TOUCH_FINGERS;
        uint16_t curX[TOUCH_FINGERS] = {}, curY[TOUCH_FINGERS] = {};
        auto put = [&](bool down, int id, uint16_t x, uint16_t y) {
            unsigned char *f = report + 1 + slot++ * 6;
            f[0] = down ? 3 : 2;        // tip, touch valid
            f[1] = static_cast<unsigned char>(id);
            f[2] = static_cast<unsigned char>(x); f[3] = static_cast<unsigned char>(x >> 8);
            f[4] = static_cast<unsigned char>(y); f[5] = static_cast<unsigned char>(y >> 8);
        };
        for (unsigned i = 0; i < count; ++i) {
            curX[i] = scaleCoord(xs[i], 30480);
            curY[i] = scaleCoord(ys[i], 20320);
            put(true, ids[i], curX[i], curY[i]);
        }
        // A finger that is gone lifts where it was last seen, matched by identifier.
        for (unsigned j = 0; j < TOUCH_FINGERS && slot < TOUCH_FINGERS; ++j) {
            if (prevIds[j] < 0) continue;
            bool kept = false;
            for (unsigned i = 0; i < count && !kept; ++i) kept = ids[i] == prevIds[j];
            if (!kept) put(false, prevIds[j], prevX[j], prevY[j]);
        }
        for (unsigned j = 0; j < TOUCH_FINGERS; ++j) {
            prevIds[j] = j < count ? ids[j] : -1;
            if (j < count) { prevX[j] = curX[j]; prevY[j] = curY[j]; }
        }
        if (!slot) return;
        report[1 + TOUCH_FINGERS * 6] = static_cast<unsigned char>(slot);
        auto *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        const IOReturn result = buffer ? handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        native_hid_input_observed(6, result);
        native_touch_hid_reports = native_touch_hid_reports + 1;
    }

    uint32_t lastSeq = 0;
    bool wasDown = false;
    bool invertPointerY = true;  // macOS 27.3 AppleUserHIDEventDriver maps Abs Mouse Y=0 to bottom (pipa-touch-flipy=0 to disable)
    uint16_t lastX = 0;
    uint16_t lastY = 0;

    static uint16_t scaleCoord(int value, int maxVal) {
        if (value <= 0) return 0;
        if (value >= maxVal) return 32767;
        return static_cast<uint16_t>((static_cast<uint64_t>(value) * 32767ULL) / static_cast<uint64_t>(maxVal));
    }

    IOReturn sendPointerReport(uint8_t buttons, uint16_t x, uint16_t y) {
        const uint16_t clampedY = y > 32767u ? 32767u : y;
        const uint16_t outY = invertPointerY ? static_cast<uint16_t>(32767u - clampedY) : clampedY;
        unsigned char report[6] = {
            3,
            buttons,
            static_cast<unsigned char>(x & 0xffu),
            static_cast<unsigned char>((x >> 8) & 0xffu),
            static_cast<unsigned char>(outY & 0xffu),
            static_cast<unsigned char>((outY >> 8) & 0xffu),
        };
        IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        IOReturn result = buffer ? handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        return result;
    }

    // Finger swipes scroll (TouchScrollCore.h). pipa-scroll=<percent>: 100 (default) follows the finger, 0 = the old behaviour,
    // where every finger movement was a mouse drag.
    ts_core scroll = {};
    unsigned scrollPercent = 100;
    int scrollId = -1;          // the contact being followed; other fingers are ignored until all have lifted
    bool scrollArmed = false;
    IOTimerEventSource *scrollTimer = nullptr;

    void scrollApply(const ts_out &o) {
        const uint16_t x = scaleCoord(scroll.state == TS_DRAG ? scroll.x : scroll.x0, 30480);
        const uint16_t y = scaleCoord(scroll.state == TS_DRAG ? scroll.y : scroll.y0, 20320);
        if (o.release) sendPointerReport(0, lastX, lastY);
        if (o.move) sendPointerReport(0, x, y);
        if (o.press) sendPointerReport(1, x, y);
        if (o.move || o.press) { lastX = x; lastY = y; }
        if (o.wheel || o.pan) {
            unsigned char report[5] = {4, static_cast<unsigned char>(o.wheel & 0xff), static_cast<unsigned char>((o.wheel >> 8) & 0xff),
                                       static_cast<unsigned char>(o.pan & 0xff), static_cast<unsigned char>((o.pan >> 8) & 0xff)};
            auto *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
            if (buffer) handleReport(buffer, kIOHIDReportTypeInput, 0);
            OSSafeReleaseNULL(buffer);
        }
        if (!scrollArmed && scrollTimer && ts_active(&scroll)) {
            scrollArmed = true;
            scrollTimer->setTimeoutMS(TS_TICK_MS);
        }
    }

    static void scrollTick(OSObject *owner, IOTimerEventSource *) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return;
        self->scrollArmed = false;
        ts_out o = {};
        ts_tick(&self->scroll, &o);
        self->scrollApply(o);
    }

    void scrollTouch(unsigned count, const int *ids, const int *xs, const int *ys) {
        ts_out o = {};
        if (!count) {
            scrollId = -1;
            if (scroll.state != TS_IDLE) ts_touch(&scroll, 0, 0, 0, &o);
        } else {
            if (scroll.state == TS_IDLE && scrollId < 0) scrollId = ids[0];
            unsigned i = 0;
            while (i < count && ids[i] != scrollId) ++i;
            if (i < count) ts_touch(&scroll, 1, xs[i], ys[i], &o);
            else if (scroll.state != TS_IDLE) ts_touch(&scroll, 0, 0, 0, &o);
        }
        const bool dragging = scroll.state == TS_DRAG && count;
        scrollApply(o);
        if (dragging) {
            const uint16_t x = scaleCoord(scroll.x, 30480), y = scaleCoord(scroll.y, 20320);
            const int dx = static_cast<int>(x) - static_cast<int>(lastX);
            const int dy = static_cast<int>(y) - static_cast<int>(lastY);
            // Half-pixel deadzone (~6/32767) filters single-LSB capacitive noise while holding still.
            if (dx >= 6 || dx <= -6 || dy >= 6 || dy <= -6) {
                sendPointerReport(1, x, y);
                lastX = x;
                lastY = y;
            }
        }
    }

    static void touchNotify(void *context) {
        PipaMacHidInput *self = static_cast<PipaMacHidInput *>(context);
        if (self && self->inputLoop) {
            self->inputLoop->runAction(&PipaMacHidInput::touchAction, self);
        }
    }

    static IOReturn touchAction(OSObject *owner, void *, void *, void *, void *) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return kIOReturnSuccess;
        self->touchSend();
        return kIOReturnSuccess;
    }

    // With the native pen device (offline-hid-input=3) the tip is a Stylus contact there and macOS decides what it does, as on an iPad.
    // Without it the pen behaves like a finger (owner, 2026-12-10): swipe scrolls, tap clicks, hold then move drags. In both, hovering moves
    // the pointer and the tip with the barrel button held is button 2 (secondary click) at once. While the pen is in range, finger
    // contacts are ignored, and so is a palm that is still resting when it leaves.
    bool penInRange = false;
    bool penTip = false;
    bool penSecondary = false;
    bool penNative = false;     // this contact went to the pen device
    bool fingersBlocked = false;

    static IOReturn penAction(OSObject *owner, void *a0, void *a1, void *a2, void *a3) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return kIOReturnSuccess;
        self->penSend(static_cast<uint16_t>(reinterpret_cast<uintptr_t>(a0)), static_cast<uint16_t>(reinterpret_cast<uintptr_t>(a1)),
                      static_cast<uint8_t>(reinterpret_cast<uintptr_t>(a2)), static_cast<uint32_t>(reinterpret_cast<uintptr_t>(a3)));
        return kIOReturnSuccess;
    }

    void penSend(uint16_t x, uint16_t y, uint8_t flags, uint32_t detail) {
        const bool inRange = flags & 0x20u, tip = inRange && (flags & 0x01u);
        if (inRange && !penInRange) {       // the pen takes over: end what a finger was doing, without a click
            if (scroll.state == TS_DRAG || scroll.click_ticks || wasDown) sendPointerReport(0, lastX, lastY);
            scroll = {};
            scroll.scale = static_cast<int>(scrollPercent);
            scrollId = -1;
            wasDown = false;
        }
        penInRange = inRange;
        gPenInRange = inRange;
        if (tip && !penTip) {
            penSecondary = flags & 0x02u;
            penNative = !penSecondary && gStylus;
        }
        const bool released = penTip && !tip;
        penTip = tip;
        IOReturn result = kIOReturnSuccess;
        if (penNative && (tip || released)) {
            if (tip) { lastX = x; lastY = y; }      // a lift reports where the tip last was
            PipaMacHidInput *stylus = gStylus;
            result = (stylus && stylus->inputLoop)
                             ? stylus->inputLoop->runAction(&PipaMacHidInput::stylusAction, stylus,
                                                            reinterpret_cast<void *>(static_cast<uintptr_t>(lastX)),
                                                            reinterpret_cast<void *>(static_cast<uintptr_t>(lastY)),
                                                            reinterpret_cast<void *>(static_cast<uintptr_t>(tip)),
                                                            reinterpret_cast<void *>(static_cast<uintptr_t>(detail)))
                             : kIOReturnNotAttached;
        } else if (scrollTimer && !penSecondary && (tip || released)) {
            const int id = 0, fx = static_cast<int>(x * 30480u / 32767u), fy = static_cast<int>(y * 20320u / 32767u);
            scrollTouch(tip ? 1u : 0u, &id, &fx, &fy);
        } else if (tip || released) {
            if (inRange) { lastX = x; lastY = y; }
            result = sendPointerReport(tip ? (penSecondary ? 2 : 1) : 0, lastX, lastY);
        } else if (inRange && !scroll.click_ticks) {   // hover; a tap's click is released first, where it was made
            lastX = x;
            lastY = y;
            result = sendPointerReport(0, x, y);
        }
        if (!tip) penSecondary = penNative = false;
        native_hid_input_observed(7, result);
    }

    void touchSend() {
        uint32_t before = native_touch_seq;
        if ((before & 1u) || before == lastSeq) return;
        __asm__ volatile("dmb ish" ::: "memory");
        unsigned count = native_touch_count;
        int rawX = count ? native_touch_xs[0] : 0;
        int rawY = count ? native_touch_ys[0] : 0;
        if (count > 12) count = 12;
        int ids[12], xs[12], ys[12];
        for (unsigned i = 0; i < count; ++i) { ids[i] = native_touch_ids[i]; xs[i] = native_touch_xs[i]; ys[i] = native_touch_ys[i]; }
        __asm__ volatile("dmb ish" ::: "memory");
        if (native_touch_seq != before) return;
        lastSeq = before;
        if (gPenInRange || fingersBlocked) {
            fingersBlocked = count > 0;
            if (touchRole) screenSend(0, ids, xs, ys);      // lift what was down
            return;
        }
        if (touchRole) {
            screenSend(count, ids, xs, ys);
            return;
        }
        if (scrollTimer) {
            scrollTouch(count, ids, xs, ys);
            native_touch_hid_reports = native_touch_hid_reports + 1;
            return;
        }

        IOReturn result = kIOReturnSuccess;
        bool sent = false;
        if (count > 0) {
            uint16_t x = scaleCoord(rawX, 30480);
            uint16_t y = scaleCoord(rawY, 20320);
            if (!wasDown) {
                // Move pointer before pressing so macOS clicks at the landed coordinates.
                result = sendPointerReport(0, x, y);
                if (result == kIOReturnSuccess) {
                    result = sendPointerReport(1, x, y);
                }
                wasDown = true;
            } else {
                result = sendPointerReport(1, x, y);
            }
            lastX = x;
            lastY = y;
            sent = true;
        } else if (wasDown) {
            result = sendPointerReport(0, lastX, lastY);
            wasDown = false;
            sent = true;
        }

        if (sent) {
            native_hid_input_observed(6, result);
            native_touch_hid_reports = native_touch_hid_reports + 1;
        }
    }

    static void buttonsNotify(void *context, uint32_t mask) {
        PipaMacHidInput *self = static_cast<PipaMacHidInput *>(context);
        if (self && self->inputLoop) {
            self->inputLoop->runAction(&PipaMacHidInput::buttonsAction, self, reinterpret_cast<void *>(static_cast<uintptr_t>(mask)));
        }
    }

    // Volume Up + Volume Down pressed together sends Option-Command-F5 (Accessibility Shortcuts), from which the
    // Accessibility Keyboard can be opened by touch on the lock screen or the desktop. No boot argument needed.
    bool volumeChordDown = false;

    IOReturn sendKeyboardReport(uint8_t modifiers, uint8_t key) {
        unsigned char report[9] = {1, modifiers, 0, key};
        auto *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        const IOReturn result = buffer ? handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        return result;
    }

    // A lone volume press is held back for kChordWindowMs so that pressing the second key turns it into the chord
    // without the first key ever reaching macOS (the owner saw the volume panel open on every chord attempt).
    static constexpr uint32_t kChordWindowMs = 150;
    IOTimerEventSource *volumeHoldTimer = nullptr;
    uint32_t heldMask = 0;      // last button mask not yet sent while a volume press is held back
    bool volumeHeld = false;

    IOReturn sendButtonsReport(uint32_t bits) {
        unsigned char report[2] = {2, static_cast<unsigned char>(bits & 0x0eu)};
        IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        IOReturn result = buffer ? handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        native_hid_input_observed(4, result);
        return result;
    }

    static void volumeHoldTick(OSObject *owner, IOTimerEventSource *) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self || !self->volumeHeld) return;
        self->volumeHeld = false;
        self->sendButtonsReport(self->heldMask);  // the window passed without a chord: deliver the press late
    }

    static IOReturn buttonsAction(OSObject *owner, void *mask, void *, void *, void *) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return kIOReturnSuccess;
        const uint32_t bits = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mask)) & 0x0eu;
        // ButtonsCore.h: BTN_VOLUME_UP (1u << 2), BTN_VOLUME_DOWN (1u << 3). Once both are down, nothing more is sent
        // until every button is released; the shortcut is sent then, so no key event follows it and dismisses the panel.
        if ((bits & 0x0cu) == 0x0cu && !self->volumeChordDown) {
            self->volumeChordDown = true;
            if (self->volumeHeld) {
                self->volumeHeld = false;
                if (self->volumeHoldTimer) self->volumeHoldTimer->cancelTimeout();
            } else {
                self->sendButtonsReport(0);  // the first key's press already went out (no hold timer): release it
            }
        }
        if (self->volumeChordDown) {
            if (bits) return kIOReturnSuccess;
            self->volumeChordDown = false;
            self->heldMask = 0;
            IOSleep(150);
            const IOReturn down = self->sendKeyboardReport(0x0c, 0x3e);  // Left Option + Left Command, F5
            IOSleep(100);
            const IOReturn up = self->sendKeyboardReport(0, 0);
            IOLog("PipaAccessibility: volume chord -> Option-Command-F5 (0x%x/0x%x)\n", down, up);
            return kIOReturnSuccess;
        }
        if (self->volumeHeld) {
            self->volumeHeld = false;
            if (self->volumeHoldTimer) self->volumeHoldTimer->cancelTimeout();
            self->sendButtonsReport(self->heldMask);  // a quick tap: press first, then whatever follows
        } else if (self->volumeHoldTimer && (bits & 0x0cu) && !(self->heldMask & 0x0cu)) {
            self->volumeHeld = true;
            self->heldMask = bits;
            self->volumeHoldTimer->setTimeoutMS(kChordWindowMs);
            return kIOReturnSuccess;
        }
        self->heldMask = bits;
        self->sendButtonsReport(bits);
        return kIOReturnSuccess;
    }

public:
    IOWorkLoop *getWorkLoop() const override { return inputLoop; }
    OSString *newTransportString() const override { return OSString::withCString("SPI"); }
    OSString *newProductString() const override {
        return OSString::withCString(penRole ? "Xiaomi Pad 6 Pen" : touchRole ? "Xiaomi Pad 6 Touch Screen" : "Xiaomi Pad 6 Touch & Keys");
    }
    OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(0x2717u, 32); }
    OSNumber *newProductIDNumber() const override {
        return OSNumber::withNumber(penRole ? 0x6533u : touchRole ? 0x6534u : 0x6535u, 32);
    }
    void setTouchRole() { touchRole = true; }
    void setPenRole() { penRole = true; }

    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = penRole ? IOBufferMemoryDescriptor::withBytes(kPenDescriptor, sizeof(kPenDescriptor), kIODirectionNone)
             : touchRole ? IOBufferMemoryDescriptor::withBytes(kTouchScreenDescriptor, sizeof(kTouchScreenDescriptor), kIODirectionNone)
                         : IOBufferMemoryDescriptor::withBytes(kMacHidReportDescriptor, sizeof(kMacHidReportDescriptor), kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }

    bool start(IOService *provider) override {
        inputLoop = IOWorkLoop::workLoop();
        if (!inputLoop) return false;
        if (!setProperty("HIDDefaultBehavior", kOSBooleanTrue)) return false;
        setProperty("Built-In", kOSBooleanTrue);
        setProperty("DisplayIntegrated", kOSBooleanTrue);
        if (touchRole || penRole) setProperty("DigitizerCollectionDispatch", kOSBooleanTrue);   // all fingers of a report as one event
        if (!IOHIDDevice::start(provider)) return false;
        registerService();
        if (touchRole || penRole) {
            screenTimer = IOTimerEventSource::timerEventSource(this, screenTick);
            if (screenTimer && inputLoop->addEventSource(screenTimer) == kIOReturnSuccess) screenTimer->setTimeoutMS(1);
            if (touchRole && &native_touch_set_sink != nullptr) native_touch_set_sink(&PipaMacHidInput::touchNotify, this);
            IOLog("PipaTouch: native %s on\n", penRole ? "pen" : "touch screen");
            return true;
        }
        unsigned flipY = 1;
        if (PE_parse_boot_argn("pipa-touch-flipy", &flipY, sizeof(flipY))) invertPointerY = flipY != 0;
        unsigned percent = 0;
        if (PE_parse_boot_argn("pipa-scroll", &percent, sizeof(percent)) && percent <= 400) scrollPercent = percent;
        scroll.scale = static_cast<int>(scrollPercent);
        if (scrollPercent) {
            scrollTimer = IOTimerEventSource::timerEventSource(this, scrollTick);
            if (scrollTimer && inputLoop->addEventSource(scrollTimer) != kIOReturnSuccess) OSSafeReleaseNULL(scrollTimer);
        }
        IOLog("PipaTouch: swipe scrolling %s (%u%%)\n", scrollTimer ? "on" : "off", scrollPercent);
        if (&native_touch_set_sink != nullptr && !nativeTouchRequested()) {
            native_touch_set_sink(&PipaMacHidInput::touchNotify, this);
        }
        volumeHoldTimer = IOTimerEventSource::timerEventSource(this, volumeHoldTick);
        if (volumeHoldTimer && inputLoop->addEventSource(volumeHoldTimer) != kIOReturnSuccess) {
            OSSafeReleaseNULL(volumeHoldTimer);  // without it volume keys are sent at once, as before
        }
        if (&native_buttons_set_sink != nullptr) {
            native_buttons_set_sink(&PipaMacHidInput::buttonsNotify, this);
        }
        gPenTarget = this;
        unsigned accessibility = 0;
        if (PE_parse_boot_argn("pipa-a11y-shortcut", &accessibility, sizeof(accessibility))
            && (accessibility == 1 || (accessibility >= 120 && accessibility <= 1500))) {
            // Delay the menu when measuring an undimmed lock screen first.
            if (accessibility != 1) accessibilityFrame = accessibility;
            accessibilityTimer = IOTimerEventSource::timerEventSource(this, accessibilityTick);
            if (accessibilityTimer && inputLoop->addEventSource(accessibilityTimer) == kIOReturnSuccess) {
                accessibilityTimer->setTimeoutMS(1000);
            } else {
                OSSafeReleaseNULL(accessibilityTimer);
                IOLog("PipaAccessibility: unable to start shortcut timer\n");
            }
        }
        setProperty("OfflineInputProbe", kOSBooleanTrue);
        native_hid_input_observed(2, 0);
        return true;
    }

    void stop(IOService *provider) override {
        if (screenTimer) {
            screenTimer->cancelTimeout();
            inputLoop->removeEventSource(screenTimer);
            OSSafeReleaseNULL(screenTimer);
        }
        if (scrollTimer) {
            scrollTimer->cancelTimeout();
            inputLoop->removeEventSource(scrollTimer);
            OSSafeReleaseNULL(scrollTimer);
        }
        if (volumeHoldTimer) {
            volumeHoldTimer->cancelTimeout();
            inputLoop->removeEventSource(volumeHoldTimer);
            OSSafeReleaseNULL(volumeHoldTimer);
        }
        if (accessibilityTimer) {
            accessibilityTimer->cancelTimeout();
            inputLoop->removeEventSource(accessibilityTimer);
            OSSafeReleaseNULL(accessibilityTimer);
        }
        if (&native_touch_set_sink != nullptr && !penRole && (touchRole || !nativeTouchRequested())) native_touch_set_sink(nullptr, nullptr);
        if (!touchRole && !penRole && &native_buttons_set_sink != nullptr) native_buttons_set_sink(nullptr, nullptr);
        if (gPenTarget == this) gPenTarget = nullptr;
        if (gStylus == this) gStylus = nullptr;
        IOHIDDevice::stop(provider);
    }

    void free() override {
        OSSafeReleaseNULL(inputLoop);
        IOHIDDevice::free();
    }
};

OSDefineMetaClassAndStructors(PipaMacHidInput, IOHIDDevice)

static void pipaPenDispatch(uint16_t x, uint16_t y, uint8_t flags, uint32_t detail) {
    PipaMacHidInput *target = gPenTarget;
    if (target && target->inputLoop)
        target->inputLoop->runAction(&PipaMacHidInput::penAction, target, reinterpret_cast<void *>(static_cast<uintptr_t>(x)),
                                     reinterpret_cast<void *>(static_cast<uintptr_t>(y)),
                                     reinterpret_cast<void *>(static_cast<uintptr_t>(flags)),
                                     reinterpret_cast<void *>(static_cast<uintptr_t>(detail)));
}

// Called by TouchProbe.cpp for every checksummed 108-byte point frame. The stylus packet sits at data[65..78]
// (PenChargerBoard.h). Pen units are the finger range (measured on the tablet); the axes follow the finger mapping
// (firmware x -> screen X), which the owner's taps confirmed.
static bool gPenWasInRange;
static uint32_t gPenFrames;
extern "C" void native_pen_frame(const uint8_t *data, size_t len, uint32_t absXMax, uint32_t absYMax) {
    const uint32_t total = ++gPenFrames;
    if (total == 1 || !(total & 1023u))
        IOLog("PipaPen: frames %u active %u none %u bad %u other %u (pen bytes %02x %02x %02x %02x)\n", (unsigned)total,
              (unsigned)native_pen_active_frames, (unsigned)native_pen_none_frames, (unsigned)native_pen_bad_frames,
              (unsigned)native_pen_other_frames, (unsigned)data[NVT_PEN_REPORT_OFFSET], (unsigned)data[NVT_PEN_REPORT_OFFSET + 1],
              (unsigned)data[NVT_PEN_REPORT_OFFSET + 2], (unsigned)data[NVT_PEN_REPORT_OFFSET + NVT_PEN_DATA_LEN - 1]);
    nvt_stylus_report st;
    const int rc = nvt_parse_stylus(data, len, &st);
    if (rc == -1) {native_pen_bad_frames = native_pen_bad_frames + 1; return;}
    if (rc) {
        const uint32_t n = native_pen_other_frames = native_pen_other_frames + 1;
        if (n == 1 || !(n & 1023u)) IOLog("PipaPen: unknown packet format 0x%02x (%u)\n", (unsigned)data[NVT_PEN_REPORT_OFFSET], (unsigned)n);
        return;
    }
    if (st.format_id == NVT_PEN_FORMAT_ACTIVE && st.in_range) {
        nvt_hid_stylus_report rep;
        // Pen units match the finger range (owner test: with the doubled range from novatek,stylus-resol-double the pen
        // only reached the top-left quarter of the screen).
        nvt_stylus_to_hid(&st, absXMax ? absXMax : NVT_PEN_MAX_X_DOUBLE / 2u, absYMax ? absYMax : NVT_PEN_MAX_Y_DOUBLE / 2u, &rep);
        const uint32_t n = native_pen_active_frames = native_pen_active_frames + 1;
        if (n == 1 || !(n & 511u))
            IOLog("PipaPen: active %u raw x=%u y=%u p=%u d=%u tilt=%d,%d btn=%u%u bat=%u max=%u,%u -> %u,%u flags=0x%02x\n", (unsigned)n,
                  (unsigned)st.x, (unsigned)st.y, (unsigned)st.pressure, (unsigned)st.distance, (int)st.tilt_x, (int)st.tilt_y,
                  (unsigned)st.btn1, (unsigned)st.btn2, (unsigned)st.battery, (unsigned)absXMax, (unsigned)absYMax,
                  (unsigned)(rep.x_lo | (rep.x_hi << 8)), (unsigned)(rep.y_lo | (rep.y_hi << 8)), (unsigned)rep.flags);
        gPenWasInRange = true;
        // Rate limit: continuous hover made the whole tablet slow (owner observation). Transitions (tip, barrel, entering
        // range) always go out; movement at most every 16 ms with the tip down, 33 ms hovering, and only past ~1 pixel. The native
        // pen takes strokes every 8 ms, and pressure changes count as movement.
        static uint64_t lastNs;
        static uint8_t lastFlags = 0xff;
        static uint16_t lastPx, lastPy, lastPressure;
        const uint16_t px = static_cast<uint16_t>(rep.x_lo | (rep.x_hi << 8)), py = static_cast<uint16_t>(rep.y_lo | (rep.y_hi << 8));
        uint64_t now = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &now);
        if (rep.flags == lastFlags) {
            const bool stroke = (rep.flags & 0x01u) && gStylus;
            const uint64_t interval = stroke ? 7500000ull : (rep.flags & 0x01u) ? 16000000ull : 33000000ull;
            const int step = stroke ? 4 : 12, dp = static_cast<int>(st.pressure) - lastPressure;
            const int dx = static_cast<int>(px) - lastPx, dy = static_cast<int>(py) - lastPy;
            if (now - lastNs < interval) return;
            if (dx < step && dx > -step && dy < step && dy > -step && (!stroke || (dp < 32 && dp > -32))) return;
        }
        lastNs = now;
        lastFlags = rep.flags;
        lastPx = px;
        lastPy = py;
        lastPressure = st.pressure;
        pipaPenDispatch(px, py, rep.flags, static_cast<uint32_t>(rep.p_lo | (rep.p_hi << 8)) | (static_cast<uint32_t>(static_cast<uint8_t>(rep.tilt_x)) << 16)
                                               | (static_cast<uint32_t>(static_cast<uint8_t>(rep.tilt_y)) << 24));
        return;
    }
    native_pen_none_frames = native_pen_none_frames + 1;
    if (gPenWasInRange) {
        gPenWasInRange = false;
        IOLog("PipaPen: out of range after %u active frames\n", (unsigned)native_pen_active_frames);
        pipaPenDispatch(0, 0, 0, 0);
    }
}

extern "C" IOService *native_hid_input_allocate(void) { return new PipaMacHidInput; }
extern "C" IOService *native_hid_touch_allocate(void) {
    PipaMacHidInput *device = nativeTouchRequested() ? new PipaMacHidInput : nullptr;
    if (device) device->setTouchRole();
    return device;
}
extern "C" IOService *native_hid_pen_allocate(void) {
    PipaMacHidInput *device = nativePenRequested() ? new PipaMacHidInput : nullptr;
    if (device) device->setPenRole();
    return device;
}
