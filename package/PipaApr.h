/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The APR transport to pipa's audio DSP (SM8250 firmware speaks APR, not the GPR of SM8550) over PipaAdsp's "apr_audio_svc" channel. */
#ifndef PIPA_APR_H
#define PIPA_APR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define PIPA_APR_MAX 512u
#define PIPA_APR_BUFFER (256u * 1024u)
typedef struct {
    uint32_t up;            /* the DSP opened the channel */
    uint32_t buffer_error;  /* 0: the buffer is mapped for the DSP */
    uint64_t buffer_pa;     /* as the DSP sees it (AprWindow.h); its address is buffer_pa | 1 << 32 (stream 0x1801 & 15) */
    uint32_t sent, received, dropped;
    const char *smmu;       /* the SMMU helper's error, or null */
} PipaAprInfo;
void pipa_apr_start(void);
/* One whole packet, header included. 0 queued, otherwise an errno value. */
int pipa_apr_packet(const void *packet, uint32_t length);
/* Takes the oldest received packet: its length, 0 when there is none. */
uint32_t pipa_apr_take(void *to, uint32_t room);
/* Maps the buffer and the SMMU stream, once; 0 or an errno value. */
int pipa_apr_map(void);
/* Fills the buffer with a sine of 16-bit samples, peak at most 1024 (-30 dBFS); hz 0 is silence. */
int pipa_apr_tone(uint32_t hz, uint32_t peak, uint32_t channels);
void pipa_apr_info(PipaAprInfo *info);
/* The mapped buffer (write-combined), null before pipa_apr_map; and one listener for received packets, on the DSP thread. */
void *pipa_apr_buffer(void);
void pipa_apr_listen(void (*listener)(const uint8_t *packet, uint32_t length));
#ifdef __cplusplus
}
#endif
#endif
