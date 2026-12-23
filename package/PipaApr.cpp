// SPDX-License-Identifier: BSD-2-Clause-Patent
// APR transport and the shared sample buffer for pipa's audio DSP. The DSP opens the GLINK channel apr_audio_svc (stock devicetree:
// qcom,glink-channels "apr_audio_svc", intents 0x200 x 20). Packets go both ways whole, header included; kern.pipa_apr (PipaAprSysctl.c)
// lets root send one and read the answers, so the AFE/ADM/ASM sequence can be found without a kernel build for every step.
//
// Buffer: ASM takes a 32-bit address with the SMMU stream index in the upper word (stock: iommus 0x1801, index 1). macOS has
// nearly no memory below 4 GiB here (device-measured 2026-12-11), so the stream gets a translation of its own with only this buffer in it
// (AprWindow.h). That is done on request only, well after the boot's own SMMU users (Wi-Fi, Venus) are finished.
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <pexpert/pexpert.h>
#include <string.h>
#include <sys/errno.h>
#include "PipaAdsp.h"
#include "PipaApr.h"
#include "AprWindow.h"
#include "UsbHostBoard.h"

namespace {
constexpr uint64_t kAppsSmmu = 0x15000000, kAppsSmmuSize = 0xd0000;
constexpr uint16_t kAudioStream = 0x1801;
constexpr unsigned kRing = 64;
struct Packet {uint32_t length; uint8_t data[PIPA_APR_MAX];};

IOLock *gLock;
PipaAdspChannel *gChannel;
Packet *gRing;
unsigned gHead, gCount;
PipaAprInfo gInfo = {0, ENXIO, 0, 0, 0, 0, nullptr};
IOBufferMemoryDescriptor *gBuffer;
IOBufferMemoryDescriptor *gTables;
IOMemoryMap *gSmmuMap;
void (*gListener)(const uint8_t *, uint32_t);

uint32_t smmuRd(void *base, unsigned at) {return *reinterpret_cast<volatile uint32_t *>(static_cast<uint8_t *>(base) + at);}
void smmuWr(void *base, unsigned at, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(static_cast<uint8_t *>(base) + at) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

void channelState(void *, int up) {
    gInfo.up = up != 0;
    IOLog("PipaApr: channel %s\n", up ? "up" : "down");
}
void receive(void *, const uint8_t *data, uint32_t length) {
    IOLockLock(gLock);
    gInfo.received++;
    if (length > PIPA_APR_MAX) length = PIPA_APR_MAX;
    if (gCount == kRing) {gHead = (gHead + 1) % kRing; gCount--; gInfo.dropped++;}
    Packet &p = gRing[(gHead + gCount++) % kRing];
    p.length = length;
    memcpy(p.data, data, length);
    IOLockUnlock(gLock);
    void (*listener)(const uint8_t *, uint32_t) = __atomic_load_n(&gListener, __ATOMIC_ACQUIRE);
    if (listener) listener(data, length);
    if (length >= 20) {
        uint32_t w[7] = {};
        const uint32_t copyLen = length < sizeof w ? length : (uint32_t)sizeof w;
        memcpy(w, data, copyLen);
        // 0239/0231: track APR_BASIC_RSP_RESULT (0x110e8) for LPASS core HW vote (0x100f4) & devote (0x100f6).
        if (w[4] == 0x110e8u && copyLen >= 28u && (w[5] == 0x100f4u || w[5] == 0x100f6u)) {
            IOLog("PipaApr: LPASS core %s rsp status=%x\n",
                  w[5] == 0x100f4u ? "vote" : "devote", w[6]);
        } else if (gInfo.received <= 24) {
            IOLog("PipaApr: answer opcode %x from service %u, %u bytes\n", w[4], (w[1] >> 0) & 0xff, length);
        }
    }
}
}  // namespace

extern "C" void pipa_apr_start(void) {
    if (gLock) return;
    static const PipaAdspClient client = {channelState, receive};
    gRing = static_cast<Packet *>(IOMallocZeroData(sizeof(Packet) * kRing));
    gLock = IOLockAlloc();
    if (!gLock || !gRing) return;
    gChannel = pipa_adsp_channel("apr_audio_svc", 512, 20, 0, &client, nullptr);
    if (!gChannel) IOLog("PipaApr: no channel slot\n");
}

extern "C" int pipa_apr_packet(const void *packet, uint32_t length) {
    if (!gChannel || !gInfo.up) return ENXIO;
    if (length < 20 || length > PIPA_APR_MAX || (length & 3)) return EINVAL;
    const int rc = pipa_adsp_send(gChannel, packet, length);
    if (!rc) gInfo.sent++;
    return rc ? EAGAIN : 0;
}

extern "C" uint32_t pipa_apr_take(void *to, uint32_t room) {
    if (!gLock) return 0;
    uint32_t length = 0;
    IOLockLock(gLock);
    if (gCount) {
        const Packet &p = gRing[gHead];
        length = p.length < room ? p.length : room;
        memcpy(to, p.data, length);
        gHead = (gHead + 1) % kRing;
        gCount--;
    }
    IOLockUnlock(gLock);
    return length;
}

static IOBufferMemoryDescriptor *contiguous(uint32_t bytes, IOOptionBits cache) {
    IOBufferMemoryDescriptor *d = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous | cache, bytes, 0xffffff000ULL);
    if (d && d->prepare() != kIOReturnSuccess) {d->release(); d = nullptr;}
    return d;
}
static int mapLocked(void) {
    addr64_t length = 0;
    if (!gBuffer) {
        if (!(gBuffer = contiguous(PIPA_APR_BUFFER, kIOMapWriteCombineCache))) return ENOMEM;
        memset(gBuffer->getBytesNoCopy(), 0, PIPA_APR_BUFFER);
    }
    const uint64_t pa = gBuffer->getPhysicalSegment(0, &length);
    if (!pa || length < PIPA_APR_BUFFER) return ERANGE;
    if (!gTables && !(gTables = contiguous(APR_WINDOW_TABLES, 0))) return ENOMEM;
    const uint64_t tablesPa = gTables->getPhysicalSegment(0, &length);
    uint64_t *tables = static_cast<uint64_t *>(gTables->getBytesNoCopy());
    if (length < APR_WINDOW_TABLES || apr_window_fill(tables, tablesPa, pa, PIPA_APR_BUFFER)) return ERANGE;
    for (uintptr_t at = (uintptr_t)tables; at < (uintptr_t)tables + APR_WINDOW_TABLES; at += 64) __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    if (!gSmmuMap) {
        IODeviceMemory *memory = IODeviceMemory::withRange(kAppsSmmu, kAppsSmmuSize);
        gSmmuMap = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        if (memory) memory->release();
        if (!gSmmuMap) return ENOMEM;
    }
    void *base = reinterpret_cast<void *>(gSmmuMap->getVirtualAddress());
    const usbh_smmu_coherent_io io = {base, smmuRd, smmuWr, [](void *, unsigned us) {IODelay(us);}};
    const usbh_smmu_coherent_plan plan = usbh_smmu_configure_coherent(&io, kAudioStream, tablesPa);
    gInfo.smmu = plan.error;
    if (!plan.error) smmuWr(base, (plan.pages + plan.bank) * 4096u + USBH_SMMU_CB_MAIR0, APR_WINDOW_MAIR0);   // the DSP reads nothing before this returns
    IOLog("PipaApr: stream %x slot %u bank %u: %s\n", kAudioStream, plan.slot, plan.bank, plan.error ? plan.error : "translated");
    if (plan.error) return EIO;
    gInfo.buffer_pa = APR_WINDOW_BASE;
    return 0;
}
extern "C" int pipa_apr_map(void) {
    if (!gLock) return ENXIO;
    IOLockLock(gLock);
    if (gInfo.buffer_error) gInfo.buffer_error = (uint32_t)mapLocked();
    const int rc = (int)gInfo.buffer_error;
    IOLockUnlock(gLock);
    return rc;
}

