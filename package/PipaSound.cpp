// SPDX-License-Identifier: BSD-2-Clause-Patent
// Playback through pipa's audio DSP for the macOS audio server: one thread takes the plug-in's samples from a shared ring, hands them to the
// DSP's stream manager (ASM) in 10 ms buffers and keeps the shared timeline. Ring, timeline and drift handling follow UniXNU-sheng
// package/AudioProbe.cpp (632d260); the DSP commands are APR's, written for this firmware.
//
// Path: ring -> ASM session 1 (16-bit PCM) -> ADM device (no processing) -> AFE port 0x9020, the tertiary TDM line to the four AW88261
// amplifiers. The bit clock runs only while something plays.
//
// Boot argument adsp: 2 starts the DSP only; 3 also runs this service. The amplifiers are not touched here: with adsp=3 the path carries
// samples and the speakers stay silent.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/c++/OSMetaClass.h>
#include <mach/kmod.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include "PipaApr.h"
#include "PipaAudio.h"
#include "AprWindow.h"
#include "PipaSound.h"
#include "ShengAudioAbi.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void pipa_sound_static_init(void) __asm__("__GLOBAL__sub_I_PipaSoundService.cpp");
void sheng_audio_service_start(void);
extern volatile int32_t native_audio_service[8];
// Line settings: see PipaSound.h. pipa's stock overlay gives sync mode 0, inverted sync and one bit of delay.
// Sync mode 1, not inverted (AudioBoard.h): with mode 0 two of the four amplifiers lost the clock in silence and none switched (perf48).
PipaSoundLine pipa_sound_line = {1, 0, 1, 4, 0x3, 2};
}

// The timeline math below divides __uint128_t values, which clang lowers to a __udivti3 libcall.
// Apple toolchains provide it from compiler-rt; the Linux kernel toolchain does not link builtins,
// so carry a weak bitwise fallback (only shifts/subtracts, never a libcall itself). A strong
// toolchain definition, when linked, wins over this one.
extern "C" __attribute__((weak)) unsigned __int128 __udivti3(unsigned __int128 a, unsigned __int128 b) {
    if (b == 0) return a;
    unsigned __int128 q = 0, r = 0;
    for (int i = 127; i >= 0; --i) {
        r = (r << 1) | ((a >> i) & 1);
        if (r >= b) { r -= b; q |= (unsigned __int128)1 << i; }
    }
    return q;
}

