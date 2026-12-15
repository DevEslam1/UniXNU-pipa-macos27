/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef PIPA_SOUND_H
#define PIPA_SOUND_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* The TDM line to the amplifiers: frame sync mode (0 one bit, 1 one slot), inverted sync, sync to data delay in bits, slots of 32 bits per
 * frame, mask of the slots we drive, channels. Read each time playback starts. */
typedef struct {uint16_t sync_mode, invert, delay, slots; uint32_t mask, channels;} PipaSoundLine;
extern PipaSoundLine pipa_sound_line;
int pipa_sound_start(void);
#ifdef __cplusplus
}
#endif
#endif