extern "C" int pipa_apr_tone(uint32_t hz, uint32_t peak, uint32_t channels) {
    // One quarter of a sine, 0 to 90 degrees in 16 steps, times 1024.
    static const uint16_t quarter[17] = {0, 100, 200, 297, 392, 483, 569, 650, 724, 792, 851, 903, 946, 980, 1004, 1019, 1024};
    if (!gBuffer || gInfo.buffer_error) return ENXIO;
    if (peak > 1024 || channels < 1 || channels > 8 || hz > 8000) return EINVAL;
    int16_t *out = static_cast<int16_t *>(gBuffer->getBytesNoCopy());
    const uint32_t frames = PIPA_APR_BUFFER / 2 / channels;
    for (uint32_t i = 0; i < frames; ++i) {
        const uint32_t phase = (uint32_t)(((uint64_t)i * hz * 65536u / 48000u) & 0xffffu);       // 65536 per turn
        const uint32_t half = phase & 0x7fffu, x = half < 0x4000u ? half : 0x8000u - half, k = x >> 10, f = x & 1023u;
        const uint32_t v = k >= 16 ? 1024u : quarter[k] + (((uint32_t)quarter[k + 1] - quarter[k]) * f >> 10);
        const int32_t s = (int32_t)(v * peak >> 10);
        for (uint32_t c = 0; c < channels; ++c) out[i * channels + c] = (int16_t)(phase & 0x8000u ? -s : s);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

extern "C" void pipa_apr_info(PipaAprInfo *info) {*info = gInfo;}
extern "C" void *pipa_apr_buffer(void) {return gBuffer && !gInfo.buffer_error ? gBuffer->getBytesNoCopy() : nullptr;}
extern "C" void pipa_apr_listen(void (*listener)(const uint8_t *, uint32_t)) {__atomic_store_n(&gListener, listener, __ATOMIC_RELEASE);}