namespace {
constexpr uint32_t kRate = SHENG_AUDIO_RATE, kChannels = SHENG_AUDIO_OUT_CHANNELS, kPeriod = SHENG_AUDIO_PERIOD_FRAMES;
constexpr uint32_t kRing = SHENG_AUDIO_RING_FRAMES, kPeriodBytes = kPeriod * kChannels * 2, kSlots = 8, kInFlight = 4;
constexpr uint32_t kLead = 30 * kPeriod, kKeepMs = 5000;
constexpr uint8_t kCore = 3, kAfe = 4, kAsm = 7, kAdm = 8;
constexpr uint16_t kPort = 0x9020, kSession = 1 << 8 | 1;
constexpr uint32_t kBasicResult = 0x110e8, kWriteDone = 0x10d99;
constexpr unsigned kAnswers = 32;

struct Answer {uint32_t opcode, token, length; uint32_t word[4];};
IOLock *gLock;
Answer gAnswers[kAnswers];
unsigned gHead, gCount;
uint32_t gWant, gServing, gToken;
IOBufferMemoryDescriptor *gControl, *gOut, *gIn;
ShengAudioControl *gCtl;
int16_t *gRing;
uint8_t *gDsp;             // the DSP's buffer, write-combined
uint64_t gDspPa;
uint32_t gMapHandle;
uint16_t gCopp;
bool gMapped, gRunning;
uint64_t gNext, gDone, gFirst;
uint32_t gInFlight;
int64_t gBaseLead;
uint64_t gLastDone;

uint64_t nowMs() {uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns / 1000000;}

void listener(const uint8_t *data, uint32_t length) {
    const uint32_t header = apr_header_bytes(data, length);
    if (!header) return;
    Answer a = {};
    memcpy(&a.token, data + 12, 4);
    memcpy(&a.opcode, data + 16, 4);
    a.length = length - header;
    memcpy(a.word, data + header, a.length < sizeof a.word ? a.length : sizeof a.word);
    IOLockLock(gLock);
    if (gCount < kAnswers) {gAnswers[(gHead + gCount++) % kAnswers] = a; IOLockWakeup(gLock, &gCount, true);}
    IOLockUnlock(gLock);
}
// The next answer, or false after ms (or when a start or stop request arrives).
bool next(Answer &a, uint32_t ms) {
    IOLockLock(gLock);
    if (!gCount) {
        AbsoluteTime deadline;
        clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
        (void)IOLockSleepDeadline(gLock, &gCount, deadline, THREAD_UNINT);
    }
    const bool got = gCount != 0;
    if (got) {a = gAnswers[gHead]; gHead = (gHead + 1) % kAnswers; gCount--;}
    IOLockUnlock(gLock);
    return got;
}

int send(uint8_t service, uint32_t opcode, const void *payload, uint32_t length, uint16_t source, uint16_t target, uint32_t token) {
    struct __attribute__((packed)) {
        uint16_t field, size; uint8_t ss, sd; uint16_t sp; uint8_t ds, dd; uint16_t dp; uint32_t token, opcode; uint8_t body[128];
    } p = {0x250, (uint16_t)(20 + length), service, 5, source, service, 4, target, token, opcode, {}};
    if (length > sizeof p.body) return -1;
    if (length) memcpy(p.body, payload, length);
    return pipa_apr_packet(&p, 20 + length);
}

void finished(const Answer &a);
// Sends a command and waits for its answer: a basic result for the opcode, or the given reply.
bool command(const char *what, uint8_t service, uint32_t opcode, const void *payload, uint32_t length, uint16_t source, uint16_t target,
             uint32_t reply = 0, Answer *out = nullptr) {
    const uint32_t token = ++gToken << 8;
    const int rc = send(service, opcode, payload, length, source, target, token);
    if (rc) {IOLog("PipaSound: %s not sent (%d)\n", what, rc); return false;}
    const uint64_t end = nowMs() + 1000;
    Answer a;
    while (nowMs() < end) {
        if (!next(a, 100)) continue;
        if (a.opcode == kWriteDone) {finished(a); continue;}
        if (reply && a.opcode == reply) {if (out) *out = a; return true;}
        if (a.opcode == kBasicResult && a.word[0] == opcode) {
            if (!a.word[1] && !reply) return true;
            if (a.word[1]) {IOLog("PipaSound: %s refused, status %x\n", what, a.word[1]); return false;}
        }
    }
    IOLog("PipaSound: %s had no answer\n", what);
    return false;
}

// ---- the line (AFE) ----
bool portParameter(const char *what, uint32_t module, uint32_t parameter, const void *data, uint16_t size) {
    struct __attribute__((packed)) {uint16_t port, bytes; uint32_t low, high, handle, module, parameter; uint16_t size, zero; uint8_t data[64];} p =
        {kPort, (uint16_t)(12 + size), 0, 0, 0, module, parameter, size, 0, {}};
    memcpy(p.data, data, size);
    return command(what, kAfe, 0x100ef, &p, 28u + size, 0, 0);
}
bool clock(uint32_t hz) {
    struct __attribute__((packed)) {
        uint32_t bytes, low, high, handle, module, parameter; uint16_t size, zero;
        uint32_t version, id, hz; uint16_t attribute, root; uint32_t enable;
    } p = {12 + 20, 0, 0, 0, 0x1028f, 0x10290, 20, 0, 1, 0x204, hz, 1, 0, hz ? 1u : 0u};
    return command(hz ? "clock on" : "clock off", kAfe, 0x100f3, &p, sizeof p, 0, 0);
}
bool startLine() {
    const PipaSoundLine &l = pipa_sound_line;
    struct __attribute__((packed)) {
        uint32_t version, channels, rate, bits; uint16_t format, mode, source, slots, output, invert, delay, width; uint32_t mask;
    } tdm = {1, l.channels, kRate, 16, 0, l.sync_mode, 1, l.slots, 0, l.invert, l.delay, 32, l.mask};
    struct __attribute__((packed)) {uint32_t version; uint16_t channels, bits; uint32_t align; uint16_t offset[8];} map = {1, (uint16_t)l.channels, 16, 0, {}};
    for (unsigned i = 0; i < 8; ++i) map.offset[i] = i < l.channels ? (uint16_t)(4 * i) : 0xffff;
    const uint16_t port[2] = {kPort, 0};
    return clock(kRate * 32u * l.slots) && portParameter("line format", 0x1020c, 0x1029d, &tdm, sizeof tdm) &&
           portParameter("slot map", 0x1028a, 0x10297, &map, sizeof map) && command("line start", kAfe, 0x100e5, port, 4, 0, 0);
}
void stopLine() {
    const uint16_t port[2] = {kPort, 0};
    (void)command("line stop", kAfe, 0x100e6, port, 4, 0, 0);
    (void)clock(0);
}

// ---- the stream (ASM) and its device (ADM) ----
bool mapBuffer() {
    if (gMapped) return true;
    if (pipa_apr_map()) return false;
    PipaAprInfo info;
    pipa_apr_info(&info);
    gDspPa = info.buffer_pa;
    gDsp = static_cast<uint8_t *>(pipa_apr_buffer());
    const struct __attribute__((packed)) {uint16_t pool, regions; uint32_t flags, low, high, bytes;} p = {3, 1, 0, (uint32_t)gDspPa, 1, 65536};
    Answer a;
    if (!gDsp || !command("buffer map", kAsm, 0x10d92, &p, sizeof p, kSession, 0, 0x10d93, &a) || !a.word[0]) return false;
    gMapHandle = a.word[0];
    return gMapped = true;
}
bool openStream() {
    const struct __attribute__((packed)) {uint32_t flags; uint16_t sink, bits; uint32_t topology, format;} open = {0, 0, 16, 0x10c68, 0x10da5};
    if (!command("stream open", kAsm, 0x10db3, &open, sizeof open, kSession, kSession)) return false;
    const struct __attribute__((packed)) {uint16_t flags, mode, port, port2; uint32_t topology; uint16_t channels, bits; uint32_t rate; uint8_t map[8];}
        device = {0, 1, kPort, 0xffff, 0x10312,   // playback, no processing (Linux v6.6 q6adm.h)
                  (uint16_t)pipa_sound_line.channels, 16, kRate, {1, 2}};
    Answer a;
    if (!command("device open", kAdm, 0x10326, &device, sizeof device, kPort, kPort, 0x10329, &a) || a.word[0]) {
        IOLog("PipaSound: device status %x\n", a.word[0]);
        return false;
    }
    gCopp = (uint16_t)a.word[1];
    const struct __attribute__((packed)) {uint32_t matrix, sessions; uint16_t session, devices, device, pad;} route = {0, 1, 1, 1, gCopp, 0};
    if (!command("route", kAdm, 0x10325, &route, sizeof route, 0, 0)) return false;
    const struct __attribute__((packed)) {uint32_t bytes; uint16_t channels, bits; uint32_t rate; uint16_t is_signed, zero; uint8_t map[8];}
        format = {20, kChannels, 16, kRate, 1, 0, {1, 2}};
    const uint32_t now[3] = {0, 0, 0};
    return command("stream format", kAsm, 0x10d98, &format, sizeof format, kSession, kSession) &&
           command("stream run", kAsm, 0x10daa, now, sizeof now, kSession, kSession);
}
void closeStream() {
    (void)command("stream pause", kAsm, 0x10bd3, nullptr, 0, kSession, kSession);
    (void)command("stream flush", kAsm, 0x10bce, nullptr, 0, kSession, kSession);
    (void)command("stream close", kAsm, 0x10bcd, nullptr, 0, kSession, kSession);
    if (gCopp != 0xffff) (void)command("device close", kAdm, 0x10327, nullptr, 0, kPort, gCopp);
    gCopp = 0xffff;
}

// ---- the timeline ----
uint64_t framesNow() {
    const uint64_t now = mach_absolute_time(), anchor = gCtl->out_anchor_host;
    return now > anchor ? (uint64_t)(((__uint128_t)(now - anchor) << 32) / gCtl->ticks_per_frame_q32) : 0;
}
bool setupShared() {
    const IOOptionBits shared = static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryKernelUserShared);
    gControl = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, 16384, 16384);
    gOut = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, kRing * kChannels * 2, 16384);
    gIn = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, kRing * SHENG_AUDIO_IN_CHANNELS * 2, 16384);
    if (!gControl || !gOut || !gIn) return false;
    gCtl = static_cast<ShengAudioControl *>(gControl->getBytesNoCopy());
    gRing = static_cast<int16_t *>(gOut->getBytesNoCopy());
    memset(gCtl, 0, 16384);
    memset(gRing, 0, kRing * kChannels * 2);
    memset(gIn->getBytesNoCopy(), 0, kRing * SHENG_AUDIO_IN_CHANNELS * 2);
    mach_timebase_info_data_t tb;
    clock_timebase_info(&tb);
    gCtl->rate = kRate; gCtl->out_channels = kChannels; gCtl->in_channels = SHENG_AUDIO_IN_CHANNELS;
    gCtl->period_frames = kPeriod; gCtl->ring_frames = kRing; gCtl->lead_frames = kLead;
    gCtl->ticks_per_frame_q32 = (uint64_t)(((__uint128_t)1000000000ULL * tb.denom << 32) / ((uint64_t)kRate * tb.numer));
    gCtl->out_anchor_host = gCtl->in_anchor_host = mach_absolute_time();
    gCtl->version = SHENG_AUDIO_VERSION;
    __atomic_store_n(&gCtl->magic, SHENG_AUDIO_MAGIC, __ATOMIC_RELEASE);
    return true;
}

