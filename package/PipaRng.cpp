// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8250 Hardware PRNG-EE (`qcom,prng-ee` @ 0x010d2000) driver for Xiaomi Pad 6 (pipa).
// Feeds real hardware entropy to PipaSwPac (`pipa_rng_read64` / `pipa_rng_read_bytes`) and publishes
// `PipaRng` IOKit telemetry.
//
// Boot argument (default ON — zero extra board.toml bytes required):
//   pipa-rng=<0|1>  0 = disabled; 1 = probe & health-test SM8250 PRNG-EE (default)
#include "PipaRng.h"
#include "RngBoard.h"

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOPlatformExpert.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

char native_rng_row[160];
volatile int native_rng_ready = 0;
volatile uint32_t native_rng_words = 0;
volatile int native_rng_error = 0;

namespace {

volatile uint32_t *gRngRegs = nullptr;

inline uint64_t readCntpct(void) {
    uint64_t v = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

int readHwWord(uint32_t *outWord) {
    if (!gRngRegs || !outWord) return -1;
    for (uint32_t i = 0; i < RNG_POLL_LIMIT; ++i) {
        if (gRngRegs[RNG_REG_STATUS / 4u] & RNG_STATUS_DATA_AVAIL) {
            *outWord = gRngRegs[RNG_REG_DATA_OUT / 4u];
            __atomic_fetch_add(&native_rng_words, 1u, __ATOMIC_RELAXED);
            return 0;
        }
        IODelay(1);
    }
    return -2;
}

void publishTelemetry(const char *note) {
    snprintf(native_rng_row, sizeof(native_rng_row),
             "RNG ready=%d words=%u err=%d %s",
             native_rng_ready, native_rng_words, native_rng_error, note ? note : "");
    IOService *root = IOService::getPlatform();
    if (!root) return;
    IOService *svc = OSTypeAlloc(IOService);
    if (!svc) return;
    if (svc->init()) {
        svc->setName("PipaRng");
        svc->setProperty("HardwareRngReady", native_rng_ready ? kOSBooleanTrue : kOSBooleanFalse);
        svc->setProperty("WordsGenerated", static_cast<unsigned long long>(native_rng_words), 32);
        svc->setProperty("Status", native_rng_row);
        if (svc->attach(root)) svc->registerService();
    }
    svc->release();
}

}  // namespace

extern "C" int pipa_rng_read_bytes(void *buf, size_t len) {
    if (!buf || len == 0 || !native_rng_ready || !gRngRegs) return -1;
    uint8_t *dst = static_cast<uint8_t *>(buf);
    size_t off = 0;
    while (off < len) {
        uint32_t w = 0;
        if (readHwWord(&w) != 0) return -2;
        size_t take = (len - off >= 4u) ? 4u : (len - off);
        memcpy(dst + off, &w, take);
        off += take;
    }
    return 0;
}

extern "C" uint64_t pipa_rng_read64(void) {
    uint32_t lo = 0, hi = 0;
    if (native_rng_ready && readHwWord(&lo) == 0 && readHwWord(&hi) == 0) {
        return rng_mix64(lo, hi, readCntpct());
    }
    return 0ULL;
}

extern "C" void pipa_rng_probe(void) {
    unsigned en = 0u;
    PE_parse_boot_argn("pipa-rng", &en, sizeof(en));
    if (!en) return;

    gRngRegs = reinterpret_cast<volatile uint32_t *>(ml_io_map(RNG_PRNG_EE_BASE, RNG_PRNG_EE_SIZE));
    if (!gRngRegs) {
        native_rng_error = -10;
        publishTelemetry("map-fail");
        return;
    }

    uint32_t sample[RNG_HEALTH_WORDS] = {};
    for (size_t i = 0; i < RNG_HEALTH_WORDS; ++i) {
        int rc = readHwWord(&sample[i]);
        if (rc != 0) {
            native_rng_error = rc;
            publishTelemetry("poll-timeout");
            return;
        }
    }
    if (!rng_words_healthy(sample, RNG_HEALTH_WORDS)) {
        native_rng_error = -11;
        publishTelemetry("health-fail");
        return;
    }

    native_rng_ready = 1;
    publishTelemetry("ok");
    IOLog("PipaRng: %s\n", native_rng_row);
}
