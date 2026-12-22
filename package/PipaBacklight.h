// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public interface for pipa's Kinetic KTZ8866 display backlight driver (PipaBacklight.cpp).
#ifndef PIPA_BACKLIGHT_H
#define PIPA_BACKLIGHT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Boot-log status rows and counters (consumed by BootRamoops.c or diagnostics).
extern char pipa_backlight_row[128];
extern volatile uint32_t pipa_backlight_stage_req;
extern volatile uint32_t pipa_backlight_stage_done;
extern volatile uint32_t pipa_backlight_current;
extern volatile uint32_t pipa_backlight_enabled;
extern volatile int pipa_backlight_error;

// Staged entry point invoked from LegacyDisplayProbe.cpp's late probe (boot arg: pipa-backlight=<0..4>).
void pipa_backlight_probe(void);

// Runtime brightness and blank hooks callable from display/power management or IOKit user clients.
// brightness: 0..2047 (11-bit KTZ8866 scale). Returns 0 on success, negative error code on failure.
int pipa_backlight_set_brightness(uint32_t brightness);
int pipa_backlight_set_percent(unsigned percent);
int pipa_backlight_set_power(int on);
int pipa_backlight_set_dim(int dim);

#ifdef __cplusplus
}

#ifdef KERNEL
#include <IOKit/IOService.h>

// IOKit display backlight service published at stage 4 for macOS/iPadOS Display & Backlight clients.
class PipaBacklight : public IOService {
    OSDeclareDefaultStructors(PipaBacklight)

public:
    const OSMetaClass *getMetaClass() const override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn setProperties(OSObject *properties) override;

    IOReturn setBrightnessRaw(uint32_t raw);
    uint32_t getBrightnessRaw(void) const;
    IOReturn setBlanked(bool blanked);
    IOReturn setDimmed(bool dimmed);
    void publishTelemetry(void);
};
#endif
#endif

#endif
