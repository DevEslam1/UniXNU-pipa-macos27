// SPDX-License-Identifier: BSD-2-Clause-Patent
// Full-duplex audio through pipa's SM8250 audio DSP (ADSP/APR) for macOS CoreAudio HAL (hal/PipaAudioPlugIn.c):
//   - Playback (RX): shared out ring -> ASM session 1 (48 kHz stereo 16-bit LPCM) -> ADM RX COPP -> AFE port 0x9020
//     (tertiary TDM to quad AW88261 smart amplifiers).
//   - Capture  (TX): WCD9380 over SoundWire TX (swr2) -> AFE port 0xB037 (TX_CODEC_DMA_TX_3) -> ADM TX COPP ->
//     ASM session 2 (48 kHz mono 16-bit LPCM) -> shared in ring.
//
// Ring, timeline, drift handling, ABI v2 control page, and fault reporting match UniXNU-sheng (https://unixnu.com/porting/audio);
// DSP framing uses Qualcomm SM8250 APR (AFE/ADM/ASM) rather than SM8550 GPR/AudioReach.
//
// Boot arguments:
//   adsp=2  starts ADSP + APR only
//   adsp=3  also starts this full-duplex audio service (amps stay silent until armed)
//   adsp=4  also arms AW88261 speakers automatically at -12 dB (kAmpSafeCapSteps)
//   audio=4 direct boot microphone capture test ([mic] / [mic capture] peak & completed periods)
//   audio=12 full runtime playback + capture (equivalent to adsp=4 + capture ready)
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
#include "AudioBoard.h"
#include "PipaApr.h"
#include "PipaAudio.h"
#include "PipaWcd9380.h"
#include "AprWindow.h"
#include "PipaSound.h"
#include "ShengAudioAbi.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void pipa_sound_static_init(void) __asm__("__GLOBAL__sub_I_PipaSoundService.cpp");
void sheng_audio_service_start(void);
extern volatile int32_t native_audio_service[8];
// Line settings: see PipaSound.h. Sync mode 1, not inverted (AudioBoard.h): with mode 0 two of the four
// AW88261 amplifiers lost the clock in silence and none switched (perf48).
PipaSoundLine pipa_sound_line = {1, 0, 1, 4, 0x3, 2};
}

// Weak bitwise fallback for __uint128_t division when Linux kernel toolchain omits compiler-rt builtins.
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
constexpr uint32_t kRate = SHENG_AUDIO_RATE;
constexpr uint32_t kOutChannels = SHENG_AUDIO_OUT_CHANNELS, kInChannels = SHENG_AUDIO_IN_CHANNELS;
constexpr uint32_t kPeriod = SHENG_AUDIO_PERIOD_FRAMES, kRing = SHENG_AUDIO_RING_FRAMES;
constexpr uint32_t kOutPeriodBytes = kPeriod * kOutChannels * 2u;  // 1920 B (10 ms @ 48 kHz stereo 16-bit)
constexpr uint32_t kInPeriodBytes  = kPeriod * kInChannels * 2u;   //  960 B (10 ms @ 48 kHz mono 16-bit)
constexpr uint32_t kSlots = 8u, kInFlight = 4u;
constexpr uint32_t kTxBufOffset = 32768u;  // Upper 32 KiB of the 64 KiB mapped APR SMMU buffer (8 * 960 = 7680 B <= 32768 B)
// UniXNU-sheng PR #273: mono S16 capture slots must start on 64-byte Hexagon cache lines (2 ms = 192 B, 10 ms = 960 B).
static_assert((kTxBufOffset % 64u) == 0u && (kInPeriodBytes % 64u) == 0u,
              "Microphone capture slots must align to 64-byte Hexagon cache lines");
constexpr uint32_t kLead = 30u * kPeriod, kKeepMs = 5000u;
[[maybe_unused]] constexpr uint32_t kAmpSafeCapSteps = 96u; // -12.0 dB (matches AudioBoard.h AW_VOL_SAFE_CAP_STEPS)
constexpr uint32_t kMaxClockRecoveries = 3u;

// SM8250 QDSP6 APR service IDs, ports, sessions, and opcodes (verified against Linux mainline q6afe.c / q6asm.c / q6adm.c).
constexpr uint8_t  kCore = 3, kAfe = 4, kAsm = 7, kAdm = 8;
constexpr uint16_t kRxPort = 0x9020;       // AFE_PORT_ID_TERTIARY_TDM_RX_0 (quad AW88261)
constexpr uint16_t kTxIvPort = 0x9021;     // AFE_PORT_ID_TERTIARY_TDM_TX_0 (0236: 8-ch IV2CH feedback)
constexpr uint16_t kTxPort = 0xB037;       // AFE_PORT_ID_TX_CODEC_DMA_TX_3 (WCD9380 SoundWire TX)
constexpr uint16_t kRxSession = (1u << 8) | 1u;
constexpr uint16_t kTxSession = (2u << 8) | 1u;
constexpr uint32_t kBasicResult = 0x110e8;
constexpr uint32_t kWriteDone   = 0x10d99; // ASM_DATA_EVENT_WRITE_DONE_V2
constexpr uint32_t kReadDone    = 0x10d9a; // ASM_DATA_EVENT_READ_DONE_V2
constexpr unsigned kAnswers = 48;

struct Answer {uint32_t opcode, token, length; uint32_t word[8];};
IOLock *gLock;
Answer gAnswers[kAnswers];
unsigned gHead, gCount;
uint32_t gWant, gServing, gToken;

