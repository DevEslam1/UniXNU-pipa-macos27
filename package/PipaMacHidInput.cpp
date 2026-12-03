// SPDX-License-Identifier: BSD-2-Clause-Patent
// macOS 27.3 (26C5035r) HID input driver: exposes Xiaomi Pad 6 Novatek NT36532 touch as a
// standard USB-tablet-style Absolute Mouse/Pointer (0..32767 X/Y + Button 1 click) alongside
// Boot Keyboard and Consumer Control (Power/Volume buttons).
#include "OriginalHidDeviceMacABI.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSString.h>
#include <stdint.h>
#include <string.h>

extern "C" void native_hid_input_observed(unsigned, int);
extern "C" void native_touch_set_sink(void (*)(void *), void *) __attribute__((weak_import));
extern "C" void native_buttons_set_sink(void (*)(void *, uint32_t), void *) __attribute__((weak_import));
extern "C" {
extern volatile uint32_t native_touch_seq, native_touch_count, native_touch_hid_reports;
extern volatile int native_touch_xs[12], native_touch_ys[12], native_touch_ids[12];
}

// Combined HID report descriptor:
//   Report 1: Standard Boot Keyboard (8 bytes)
//   Report 2: Consumer Control (1 byte: Menu/Home, Power, Volume Up, Volume Down)
//   Report 3: Absolute Mouse / Pointer (5 bytes: Buttons 1..3 + pad, Abs X 0..32767, Abs Y 0..32767)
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
    0xc0,             //   End Collection (Physical)
    0xc0,             // End Collection (Application)
};

class PipaMacHidInput : public IOHIDDevice {
    OSDeclareDefaultStructors(PipaMacHidInput)

    IOWorkLoop *inputLoop = nullptr;
    uint32_t lastSeq = 0;
    bool wasDown = false;
    uint16_t lastX = 0;
    uint16_t lastY = 0;

    static uint16_t scaleCoord(int value, int maxVal) {
        if (value <= 0) return 0;
        if (value >= maxVal) return 32767;
        return static_cast<uint16_t>((static_cast<uint64_t>(value) * 32767ULL) / static_cast<uint64_t>(maxVal));
    }

    IOReturn sendPointerReport(uint8_t buttons, uint16_t x, uint16_t y) {
        unsigned char report[6] = {
            3,
            buttons,
            static_cast<unsigned char>(x & 0xffu),
            static_cast<unsigned char>((x >> 8) & 0xffu),
            static_cast<unsigned char>(y & 0xffu),
            static_cast<unsigned char>((y >> 8) & 0xffu),
        };
        IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        IOReturn result = buffer ? handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        return result;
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

    void touchSend() {
        uint32_t before = native_touch_seq;
        if ((before & 1u) || before == lastSeq) return;
        __asm__ volatile("dmb ish" ::: "memory");
        unsigned count = native_touch_count;
        int rawX = count ? native_touch_xs[0] : 0;
        int rawY = count ? native_touch_ys[0] : 0;
        __asm__ volatile("dmb ish" ::: "memory");
        if (native_touch_seq != before) return;
        lastSeq = before;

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

    static IOReturn buttonsAction(OSObject *owner, void *mask, void *, void *, void *) {
        PipaMacHidInput *self = OSDynamicCast(PipaMacHidInput, owner);
        if (!self) return kIOReturnSuccess;
        unsigned char report[2] = {2, static_cast<unsigned char>(reinterpret_cast<uintptr_t>(mask) & 0x0eu)};
        IOBufferMemoryDescriptor *buffer = IOBufferMemoryDescriptor::withBytes(report, sizeof(report), kIODirectionNone);
        IOReturn result = buffer ? self->handleReport(buffer, kIOHIDReportTypeInput, 0) : kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        native_hid_input_observed(4, result);
        return kIOReturnSuccess;
    }

public:
    IOWorkLoop *getWorkLoop() const override { return inputLoop; }
    OSString *newTransportString() const override { return OSString::withCString("SPI"); }
    OSString *newProductString() const override { return OSString::withCString("Xiaomi Pad 6 Touch & Keys"); }

    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if (!out) return kIOReturnBadArgument;
        *out = IOBufferMemoryDescriptor::withBytes(kMacHidReportDescriptor, sizeof(kMacHidReportDescriptor), kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }

    bool start(IOService *provider) override {
        inputLoop = IOWorkLoop::workLoop();
        if (!inputLoop) return false;
        if (!setProperty("HIDDefaultBehavior", kOSBooleanTrue)) return false;
        setProperty("Built-In", kOSBooleanTrue);
        setProperty("DisplayIntegrated", kOSBooleanTrue);
        if (!IOHIDDevice::start(provider)) return false;
        registerService();
        if (&native_touch_set_sink != nullptr) {
            native_touch_set_sink(&PipaMacHidInput::touchNotify, this);
        }
        if (&native_buttons_set_sink != nullptr) {
            native_buttons_set_sink(&PipaMacHidInput::buttonsNotify, this);
        }
        setProperty("OfflineInputProbe", kOSBooleanTrue);
        native_hid_input_observed(2, 0);
        return true;
    }

    void stop(IOService *provider) override {
        if (&native_touch_set_sink != nullptr) native_touch_set_sink(nullptr, nullptr);
        if (&native_buttons_set_sink != nullptr) native_buttons_set_sink(nullptr, nullptr);
        IOHIDDevice::stop(provider);
    }

    void free() override {
        OSSafeReleaseNULL(inputLoop);
        IOHIDDevice::free();
    }
};

OSDefineMetaClassAndStructors(PipaMacHidInput, IOHIDDevice)

extern "C" IOService *native_hid_input_allocate(void) { return new PipaMacHidInput; }
extern "C" IOService *native_hid_touch_allocate(void) { return nullptr; }
