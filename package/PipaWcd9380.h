// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public interface for pipa's WCD9380 codec + SoundWire v1.5.1 internal mic & analog USB-C audio driver.
#ifndef PIPA_WCD9380_H
#define PIPA_WCD9380_H

#include <stdint.h>
#include "Wcd9380Board.h"

#ifdef __cplusplus
extern "C" {
#endif

// Boot-log status row and counters (consumed by BootRamoops.c or diagnostics).
extern char pipa_wcd9380_row[128];
extern volatile uint32_t pipa_wcd9380_stage_req;
extern volatile uint32_t pipa_wcd9380_stage_done;
extern volatile uint32_t pipa_wcd9380_swr1_ver;
extern volatile uint32_t pipa_wcd9380_swr2_ver;
extern volatile uint32_t pipa_wcd9380_variant;
extern volatile uint32_t pipa_wcd9380_micbias_mask;
extern volatile uint32_t pipa_wcd9380_usbc_audio_mode;
extern volatile uint32_t pipa_wcd9380_capture_active;
extern volatile int pipa_wcd9380_error;

// Staged entry point invoked from LegacyDisplayProbe.cpp's late probe (boot arg: pipa-wcd9380=<0..4>).
void pipa_wcd9380_probe(void);

// Decoupled callback for FSA4480 USB-C analog audio switch (package/PipaUsbC.cpp) to notify attach/detach.
int pipa_wcd9380_notify_usb_audio(enum wcd_usbc_audio_mode mode);

// Enable/disable internal analog microphone bias rails (bitmask bits 0..3 -> MICBIAS1..4 at 2750 mV).
int pipa_wcd9380_set_micbias(uint32_t mask);

// Select active Darwin CoreAudio 'Codec' microphone sources ('imic'/'smic'/'fmic'/'lmic') and update MICBIAS rails.
int pipa_wcd9380_select_mic_sources(const uint32_t *fourccs, size_t count);

// Enable/disable internal analog mic capture path (MICBIAS1/3 for primary AMICs + capture telemetry).
int pipa_wcd9380_capture_set(int active);

#ifdef __cplusplus
}

#ifdef KERNEL
#include <IOKit/IOService.h>

class PipaWcd9380 : public IOService {
    OSDeclareDefaultStructors(PipaWcd9380)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn setProperties(OSObject *properties) override;
    void publishTelemetry(void);
};
#endif
#endif

#endif
