/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Development interface to PipaApr.cpp, root only (both directions):
 *   kern.pipa_apr       write: one APR packet in hex, or "map", or "tone HZ PEAK CHANNELS", "sound" (start
 *                       the playback service), "line SYNC INVERT DELAY SLOTS MASK CHANNELS" (next start of playback); read: the packets received since the last
 *                       read, one line of hex each
 *   kern.pipa_apr_info  the channel, the counters and the buffer's DSP address
 * A raw command path to the audio DSP: exists only when the DSP was started with adsp=2. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <libkern/libkern.h>
#include <IOKit/IOLib.h>
#include "PipaApr.h"
#include "PipaAudio.h"
#include "PipaSound.h"

#define TEXT 4096

static int nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int command(const char *text, size_t length)
{
    if (!strncmp(text, "map", 4)) return pipa_apr_map();
    if (!strncmp(text, "tone ", 5)) {
        char *at = __DECONST(char *, text + 5);
        const uint32_t hz = (uint32_t)strtoul(at, &at, 10), peak = (uint32_t)strtoul(at, &at, 10), channels = (uint32_t)strtoul(at, &at, 10);
        return pipa_apr_tone(hz, peak, channels);
    }
    if (!strncmp(text, "sound", 6)) return pipa_sound_start() ? ENOMEM : 0;
    if (!strncmp(text, "amp ", 4)) {
        const char *at = strchr(text + 4, ' ');
        return pipa_audio_amps(text + 4, at ? (uint32_t)strtoul(at + 1, NULL, 10) : 0);
    }
    if (!strncmp(text, "line ", 5)) {
        char *at = __DECONST(char *, text + 5);
        uint32_t v[6];
        for (unsigned i = 0; i < 6; ++i) v[i] = (uint32_t)strtoul(at, &at, 0);
        if (v[0] > 1 || v[1] > 1 || v[2] > 2 || !v[3] || v[3] > 8 || !v[4] || v[4] >> v[3] || !v[5] || v[5] > 2) return EINVAL;
        pipa_sound_line = (PipaSoundLine){(uint16_t)v[0], (uint16_t)v[1], (uint16_t)v[2], (uint16_t)v[3], v[4], v[5]};
        return 0;
    }
    uint32_t words[PIPA_APR_MAX / 4];
    uint8_t *bytes = (uint8_t *)words;
    if ((length & 1) || length / 2 > sizeof words) return EINVAL;
    for (size_t i = 0; i < length / 2; ++i) {
        const int high = nibble(text[2 * i]), low = nibble(text[2 * i + 1]);
        if (high < 0 || low < 0) return EINVAL;
        bytes[i] = (uint8_t)(high << 4 | low);
    }
    return pipa_apr_packet(words, (uint32_t)(length / 2));
}

static int apr_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
    int error = 0;
    if (!kauth_cred_issuser(kauth_cred_get())) return EPERM;
    char *text = IOMallocZeroData(TEXT);
    if (!text) return ENOMEM;
    if (req->newptr) {
        if (!req->newlen || req->newlen >= TEXT) error = EINVAL;
        else if (!(error = SYSCTL_IN(req, text, req->newlen))) error = command(text, strnlen(text, TEXT));
    } else if (!req->oldptr) {
        error = SYSCTL_OUT(req, text, TEXT);
    } else {
        static const char hex[] = "0123456789abcdef";
        uint32_t words[PIPA_APR_MAX / 4], length;
        size_t at = 0;
        while (at + 2 * sizeof words + 2 < TEXT && (length = pipa_apr_take(words, sizeof words))) {
            for (uint32_t i = 0; i < length; ++i) {
                const uint8_t b = ((uint8_t *)words)[i];
                text[at++] = hex[b >> 4];
                text[at++] = hex[b & 15];
            }
            text[at++] = '\n';
        }
        error = SYSCTL_OUT(req, text, at + 1);
    }
    IOFreeData(text, TEXT);
    return error;
}
SYSCTL_PROC(_kern, OID_AUTO, pipa_apr, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, apr_sysctl, "A", "audio DSP packets");

static int info_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
    char text[256];
    PipaAprInfo info;
    if (!kauth_cred_issuser(kauth_cred_get())) return EPERM;
    pipa_apr_info(&info);
    const int n = scnprintf(text, sizeof text, "up=%u sent=%u received=%u dropped=%u buffer=%d pa=%llx smmu=%s", info.up, info.sent,
                            info.received, info.dropped, (int)info.buffer_error, info.buffer_pa, info.smmu ? info.smmu : "-");
    return SYSCTL_OUT(req, text, (size_t)n + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, pipa_apr_info, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, info_sysctl, "A", "audio DSP channel state");