IOBufferMemoryDescriptor *gControl, *gOut, *gIn;
ShengAudioControl *gCtl;
int16_t *gOutRing, *gInRing;
uint8_t *gDsp;             // DSP's 64 KiB write-combined buffer ([0..32767] RX, [32768..65535] TX)
uint64_t gDspPa;
uint32_t gRxMapHandle, gTxMapHandle;
uint16_t gRxCopp = 0xffff, gTxCopp = 0xffff;
bool gRxMapped, gTxMapped;

// Playback (RX) state
bool gOutRunning;
uint64_t gOutNext, gOutDone, gOutFirst;
uint32_t gOutInFlight;
int64_t  gBaseLead;
uint64_t gOutLastDone;
uint32_t gOutClockRecoveries;

// IV2CH feedback (TERTIARY_TDM_TX_0, patch 0236) state
bool gIvFeedbackEnabled;
bool gIvFeedbackRunning;
bool gAllowFullScale;

// Capture (TX) state
bool gInRunning;
uint64_t gInSeq, gInDone, gInWritten;
uint32_t gInInFlight;
int32_t  gInPeak, gInWinPeak, gInWinMin, gInWinMax;
uint64_t gInLastDone;

uint64_t nowMs() {uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns / 1000000;}

void recordFault(uint32_t stage, uint32_t phase, uint32_t io, uint32_t dspStatus) {
    if (!gCtl) return;
    ShengAudioFault *f = reinterpret_cast<ShengAudioFault *>(reinterpret_cast<uint8_t *>(gCtl) + SHENG_AUDIO_FAULT_OFFSET);
    if (__atomic_load_n(&f->magic, __ATOMIC_ACQUIRE) == SHENG_AUDIO_FAULT_MAGIC) return;
    memset(f, 0, sizeof *f);
    f->stage = stage;
    f->amp = 0xffffffffu;
    f->phase = phase;
    f->io = io;
    f->dsp_status = dspStatus;
    f->done_periods = (uint32_t)gOutDone;
    f->in_flight = gOutInFlight;
    PipaAprInfo info = {};
    pipa_apr_info(&info);
    f->dsp_up = info.up;
    __atomic_store_n(&f->magic, SHENG_AUDIO_FAULT_MAGIC, __ATOMIC_RELEASE);
}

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

void outFinished(const Answer &a);
void inFinished(const Answer &a);

bool command(const char *what, uint8_t service, uint32_t opcode, const void *payload, uint32_t length, uint16_t source, uint16_t target,
             uint32_t reply = 0, Answer *out = nullptr) {
    const uint32_t token = ++gToken << 8;
    const int rc = send(service, opcode, payload, length, source, target, token);
    if (rc) {IOLog("PipaSound: %s not sent (%d)\n", what, rc); return false;}
    const uint64_t end = nowMs() + 1000;
    Answer a;
    while (nowMs() < end) {
        if (!next(a, 100)) continue;
        if (a.opcode == kWriteDone) {outFinished(a); continue;}
        if (a.opcode == kReadDone)  {inFinished(a);  continue;}
        if (reply && a.opcode == reply) {if (out) *out = a; return true;}
        if (a.opcode == kBasicResult && a.word[0] == opcode) {
            // 0239 (q6afe): DSP answers AFE_CMD_REMOTE_LPASS_CORE_HW_VOTE_REQUEST (0x100f4)
            // with an APR basic response carrying the request opcode while caller waits for 0x100f5.
            if (opcode == 0x100f4u && reply == 0x100f5u) {
                if (out) {a.opcode = reply; *out = a;}
                if (a.word[1]) {IOLog("PipaSound: %s refused, status %x\n", what, a.word[1]); return false;}
                return true;
            }
            if (!a.word[1] && !reply) return true;
            if (a.word[1]) {IOLog("PipaSound: %s refused, status %x\n", what, a.word[1]); return false;}
        }
    }
    IOLog("PipaSound: %s had no answer\n", what);
    return false;
}