// Sends period n of the timeline; the frames taken are cleared, so a frame the plug-in did not write in time plays as silence.
bool submit(uint64_t n) {
    const uint32_t slot = (uint32_t)(n % kSlots), at = (uint32_t)(n * kPeriod % kRing), head = kRing - at < kPeriod ? kRing - at : kPeriod;
    int16_t *to = reinterpret_cast<int16_t *>(gDsp + slot * kPeriodBytes), *from = gRing + at * kChannels;
    memcpy(to, from, head * kChannels * 2);
    memset(from, 0, head * kChannels * 2);
    if (head < kPeriod) {
        memcpy(to + head * kChannels, gRing, (kPeriod - head) * kChannels * 2);
        memset(gRing, 0, (kPeriod - head) * kChannels * 2);
    }
    int32_t peak = native_audio_service[7];
    for (uint32_t i = 0; i < kPeriod * kChannels; ++i) {const int32_t v = to[i] < 0 ? -to[i] : to[i]; if (v > peak) peak = v;}
    native_audio_service[7] = peak;
    __asm__ volatile("dsb sy" ::: "memory");
    const uint32_t write[8] = {(uint32_t)gDspPa + slot * kPeriodBytes, 1, gMapHandle, kPeriodBytes, (uint32_t)n, 0, 0, 0};
    if (send(kAsm, 0x10dab, write, sizeof write, kSession, kSession, (uint32_t)n)) return false;
    gInFlight++;
    return true;
}
void fill() {while (gInFlight < kInFlight && submit(gNext)) gNext++;}
// The DSP answers a buffer once it has queued it; the steady distance from the play position is taken after eight buffers, and a drift of
// three periods between the two clocks is corrected by moving the next period.
void finished(const Answer &a) {
    if (a.word[3]) IOLog("PipaSound: write status %x\n", a.word[3]);
    if (gInFlight) gInFlight--;
    if (!gRunning) return;
    gLastDone = nowMs();
    const uint64_t played = ++gDone - gFirst;
    gCtl->out_frames = played * kPeriod;
    const int64_t now = (int64_t)framesNow(), lead = (int64_t)(gNext * kPeriod) - now;
    if (played == 2 * kInFlight) {
        gBaseLead = lead;
        const int64_t want = lead + 2 * (int64_t)kPeriod;
        gCtl->lead_frames = (uint32_t)(want < (int64_t)kLead ? kLead : want > 24000 ? 24000 : want);
    } else if (played > 2 * kInFlight) {
        const int64_t drift = lead - gBaseLead;
        if (drift > 3 * (int64_t)kPeriod || drift < -3 * (int64_t)kPeriod) {
            gNext = (uint64_t)(now + gBaseLead + kPeriod / 2) / kPeriod;
            gCtl->out_late = gCtl->out_late + 1;
        }
    }
    fill();
}

