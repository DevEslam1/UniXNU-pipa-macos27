// SPDX-License-Identifier: BSD-2-Clause-Patent
// Darwin userland CoreAudio AudioServerPlugIn HAL shim for Xiaomi Pad 6 (pipa).
//
// Exposes "Speaker", "Hawking" (VirtualAudio companion), and "Codec" (4-channel 'MCCs'=4 WCD9380 mic)
// to CoreAudio / mediaserverd and bridges volume/mute/micbias changes directly to PipaAudioDevice &
// PipaWcd9380 in IORegistry (`IORegistryEntrySetCFProperties`).
//
// Attribution:
//   Darwin 26/27 AudioServerPlugIn COM ABI & VirtualAudio routing conventions informed by
//   oosexgang/hakios-xnu-kernel (components/audio/audio_plugin.c, APSL-2.0).
//   Clean-room BSD-2-Clause-Patent implementation targeting pipa's AW88261 + WCD9380 drivers.
#include "pipa_audio_hal_core.h"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreFoundation/CFPlugInCOM.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>

static pthread_mutex_t gHalLock = PTHREAD_MUTEX_INITIALIZER;
static io_service_t gAudioSvc = IO_OBJECT_NULL;
static io_service_t gCodecSvc = IO_OBJECT_NULL;
static float gSpeakerVolume = 1.0f;
static uint32_t gSelectedMics[4] = { PIPA_HAL_MIC_IMIC, 0u, 0u, 0u };
static uint32_t gSelectedMicCount = 1u;
static uint64_t gAnchorTicks[3] = { 0ULL, 0ULL, 0ULL };
static double gTicksPerFrame = 0.0;

static io_service_t getService(io_service_t *slot, const char *name) {
    if (*slot == IO_OBJECT_NULL) {
        *slot = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(name));
    }
    return *slot;
}

static bool setIokitU32(io_service_t svc, CFStringRef key, uint32_t val) {
    if (svc == IO_OBJECT_NULL) return false;
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &val);
    if (!num) return false;
    const void *ks[1] = { key };
    const void *vs[1] = { num };
    CFDictionaryRef d = CFDictionaryCreate(kCFAllocatorDefault, ks, vs, 1,
                                           &kCFTypeDictionaryKeyCallBacks,
                                           &kCFTypeDictionaryValueCallBacks);
    kern_return_t kr = d ? IORegistryEntrySetCFProperties(svc, d) : kIOReturnNoMemory;
    if (d) CFRelease(d);
    CFRelease(num);
    return kr == KERN_SUCCESS;
}

static bool setIokitBool(io_service_t svc, CFStringRef key, bool val) {
    if (svc == IO_OBJECT_NULL) return false;
    const void *ks[1] = { key };
    const void *vs[1] = { val ? kCFBooleanTrue : kCFBooleanFalse };
    CFDictionaryRef d = CFDictionaryCreate(kCFAllocatorDefault, ks, vs, 1,
                                           &kCFTypeDictionaryKeyCallBacks,
                                           &kCFTypeDictionaryValueCallBacks);
    kern_return_t kr = d ? IORegistryEntrySetCFProperties(svc, d) : kIOReturnNoMemory;
    if (d) CFRelease(d);
    return kr == KERN_SUCCESS;
}

int pipa_audio_hal_apply_volume(float scalar) {
    pthread_mutex_lock(&gHalLock);
    gSpeakerVolume = pipa_hal_db_to_scalar(pipa_hal_scalar_to_db(scalar));
    int32_t dbTenths = pipa_hal_scalar_to_db_tenths(gSpeakerVolume);
    uint32_t pct = pipa_hal_scalar_to_percent(gSpeakerVolume);
    io_service_t svc = getService(&gAudioSvc, PIPA_AUD_IOKIT_DEVICE);
    bool ok = setIokitU32(svc, CFSTR(PIPA_AUD_PROP_VOL_PCT), pct);
    (void)setIokitU32(svc, CFSTR(PIPA_AUD_PROP_VOL_DB_TENTHS), (uint32_t)dbTenths);
    (void)setIokitBool(svc, CFSTR(PIPA_AUD_PROP_MUTE), pct == 0u);
    pthread_mutex_unlock(&gHalLock);
    return ok ? 0 : -1;
}

int pipa_audio_hal_select_mics(const uint32_t *sources, uint32_t count) {
    if (!sources || count == 0u || count > 4u) return -1;
    pthread_mutex_lock(&gHalLock);
    memcpy(gSelectedMics, sources, count * sizeof(uint32_t));
    gSelectedMicCount = count;
    uint32_t mask = pipa_hal_mics_to_wcd_mask(sources, count);
    io_service_t svc = getService(&gCodecSvc, PIPA_AUD_IOKIT_CODEC);
    bool ok = setIokitU32(svc, CFSTR(PIPA_WCD_PROP_MICBIAS_MASK), mask);
    (void)setIokitBool(svc, CFSTR(PIPA_WCD_PROP_CAPTURE_ACTIVE), mask != 0u);
    pthread_mutex_unlock(&gHalLock);
    return ok ? 0 : -1;
}

void pipa_audio_hal_init_clock(void) {
    mach_timebase_info_data_t tb = { 1u, 1u };
    mach_timebase_info(&tb);
    double nsPerTick = (double)tb.numer / (double)tb.denom;
    gTicksPerFrame = (1e9 / (double)PIPA_HAL_SAMPLE_RATE_HZ) / nsPerTick;
    uint64_t now = mach_absolute_time();
    for (unsigned i = 0; i < 3u; ++i) gAnchorTicks[i] = now;
}
#else
int pipa_audio_hal_host_available(void) { return 1; }
#endif