// ---- AFE port helpers ----
bool portParameter(uint16_t port, const char *what, uint32_t module, uint32_t parameter, const void *data, uint16_t size) {
    struct __attribute__((packed)) {uint16_t port, bytes; uint32_t low, high, handle, module, parameter; uint16_t size, zero; uint8_t data[64];} p =
        {port, (uint16_t)(12 + size), 0, 0, 0, module, parameter, size, 0, {}};
    memcpy(p.data, data, size);
    return command(what, kAfe, 0x100ef, &p, 28u + size, 0, 0);
}
bool afeClock(const char *what, uint32_t clkId, uint32_t hz) {
    struct __attribute__((packed)) {
        uint32_t bytes, low, high, handle, module, parameter; uint16_t size, zero;
        uint32_t version, id, hz; uint16_t attribute, root; uint32_t enable;
    } p = {12 + 20, 0, 0, 0, 0x1028f, 0x10290, 20, 0, 1, clkId, hz, 1, 0, hz ? 1u : 0u};
    return command(what, kAfe, 0x100f3, &p, sizeof p, 0, 0);
}
bool rxClock(uint32_t hz) {
    return afeClock(hz ? "rx clock on" : "rx clock off", 0x204u, hz);
}
// SM8250 QDSP6 AFE remote LPASS core HW power votes (q6afe.c: 0x100f4 -> rsp 0x100f5 / basic rsp 0x100f4; 0239).
uint32_t gLpassMacroHandle;
uint32_t gLpassDcodecHandle;
bool voteLpassHw(const char *what, uint32_t hwBlockId, const char *clientName, uint32_t *outHandle) {
    struct __attribute__((packed)) {uint32_t hw_block_id; char client_name[8];} p = {hwBlockId, {}};
    for (unsigned i = 0; i < 7 && clientName[i]; ++i) p.client_name[i] = clientName[i];
    Answer a = {};
    const bool ok = command(what, kAfe, 0x100f4u, &p, sizeof p, 0, 0, 0x100f5u, &a);
    if (ok && outHandle && a.length >= 4u) *outHandle = a.word[0];
    return ok;
}
// 0231 (q6afe): send AFE_CMD_REMOTE_LPASS_CORE_HW_DEVOTE_REQUEST (0x100f6) synchronously.
__attribute__((unused)) bool devoteLpassHw(const char *what, uint32_t hwBlockId, uint32_t clientHandle) {
    struct __attribute__((packed)) {uint32_t hw_block_id; uint32_t client_handle;} p = {hwBlockId, clientHandle};
    return command(what, kAfe, 0x100f6u, &p, sizeof p, 0, 0);
}
void enableLpassCodecClocks() {
    // Q6AFE_LPASS_CORE_HW_MACRO_BLOCK (0x3) + Q6AFE_LPASS_CORE_HW_DCODEC_BLOCK (0x4).
    const bool macro = voteLpassHw("lpass macro vote", 0x3u, "LPASS_M", &gLpassMacroHandle);
    const bool dcodec = voteLpassHw("lpass dcodec vote", 0x4u, "LPASS_D", &gLpassDcodecHandle);
    // SM8250 LPASS macro core clocks (q6afe.h): VA (0x30b/0x310), TX (0x30c/0x30d), RX (0x30e/0x30f) @ 19.2 MHz.
    const bool vaClk  = afeClock("va core mclk",    0x30bu, 19200000u);
    const bool va2Clk = afeClock("va core 2x mclk", 0x310u, 19200000u);
    const bool txClk  = afeClock("tx core mclk",    0x30cu, 19200000u);
    const bool txNpl  = afeClock("tx core npl",     0x30du, 19200000u);
    (void)afeClock("rx core mclk", 0x30eu, 19200000u);
    (void)afeClock("rx core npl",  0x30fu, 19200000u);
    IOLog("PipaSound: LPASS codec votes macro=%d(h=%x) dcodec=%d(h=%x) va=%d/%d tx=%d/%d\n",
          macro ? 1 : 0, gLpassMacroHandle, dcodec ? 1 : 0, gLpassDcodecHandle,
          vaClk ? 1 : 0, va2Clk ? 1 : 0, txClk ? 1 : 0, txNpl ? 1 : 0);
}

bool startRxLine() {
    const PipaSoundLine &l = pipa_sound_line;
    struct __attribute__((packed)) {
        uint32_t version, channels, rate, bits; uint16_t format, mode, source, slots, output, invert, delay, width; uint32_t mask;
    } tdm = {1, l.channels, kRate, 16, 0, l.sync_mode, 1, l.slots, 0, l.invert, l.delay, 32, l.mask};
    struct __attribute__((packed)) {uint32_t version; uint16_t channels, bits; uint32_t align; uint16_t offset[8];} map = {1, (uint16_t)l.channels, 16, 0, {}};
    for (unsigned i = 0; i < 8; ++i) map.offset[i] = i < l.channels ? (uint16_t)(4 * i) : 0xffff;
    const uint16_t port[2] = {kRxPort, 0};
    return rxClock(kRate * 32u * l.slots) &&
           portParameter(kRxPort, "rx line format", 0x1020c, 0x1029d, &tdm, sizeof tdm) &&
           portParameter(kRxPort, "rx slot map", 0x1028a, 0x10297, &map, sizeof map) &&
           command("rx line start", kAfe, 0x100e5, port, 4, 0, 0);
}
void stopRxLine() {
    const uint16_t port[2] = {kRxPort, 0};
    (void)command("rx line stop", kAfe, 0x100e6, port, 4, 0, 0);
    (void)rxClock(0);
}

// 0236: AFE_PORT_ID_TERTIARY_TDM_TX_0 (0x9021) 8-ch S16_LE speaker IV2CH feedback capture.
// Uses sync_mode=1, sync_src=1, data_out=0, invert_sync=0, data_delay=1, slot_mask=0xff.
bool startIvFeedbackLine() {
    if (!gIvFeedbackEnabled || gIvFeedbackRunning) return gIvFeedbackRunning;
    struct __attribute__((packed)) {
        uint32_t version, channels, rate, bits;
        uint16_t format, mode, source, slots, output, invert, delay, width;
        uint32_t mask;
    } tdm = {1u, 8u, kRate, 16u, 0u, 1u, 1u, 8u, 0u, 0u, 1u, 32u, 0xffu};
    struct __attribute__((packed)) {
        uint32_t version; uint16_t channels, bits; uint32_t align; uint16_t offset[8];
    } map = {1u, 8u, 16u, 0u, {}};
    for (unsigned i = 0; i < 8u; ++i) map.offset[i] = static_cast<uint16_t>(2u * i);
    const uint16_t port[2] = {kTxIvPort, 0};
    const bool ok = portParameter(kTxIvPort, "iv tx line format", 0x1020c, 0x1029d, &tdm, sizeof tdm) &&
                    portParameter(kTxIvPort, "iv tx slot map", 0x1028a, 0x10297, &map, sizeof map) &&
                    command("iv tx line start", kAfe, 0x100e5, port, 4, 0, 0);
    gIvFeedbackRunning = ok;
    (void)pipa_audio_set_iv2ch_active(ok ? 1 : 0);
    IOLog("PipaSound: IV2CH TERT_TDM_TX_0 (0x9021) 8-ch start=%d\n", ok ? 1 : 0);
    return ok;
}
void stopIvFeedbackLine() {
    if (!gIvFeedbackRunning) return;
    const uint16_t port[2] = {kTxIvPort, 0};
    (void)command("iv tx line stop", kAfe, 0x100e6, port, 4, 0, 0);
    gIvFeedbackRunning = false;
    (void)pipa_audio_set_iv2ch_active(0);
}

