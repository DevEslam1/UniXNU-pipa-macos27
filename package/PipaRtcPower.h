// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef PIPA_RTC_POWER_H
#define PIPA_RTC_POWER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern char native_rtcpower_row[160];
extern volatile uint32_t native_rtcpower_epoch;
extern volatile int native_rtcpower_error;

void pipa_rtcpower_probe(void);
int pipa_rtc_read_epoch(uint32_t *out_sec);

#ifdef __cplusplus
}
#endif

#endif  // PIPA_RTC_POWER_H