bool startOutput() {
    if (!mapBuffer()) return false;
    gCopp = 0xffff;
    if (!startLine() || !openStream()) {closeStream(); stopLine(); return false;}
    memset(gRing, 0, kRing * kChannels * 2);
    gNext = gDone = gFirst = (framesNow() + kPeriod - 1) / kPeriod;
    gInFlight = 0;
    gRunning = true;
    gLastDone = nowMs();
    fill();
    __atomic_or_fetch(&gCtl->state, ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    IOLog("PipaSound: playing\n");
    pipa_audio_line(1);
    return true;
}
void stopOutput() {
    const uint64_t played = gDone - gFirst;
    gRunning = false;
    pipa_audio_line(0);   // before the clock stops
    closeStream();
    stopLine();
    gInFlight = 0;
    __atomic_and_fetch(&gCtl->state, ~ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    IOLog("PipaSound: stopped after %llu periods, %u resyncs, peak %d\n", played, gCtl->out_late, native_audio_service[7]);
}

void soundThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "pipa sound");
    PipaAprInfo info = {};
    for (unsigned i = 0; i < 600 && !info.up; ++i) {IOSleep(500); pipa_apr_info(&info);}
    if (!info.up) {IOLog("PipaSound: the DSP never opened its channel\n"); return;}
    // The services answer some time after the channel opens: ask the core service until it says ready (state 1).
    bool ready = false;
    for (unsigned i = 0; i < 60 && !ready; ++i) {
        Answer a;
        ready = command("state", kCore, 0x1290c, nullptr, 0, 0, 0, 0x1290d, &a) && a.word[0];
        if (!ready) IOSleep(500);
    }
    IOLog("PipaSound: DSP %s\n", ready ? "ready" : "not ready");
    if (!ready || !setupShared()) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    pipa_sound_static_init();
    if (OSMetaClass::postModLoad(handle)) return;
    __atomic_store_n(&gCtl->state, (uint32_t)ShengAudioOutputReady, __ATOMIC_RELEASE);
    __atomic_store_n(&gServing, 1u, __ATOMIC_RELEASE);
    sheng_audio_service_start();
    IOLog("PipaSound: service %d\n", native_audio_service[0]);
    // adsp=4: the speakers follow playback from boot, at -30 dB below full scale (the owner's approval of 2026-12-11; no
    // louder without a new one). A fault or a lost clock switches them off until the next boot or "amp on".
    uint32_t stage = 0;
    if (PE_parse_boot_argn("adsp", &stage, sizeof stage) && stage >= 4u) {
        const int setup = pipa_audio_amps("setup", 0), check = setup ? setup : pipa_audio_amps("check", 0), armed = setup ? setup : pipa_audio_amps("on", 240);
        if (check) IOLog("PipaSound: amplifier check %d\n", check);
        IOLog("PipaSound: speakers automatic at -30 dB: %d\n", armed);
    }
    uint64_t stopAsked = 0, retry = 0;
    for (;;) {
        const bool want = __atomic_load_n(&gWant, __ATOMIC_ACQUIRE) & ShengAudioOutputRunning;
        if (want) {
            stopAsked = 0;
            if (!gRunning && nowMs() >= retry && !startOutput()) retry = nowMs() + 5000;
        } else if (gRunning) {
            if (!stopAsked) stopAsked = nowMs();
            else if (nowMs() - stopAsked >= kKeepMs) {stopAsked = 0; stopOutput();}
        }
        // The DSP stopped taking buffers: start the path again.
        if (gRunning && nowMs() - gLastDone > 2000) {IOLog("PipaSound: the DSP stopped taking samples\n"); stopOutput(); retry = nowMs() + 2000;}
        if (gRunning) pipa_audio_line_poll(nowMs());
        Answer a;
        if (next(a, gRunning ? 100 : 1000) && a.opcode == kWriteDone) finished(a);
    }
}
}  // namespace