// WCD9380 TX capture over AFE_PORT_ID_TX_CODEC_DMA_TX_3 (0xB037), 48 kHz mono 16-bit LPCM.
bool startTxLine() {
    struct __attribute__((packed)) {
        uint32_t minor_version, sample_rate; uint16_t bit_width, data_format, num_channels, active_channels_mask;
    } dma = {1u, kRate, 16u, 0u, (uint16_t)kInChannels, 1u};
    const uint16_t port[2] = {kTxPort, 0};
    return portParameter(kTxPort, "tx cdc_dma cfg", 0x1020c, 0x102b8, &dma, sizeof dma) &&
           command("tx line start", kAfe, 0x100e5, port, 4, 0, 0);
}
void stopTxLine() {
    const uint16_t port[2] = {kTxPort, 0};
    (void)command("tx line stop", kAfe, 0x100e6, port, 4, 0, 0);
}

// ---- Shared APR SMMU buffer mapping (RX session 1 & TX session 2) ----
bool ensureAprBuffer() {
    if (gDsp) return true;
    if (pipa_apr_map()) return false;
    PipaAprInfo info = {};
    pipa_apr_info(&info);
    gDspPa = info.buffer_pa;
    gDsp = static_cast<uint8_t *>(pipa_apr_buffer());
    return gDsp != nullptr;
}
bool mapRxBuffer() {
    if (gRxMapped) return true;
    if (!ensureAprBuffer()) return false;
    const struct __attribute__((packed)) {uint16_t pool, regions; uint32_t flags, low, high, bytes;} p =
        {3, 1, 0, (uint32_t)gDspPa, 1, 32768u};
    Answer a;
    if (!command("rx buffer map", kAsm, 0x10d92, &p, sizeof p, kRxSession, 0, 0x10d93, &a) || !a.word[0]) return false;
    gRxMapHandle = a.word[0];
    return gRxMapped = true;
}
bool mapTxBuffer() {
    if (gTxMapped) return true;
    if (!ensureAprBuffer()) return false;
    const struct __attribute__((packed)) {uint16_t pool, regions; uint32_t flags, low, high, bytes;} p =
        {3, 1, 0, (uint32_t)gDspPa + kTxBufOffset, 1, 32768u};
    Answer a;
    if (!command("tx buffer map", kAsm, 0x10d92, &p, sizeof p, kTxSession, 0, 0x10d93, &a) || !a.word[0]) return false;
    gTxMapHandle = a.word[0];
    return gTxMapped = true;
}

// ---- Playback (RX) ASM + ADM ----
bool openRxStream() {
    const struct __attribute__((packed)) {uint32_t flags; uint16_t sink, bits; uint32_t topology, format;} open =
        {0, 0, 16, 0x10c68, 0x10da5};
    if (!command("rx stream open", kAsm, 0x10db3, &open, sizeof open, kRxSession, kRxSession)) return false;
    const struct __attribute__((packed)) {uint16_t flags, mode, port, port2; uint32_t topology; uint16_t channels, bits; uint32_t rate; uint8_t map[8];}
        device = {0, 1, kRxPort, 0xffff, 0x10312, (uint16_t)pipa_sound_line.channels, 16, kRate, {1, 2}};
    Answer a;
    if (!command("rx device open", kAdm, 0x10326, &device, sizeof device, kRxPort, kRxPort, 0x10329, &a) || a.word[0]) {
        IOLog("PipaSound: rx device status %x\n", a.word[0]);
        recordFault(2, 1, 0, a.word[0]);
        return false;
    }
    gRxCopp = (uint16_t)a.word[1];
    const struct __attribute__((packed)) {uint32_t matrix, sessions; uint16_t session, devices, device, pad;} route =
        {0, 1, 1, 1, gRxCopp, 0};
    if (!command("rx route", kAdm, 0x10325, &route, sizeof route, 0, 0)) return false;
    const struct __attribute__((packed)) {uint32_t bytes; uint16_t channels, bits; uint32_t rate; uint16_t is_signed, zero; uint8_t map[8];}
        format = {20, (uint16_t)kOutChannels, 16, kRate, 1, 0, {1, 2}};
    const uint32_t now[3] = {0, 0, 0};
    return command("rx stream format", kAsm, 0x10d98, &format, sizeof format, kRxSession, kRxSession) &&
           command("rx stream run", kAsm, 0x10daa, now, sizeof now, kRxSession, kRxSession);
}
void closeRxStream() {
    (void)command("rx stream pause", kAsm, 0x10bd3, nullptr, 0, kRxSession, kRxSession);
    (void)command("rx stream flush", kAsm, 0x10bce, nullptr, 0, kRxSession, kRxSession);
    (void)command("rx stream close", kAsm, 0x10bcd, nullptr, 0, kRxSession, kRxSession);
    if (gRxCopp != 0xffff) (void)command("rx device close", kAdm, 0x10327, nullptr, 0, kRxPort, gRxCopp);
    gRxCopp = 0xffff;
}

