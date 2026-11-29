// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public interface for pipa's Sensors (SLPI/SSC + Hall Lid) and PSCI 1.0 Deep Sleep / Idle driver.
#ifndef PIPA_SENSORS_SLEEP_H
#define PIPA_SENSORS_SLEEP_H

#include <stdint.h>
#include "SensorsSleepBoard.h"

#ifdef __cplusplus
extern "C" {
#endif

// Boot-log status rows and telemetry counters (consumed by BootRamoops.c or diagnostics).
extern char pipa_sensors_row[128];
extern char pipa_sleep_row[128];
extern volatile uint32_t pipa_sensors_stage_req;
extern volatile uint32_t pipa_sensors_stage_done;
extern volatile uint32_t pipa_hall_lid_closed;
extern volatile uint32_t pipa_hall_folio_closed;
extern volatile int pipa_sensors_error;

extern volatile uint32_t pipa_sleep_stage_req;
extern volatile uint32_t pipa_sleep_stage_done;
extern volatile uint32_t pipa_psci_version;
extern volatile uint32_t pipa_psci_features_mask;
extern volatile uint32_t pipa_sleep_idle_entries;
extern volatile int pipa_sleep_error;

// Staged entry points invoked from LegacyDisplayProbe.cpp's late probe:
//   pipa-sensors=<0..3>
//   pipa-sleep=<0..3>
void pipa_sensors_probe(void);
void pipa_sleep_probe(void);

// Safe PSCI 1.0 CPU idle helper (respects pipa-sleep stage; stage 2 = WFI standby only, stage 3 = power collapse).
int pipa_sleep_enter_cpu_idle(unsigned cpu_id, uint32_t expected_idle_us, int allow_cluster);

#ifdef __cplusplus
}

#ifdef KERNEL
#include <IOKit/IOService.h>

class PipaSensors : public IOService {
    OSDeclareDefaultStructors(PipaSensors)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void publishTelemetry(void);
};

class PipaSleep : public IOService {
    OSDeclareDefaultStructors(PipaSleep)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void publishTelemetry(void);
};
#endif
#endif

#endif