extern "C" IOBufferMemoryDescriptor *sheng_audio_memory(uint32_t type) {
    if (!__atomic_load_n(&gServing, __ATOMIC_ACQUIRE)) return nullptr;
    IOBufferMemoryDescriptor *m = type == ShengAudioMemoryControl ? gControl : type == ShengAudioMemoryOutput ? gOut :
                                  type == ShengAudioMemoryInput ? gIn : nullptr;
    if (m) m->retain();
    return m;
}
extern "C" int sheng_audio_request(uint32_t selector) {
    if (!__atomic_load_n(&gServing, __ATOMIC_ACQUIRE)) return -1;
    if (selector == ShengAudioStartOutput) __atomic_or_fetch(&gWant, (uint32_t)ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    else if (selector == ShengAudioStopOutput) __atomic_and_fetch(&gWant, ~(uint32_t)ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    else if (selector != ShengAudioStopInput) return -1;     // there is no capture path yet
    IOLockLock(gLock);
    IOLockWakeup(gLock, &gCount, false);
    IOLockUnlock(gLock);
    return 0;
}

extern "C" int pipa_sound_start(void) {
    static uint32_t started;
    if (__atomic_exchange_n(&started, 1u, __ATOMIC_ACQ_REL)) return 0;
    gLock = IOLockAlloc();
    if (!gLock) return -1;
    pipa_apr_listen(listener);
    thread_t thread;
    if (kernel_thread_start(soundThread, nullptr, &thread) != KERN_SUCCESS) return -1;
    thread_deallocate(thread);
    return 0;
}