// ---- Capture (TX) ASM + ADM ----
bool openTxStream() {
    // ASM_STREAM_CMD_OPEN_READ_V3 (0x10db4): sync mode=0, src_endpoint=0, preproc_topo=NONE (0x10c68), enc_cfg=PCM_V2 (0x10da5), 16-bit.
    const struct __attribute__((packed)) {uint32_t flags, src_ep, topo, enc_cfg; uint16_t bits, pad;} open =
        {0u, 0u, 0x10c68u, 0x10da5u, 16u, 0u};
    if (!command("tx stream open", kAsm, 0x10db4, &open, sizeof open, kTxSession, kTxSession)) return false;

    // ADM_CMD_DEVICE_OPEN_V5 (0x10326) with mode=2 (TX), topology=NONE (0x10312), 48 kHz mono 16-bit.
    const struct __attribute__((packed)) {uint16_t flags, mode, port, port2; uint32_t topology; uint16_t channels, bits; uint32_t rate; uint8_t map[8];}
        device = {0, 2, kTxPort, 0xffff, 0x10312, (uint16_t)kInChannels, 16, kRate, {4}};
    Answer a;
    if (!command("tx device open", kAdm, 0x10326, &device, sizeof device, kTxPort, kTxPort, 0x10329, &a) || a.word[0]) {
        IOLog("PipaSound: tx device status %x\n", a.word[0]);
        return false;
    }
    gTxCopp = (uint16_t)a.word[1];
    // ADM_CMD_MATRIX_MAP_ROUTINGS_V5 (0x10325) with matrix_id=1 (AUDIO_TX), session_id=2.
    const struct __attribute__((packed)) {uint32_t matrix, sessions; uint16_t session, devices, device, pad;} route =
        {1, 1, 2, 1, gTxCopp, 0};
    if (!command("tx route", kAdm, 0x10325, &route, sizeof route, 0, 0)) return false;

    // ASM_STREAM_CMD_SET_ENCDEC_PARAM (0x10c10) + ASM_PARAM_ID_ENCDEC_ENC_CFG_BLK_V2 (0x10da3) for 48 kHz mono 16-bit signed PCM.
    const struct __attribute__((packed)) {
        uint32_t param_id, param_size, frames_per_buf, enc_cfg_blk_size;
        uint16_t channels, bits; uint32_t rate; uint16_t is_signed, pad; uint8_t map[8];
    } enc = {0x10da3u, 28u, 0u, 20u, (uint16_t)kInChannels, 16u, kRate, 1u, 0u, {4}};
    const uint32_t now[3] = {0, 0, 0};
    return command("tx enc format", kAsm, 0x10c10, &enc, sizeof enc, kTxSession, kTxSession) &&
           command("tx stream run", kAsm, 0x10daa, now, sizeof now, kTxSession, kTxSession);
}
void closeTxStream() {
    (void)command("tx stream pause", kAsm, 0x10bd3, nullptr, 0, kTxSession, kTxSession);
    (void)command("tx stream flush", kAsm, 0x10bce, nullptr, 0, kTxSession, kTxSession);
    (void)command("tx stream close", kAsm, 0x10bcd, nullptr, 0, kTxSession, kTxSession);
    if (gTxCopp != 0xffff) (void)command("tx device close", kAdm, 0x10327, nullptr, 0, kTxPort, gTxCopp);
    gTxCopp = 0xffff;
}

// ---- Timeline & shared control page (ABI v2) ----
uint64_t framesNow() {
    const uint64_t now = mach_absolute_time(), anchor = gCtl->out_anchor_host;
    return now > anchor ? (uint64_t)(((__uint128_t)(now - anchor) << 32) / gCtl->ticks_per_frame_q32) : 0;
}
bool setupShared() {
    const IOOptionBits shared = static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryKernelUserShared);
    gControl = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, 16384, 16384);
    gOut = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, kRing * kOutChannels * 2u, 16384);
    gIn = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task, shared, kRing * kInChannels * 2u, 16384);
    if (!gControl || !gOut || !gIn) return false;
    gCtl = static_cast<ShengAudioControl *>(gControl->getBytesNoCopy());
    gOutRing = static_cast<int16_t *>(gOut->getBytesNoCopy());
    gInRing = static_cast<int16_t *>(gIn->getBytesNoCopy());
    memset(gCtl, 0, 16384);
    memset(gOutRing, 0, kRing * kOutChannels * 2u);
    memset(gInRing, 0, kRing * kInChannels * 2u);
    mach_timebase_info_data_t tb;
    clock_timebase_info(&tb);
    gCtl->rate = kRate; gCtl->out_channels = kOutChannels; gCtl->in_channels = kInChannels;
    gCtl->period_frames = kPeriod; gCtl->ring_frames = kRing; gCtl->lead_frames = kLead;
    gCtl->effects_mode = 0u;
    gCtl->volume_gain_q24 = 1u << 24;
    gCtl->ticks_per_frame_q32 = (uint64_t)(((__uint128_t)1000000000ULL * tb.denom << 32) / ((uint64_t)kRate * tb.numer));
    gCtl->out_anchor_host = gCtl->in_anchor_host = mach_absolute_time();
    gCtl->version = SHENG_AUDIO_VERSION;
    __atomic_store_n(&gCtl->magic, SHENG_AUDIO_MAGIC, __ATOMIC_RELEASE);
    return true;
}

