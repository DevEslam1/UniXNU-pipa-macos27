// SPDX-License-Identifier: BSD-2-Clause-Patent
// Public interface for pipa's QCA6390 Bluetooth HS-UART / HCI H4 driver (PipaBluetooth.cpp).
#ifndef PIPA_BLUETOOTH_H
#define PIPA_BLUETOOTH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Boot-log status row and counters (consumed by BootRamoops.c or diagnostics).
extern char pipa_bt_row[128];
extern volatile uint32_t pipa_bt_stage_req;
extern volatile uint32_t pipa_bt_stage_done;
extern volatile uint32_t pipa_bt_soc_ver;
extern volatile uint32_t pipa_bt_rom_ver;
extern volatile uint32_t pipa_bt_baud;
extern volatile uint32_t pipa_bt_serial_ready;
extern volatile uint32_t pipa_bt_tx_bytes;
extern volatile uint32_t pipa_bt_rx_bytes;
extern volatile int pipa_bt_error;

// Weak-linked optional QCA6390 firmware payloads (staged from .cache/firmware/bt/ during build if enabled).
extern const uint8_t pipa_bt_rampatch_fw[] __attribute__((weak_import));
extern const uint32_t pipa_bt_rampatch_size __attribute__((weak_import));
extern const uint8_t pipa_bt_nvm_fw[] __attribute__((weak_import));
extern const uint32_t pipa_bt_nvm_size __attribute__((weak_import));

// Staged entry point invoked from LegacyDisplayProbe.cpp's late probe (boot arg: pipa-bt=<0..4>).
void pipa_bt_probe(void);

// Raw H4 HCI transport helpers callable once stage >= 3 is active.
int pipa_bt_h4_write(const uint8_t *data, size_t len);
int pipa_bt_h4_read(uint8_t *buf, size_t cap, unsigned timeout_ms);
int pipa_bt_reset_controller(void);
int pipa_bt_suspend(void);
int pipa_bt_resume(void);

#ifdef __cplusplus
}

#ifdef KERNEL
#include <IOKit/IOService.h>

// IOKit Bluetooth HCI H4 transport service published at stage 4 for IOBluetoothFamily integration.
class PipaBluetooth : public IOService {
    OSDeclareDefaultStructors(PipaBluetooth)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn sendHCICommand(const uint8_t *h4Packet, size_t len, uint8_t *replyBuf, size_t replyCap, size_t *replyLen);
    void publishTelemetry(void);
};
#endif
#endif

#endif
