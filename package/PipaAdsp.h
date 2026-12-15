/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* From UniXNU-sheng package/ShengAdsp.h (632d260). Clients of the audio DSP (PipaAdsp.cpp): a client registers a GLINK channel by name at any time (before or after the DSP is up) and
 * gets its state and messages through callbacks that run on the DSP thread; they must not block (copy what they need and wake their own
 * thread). Sends are queued and go out from the DSP thread, so a caller never waits for the DSP. */
#ifndef PIPA_ADSP_H
#define PIPA_ADSP_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PIPA_ADSP_MAX_MESSAGE 560u

typedef struct PipaAdspChannel PipaAdspChannel;
typedef struct {
    void (*state)(void *context, int up);
    void (*receive)(void *context, const uint8_t *data, uint32_t length);
} PipaAdspClient;

/* Registers the channel; intent_size/intent_count are the receive buffers offered to the DSP. initiator: we open it (otherwise we answer
 * the DSP's open). Returns null when out of slots or memory. Weak-imported by clients: the DSP code may be absent from a build. */
PipaAdspChannel *pipa_adsp_channel(const char *name, uint32_t intent_size, uint32_t intent_count, int initiator,
                                     const PipaAdspClient *client, void *context);
/* Queues one message (at most PIPA_ADSP_MAX_MESSAGE bytes): 0 queued, -1 queue full or too big, -2 bad arguments. */
int pipa_adsp_send(PipaAdspChannel *channel, const void *data, uint32_t length);

/* Boot argument adsp: 0 nothing, 1 survey, 2 start the DSP, 3 also the playback service. The second function: 0, or the
 * argument when the DSP is wanted. */
void pipa_adsp_probe(void);
int pipa_adsp_running_requested(void);

#ifdef __cplusplus
}
#endif
#endif