// ---- Playback period queue ----
bool submitOut(uint64_t n) {
    const uint32_t slot = (uint32_t)(n % kSlots), at = (uint32_t)(n * kPeriod % kRing);
    const uint32_t head = kRing - at < kPeriod ? kRing - at : kPeriod;
    int16_t *to = reinterpret_cast<int16_t *>(gDsp + slot * kOutPeriodBytes), *from = gOutRing + at * kOutChannels;
    memcpy(to, from, head * kOutChannels * 2u);
    memset(from, 0, head * kOutChannels * 2u);
    if (head < kPeriod) {
        memcpy(to + head * kOutChannels, gOutRing, (kPeriod - head) * kOutChannels * 2u);
        memset(gOutRing, 0, (kPeriod - head) * kOutChannels * 2u);
    }
    int32_t peak = native_audio_service[7];
    uint32_t zeroRun = 0, maxZeroRun = 0;
    for (uint32_t i = 0; i < kPeriod; ++i) {
        const int32_t l = to[i * 2u], r = to[i * 2u + 1u];
        const int32_t al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
        if (al > peak) peak = al;
        if (ar > peak) peak = ar;
        if (!l && !r) {if (++zeroRun > maxZeroRun) maxZeroRun = zeroRun;}
        else zeroRun = 0;
    }
    native_audio_service[7] = peak;
    if (maxZeroRun >= 64u && peak > 0 && n * kPeriod < __atomic_load_n(&gCtl->out_written, __ATOMIC_ACQUIRE))
        gCtl->out_holes = gCtl->out_holes + 1u;
    __asm__ volatile("dsb sy" ::: "memory");
    const uint32_t write[8] = {(uint32_t)gDspPa + slot * kOutPeriodBytes, 1, gRxMapHandle, kOutPeriodBytes, (uint32_t)n, 0, 0, 0};
    if (send(kAsm, 0x10dab, write, sizeof write, kRxSession, kRxSession, (uint32_t)n)) return false;
    gOutInFlight++;
    return true;
}
void fillOut() {while (gOutInFlight < kInFlight && submitOut(gOutNext)) gOutNext++;}

void outFinished(const Answer &a) {
    if (a.word[3]) {IOLog("PipaSound: write status %x\n", a.word[3]); recordFault(10, 0, 0, a.word[3]);}
    if (gOutInFlight) gOutInFlight--;
    if (!gOutRunning) return;
    gOutLastDone = nowMs();
    const uint64_t played = ++gOutDone - gOutFirst;
    gCtl->out_frames = played * kPeriod;
    const int64_t now = (int64_t)framesNow(), lead = (int64_t)(gOutNext * kPeriod) - now;
    if (played == 2 * kInFlight) {
        gBaseLead = lead;
        const int64_t want = lead + 2 * (int64_t)kPeriod;
        gCtl->lead_frames = (uint32_t)(want < (int64_t)kLead ? kLead : want > 24000 ? 24000 : want);
    } else if (played > 2 * kInFlight) {
        const int64_t drift = lead - gBaseLead;
        if (drift > 3 * (int64_t)kPeriod || drift < -3 * (int64_t)kPeriod) {
            gOutNext = (uint64_t)(now + gBaseLead + kPeriod / 2) / kPeriod;
            gCtl->out_late = gCtl->out_late + 1;
        }
    }
    fillOut();
}

// ---- Capture (TX) period queue ----
bool submitIn(uint64_t seq) {
    const uint32_t slot = (uint32_t)(seq % kSlots);
    const uint32_t addr = (uint32_t)gDspPa + kTxBufOffset + slot * kInPeriodBytes;
    // ASM_DATA_CMD_READ_V2 (0x10dac): { buf_addr_lsw, buf_addr_msw, mem_map_handle, buf_size, seq_id }
    const uint32_t read[5] = {addr, 1u, gTxMapHandle, kInPeriodBytes, (uint32_t)seq};
    if (send(kAsm, 0x10dac, read, sizeof read, kTxSession, kTxSession, (uint32_t)seq)) return false;
    gInInFlight++;
    return true;
}
void fillIn() {while (gInInFlight < kInFlight && submitIn(gInSeq)) gInSeq++;}

void inFinished(const Answer &a) {
    if (gInInFlight) gInInFlight--;
    if (!gInRunning) return;
    gInLastDone = nowMs();
    // ASM_DATA_EVENT_READ_DONE_V2: word[0]=status, word[1]=lsw, word[2]=msw, word[3]=mem_map_handle, word[4]=enc_frames_total_size, word[5]=offset
    if (a.word[0]) {IOLog("PipaSound: [mic] read status %x\n", a.word[0]); fillIn(); return;}
    const uint32_t slot = a.token % kSlots;
    const uint32_t bytes = (a.length >= 20u && a.word[4] && a.word[4] <= kInPeriodBytes) ? a.word[4] : kInPeriodBytes;
    const uint32_t offset = (a.length >= 24u && a.word[5] < kInPeriodBytes) ? a.word[5] : 0u;
    const uint32_t availBytes = offset < kInPeriodBytes ? (kInPeriodBytes - offset) : 0u;
    const uint32_t takeBytes = bytes < availBytes ? bytes : availBytes;
    const uint32_t frames = takeBytes / (kInChannels * 2u);
    __asm__ volatile("dsb sy" ::: "memory");
    const int16_t *src = reinterpret_cast<const int16_t *>(gDsp + kTxBufOffset + slot * kInPeriodBytes + offset);
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t s = src[i];
        const int32_t av = s < 0 ? -s : s;
        if (av > gInPeak) gInPeak = av;
        if (av > gInWinPeak) gInWinPeak = av;
        if (s < gInWinMin) gInWinMin = s;
        if (s > gInWinMax) gInWinMax = s;
        gInRing[(gInWritten + i) % kRing] = s;
    }
    gInWritten += frames;
    gInDone++;
    if (gInDone <= 1200u && (gInDone % 200u) == 0u) {
        IOLog("PipaSound: [mic] live periods=%llu winPeak=%d range=[%d..%d] maxPeak=%d\n",
              gInDone, gInWinPeak, gInWinMin, gInWinMax, gInPeak);
        gInWinPeak = 0; gInWinMin = 32767; gInWinMax = -32768;
    }
    __atomic_store_n(&gCtl->in_written, gInWritten, __ATOMIC_RELEASE);
    gCtl->in_frames = gInDone * kPeriod;
    fillIn();
}

bool startOutput() {
    if (!mapRxBuffer()) {recordFault(2, 0, 0, 1); return false;}
    gRxCopp = 0xffff;
    if (!startRxLine() || !openRxStream()) {closeRxStream(); stopRxLine(); return false;}
    memset(gOutRing, 0, kRing * kOutChannels * 2u);
    gOutNext = gOutDone = gOutFirst = (framesNow() + kPeriod - 1) / kPeriod;
    gOutInFlight = 0;
    gOutRunning = true;
    gOutLastDone = nowMs();
    fillOut();
    __atomic_or_fetch(&gCtl->state, ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    IOLog("PipaSound: [audio-io] playing (48 kHz stereo -> AW88261 TDM)\n");
    if (gIvFeedbackEnabled) (void)startIvFeedbackLine();
    if (pipa_audio_amps("check", 0) != 0) {
        // Recover quad AW88261 smart amps if they dropped out after sleep or ADSP reset.
        const uint32_t cap = aw_safe_cap_steps(gIvFeedbackRunning ? 1 : 0, gAllowFullScale ? 1 : 0);
        (void)pipa_audio_amps("setup", 0);
        (void)pipa_audio_amps("on", cap);
    }
    pipa_audio_line(1);
    return true;
}
void stopOutput() {
    const uint64_t played = gOutDone - gOutFirst;
    gOutRunning = false;
    pipa_audio_line(0);
    stopIvFeedbackLine();
    closeRxStream();
    stopRxLine();
    gOutInFlight = 0;
    __atomic_and_fetch(&gCtl->state, ~ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    IOLog("PipaSound: [audio-io] stopped after %llu periods, %u resyncs, %u holes, peak %d\n",
          played, gCtl->out_late, gCtl->out_holes, native_audio_service[7]);
}

bool startInput() {
    if (!mapTxBuffer()) return false;
    gTxCopp = 0xffff;
    (void)pipa_wcd9380_capture_set(1);
    if (!startTxLine() || !openTxStream()) {closeTxStream(); stopTxLine(); (void)pipa_wcd9380_capture_set(0); return false;}
    memset(gInRing, 0, kRing * kInChannels * 2u);
    gInSeq = 0;
    gInDone = 0;
    gInPeak = 0; gInWinPeak = 0; gInWinMin = 32767; gInWinMax = -32768;
    gInWritten = framesNow();
    __atomic_store_n(&gCtl->in_written, gInWritten, __ATOMIC_RELEASE);
    gInInFlight = 0;
    gInRunning = true;
    gInLastDone = nowMs();
    fillIn();
    __atomic_or_fetch(&gCtl->state, ShengAudioInputRunning, __ATOMIC_ACQ_REL);
    IOLog("PipaSound: [mic] capture started (48 kHz mono WCD9380 -> TX_CODEC_DMA_TX_3)\n");
    return true;
}
void stopInput() {
    gInRunning = false;
    closeTxStream();
    stopTxLine();
    (void)pipa_wcd9380_capture_set(0);
    gInInFlight = 0;
    __atomic_and_fetch(&gCtl->state, ~ShengAudioInputRunning, __ATOMIC_ACQ_REL);
    IOLog("PipaSound: [mic capture] stopped after %llu periods, peak=%d\n", gInDone, gInPeak);
}

void runDirectCaptureTest() {
    IOLog("PipaSound: [mic] direct boot capture test (audio=4)\n");
    if (!startInput()) {IOLog("PipaSound: [mic capture] start failed\n"); return;}
    const uint64_t end = nowMs() + 500u;
    while (nowMs() < end && gInDone < 20u) {
        Answer a;
        if (next(a, 50)) {
            if (a.opcode == kReadDone) inFinished(a);
            else if (a.opcode == kWriteDone) outFinished(a);
        }
    }
    IOLog("PipaSound: [mic capture] periods=%llu peak=%d\n", gInDone, gInPeak);
    stopInput();
}

void soundThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "pipa sound");
    PipaAprInfo info = {};
    for (unsigned i = 0; i < 600 && !info.up; ++i) {IOSleep(500); pipa_apr_info(&info);}
    if (!info.up) {IOLog("PipaSound: the DSP never opened its channel\n"); return;}
    bool ready = false;
    for (unsigned i = 0; i < 60 && !ready; ++i) {
        Answer a;
        ready = command("state", kCore, 0x1290c, nullptr, 0, 0, 0, 0x1290d, &a) && a.word[0];
        if (!ready) IOSleep(500);
    }
    IOLog("PipaSound: DSP %s\n", ready ? "ready" : "not ready");
    if (!ready || !setupShared()) return;
    // Vote LPASS macro/codec power & core clocks via APR AFE, then bring up WCD9380 over SoundWire.
    enableLpassCodecClocks();
    pipa_wcd9380_probe();
    const bool micReady = (pipa_wcd9380_stage_done >= 3u);
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    pipa_sound_static_init();
    if (OSMetaClass::postModLoad(handle)) return;
    __atomic_store_n(&gCtl->state, (uint32_t)(ShengAudioOutputReady | (micReady ? ShengAudioInputReady : 0u)), __ATOMIC_RELEASE);
    __atomic_store_n(&gServing, 1u, __ATOMIC_RELEASE);
    sheng_audio_service_start();
    IOLog("PipaSound: service %d (ABI v%u, %s)\n", native_audio_service[0], SHENG_AUDIO_VERSION,
          micReady ? "full-duplex" : "output-only, mic gated");

    uint32_t adspStage = 0, audioStage = 0, iv2chArg = 0, fullArg = 0;
    (void)PE_parse_boot_argn("adsp", &adspStage, sizeof adspStage);
    (void)PE_parse_boot_argn("audio", &audioStage, sizeof audioStage);
    (void)PE_parse_boot_argn("pipa-audio-iv2ch", &iv2chArg, sizeof iv2chArg);
    (void)PE_parse_boot_argn("pipa-audio-full", &fullArg, sizeof fullArg);
    gIvFeedbackEnabled = (iv2chArg != 0u);
    gAllowFullScale = (fullArg != 0u);

    // Verification hook matching https://unixnu.com/porting/audio Section 5: audio=4 runs direct capture self-test.
    if (audioStage == 4u) runDirectCaptureTest();

    // adsp=4 or audio>=12: arm AW88261 speakers. When pipa-audio-iv2ch=1, start IV2CH feedback
    // BEFORE computing the initial ceiling so the amp cap isn't stuck at -12.0 dB until first stream start.
    if (adspStage >= 4u || audioStage >= 12u) {
        if (gIvFeedbackEnabled) (void)startIvFeedbackLine();
        const uint32_t cap = aw_safe_cap_steps(gIvFeedbackRunning ? 1 : 0, gAllowFullScale ? 1 : 0);
        const int setup = pipa_audio_amps("setup", 0), check = setup ? setup : pipa_audio_amps("check", 0);
        const int armed = setup ? setup : pipa_audio_amps("on", cap);
        if (check) IOLog("PipaSound: amplifier check %d\n", check);
        IOLog("PipaSound: speakers automatic at %u steps (iv2ch_en=%d iv2ch_run=%d full=%d): %d\n",
              cap, gIvFeedbackEnabled ? 1 : 0, gIvFeedbackRunning ? 1 : 0, gAllowFullScale ? 1 : 0, armed);
    }

    uint64_t outStopAsked = 0, outRetry = 0, inStopAsked = 0, inRetry = 0;
    for (;;) {
        const uint32_t want = __atomic_load_n(&gWant, __ATOMIC_ACQUIRE);
        if (want & ShengAudioOutputRunning) {
            outStopAsked = 0;
            if (!gOutRunning && nowMs() >= outRetry && !startOutput()) outRetry = nowMs() + 5000;
        } else if (gOutRunning) {
            if (!outStopAsked) outStopAsked = nowMs();
            else if (nowMs() - outStopAsked >= kKeepMs) {outStopAsked = 0; gOutClockRecoveries = 0; stopOutput();}
        }

        if (want & ShengAudioInputRunning) {
            inStopAsked = 0;
            if (!gInRunning && nowMs() >= inRetry && !startInput()) inRetry = nowMs() + 5000;
        } else if (gInRunning) {
            if (!inStopAsked) inStopAsked = nowMs();
            else if (nowMs() - inStopAsked >= kKeepMs) {inStopAsked = 0; stopInput();}
        }

        if (gOutRunning && nowMs() - gOutLastDone > 2000) {
            IOLog("PipaSound: [audio-io] DSP stopped taking output samples (recovery %u/%u)\n",
                  gOutClockRecoveries + 1u, kMaxClockRecoveries);
            recordFault(12, 0, 0, 0);
            stopOutput();
            if (pipa_sound_line.sync_mode == 1u && gOutClockRecoveries < kMaxClockRecoveries) {
                ++gOutClockRecoveries;
                outRetry = nowMs() + 500u;
            } else {
                outRetry = nowMs() + 2000u;
            }
        }
        if (gInRunning && nowMs() - gInLastDone > 2000) {
            IOLog("PipaSound: [mic] DSP stopped delivering capture samples\n");
            stopInput();
            inRetry = nowMs() + 2000;
        }
        if (gOutRunning) pipa_audio_line_poll(nowMs());

        Answer a;
        if (next(a, (gOutRunning || gInRunning) ? 100 : 1000)) {
            if (a.opcode == kWriteDone) outFinished(a);
            else if (a.opcode == kReadDone) inFinished(a);
        }
    }
}
}  // namespace

extern "C" IOBufferMemoryDescriptor *sheng_audio_memory(uint32_t type) {
    if (!__atomic_load_n(&gServing, __ATOMIC_ACQUIRE)) return nullptr;
    IOBufferMemoryDescriptor *m = type == ShengAudioMemoryControl ? gControl :
                                  type == ShengAudioMemoryOutput  ? gOut :
                                  type == ShengAudioMemoryInput   ? gIn : nullptr;
    if (m) m->retain();
    return m;
}
extern "C" int sheng_audio_request(uint32_t selector) {
    if (!__atomic_load_n(&gServing, __ATOMIC_ACQUIRE)) return -1;
    if (selector == ShengAudioStartOutput)      __atomic_or_fetch(&gWant, (uint32_t)ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    else if (selector == ShengAudioStopOutput)  __atomic_and_fetch(&gWant, ~(uint32_t)ShengAudioOutputRunning, __ATOMIC_ACQ_REL);
    else if (selector == ShengAudioStartInput) {
        if (pipa_wcd9380_stage_done < 3u) return 0;
        __atomic_or_fetch(&gWant, (uint32_t)ShengAudioInputRunning, __ATOMIC_ACQ_REL);
    }
    else if (selector == ShengAudioStopInput)   __atomic_and_fetch(&gWant, ~(uint32_t)ShengAudioInputRunning, __ATOMIC_ACQ_REL);
    else return -1;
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