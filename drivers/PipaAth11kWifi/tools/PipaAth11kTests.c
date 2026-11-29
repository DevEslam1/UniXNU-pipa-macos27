// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for PipaAth11kWifi ABI constants and board-2.bin TLV parser (QCA-ATH11K-BOARD).
// Build & run: cc -std=c11 -Wall -Wextra -Werror -Idrivers/PipaAth11kWifi/include drivers/PipaAth11kWifi/tools/PipaAth11kTests.c -o /tmp/PipaAth11kTests && /tmp/PipaAth11kTests
#include "pipa_ath11k_abi.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

int main(void) {
    CHECK(PIPA_QCA6390_VENDOR_ID == 0x17cbu && PIPA_QCA6390_DEVICE_ID == 0x1101u);
    CHECK(PIPA_QCA6390_MHI_CH_TX == 20u && PIPA_QCA6390_MHI_CH_RX == 21u);
    CHECK(PIPA_QCA6390_RDDM_DUMP_SIZE == 0x420000u);

    // Construct a valid QCA-ATH11K-BOARD API2 TLV image with two entries and verify lookup.
    uint8_t buf[512];
    memset(buf, 0, sizeof buf);
    memcpy(buf, PIPA_QCA6390_BOARD_MAGIC, PIPA_QCA6390_BOARD_MAGIC_LEN);

    const char *bname = "bus=pci,vendor=17cb,device=1101,subsystem-vendor=17cb,subsystem-device=1101,qmi-chip-id=0,qmi-board-id=255";
    const uint8_t payload[8] = { 0x7f, 'E', 'L', 'F', 1, 1, 1, 0 };
    size_t name_len = strlen(bname);
    size_t name_pad = pipa_ath11k_align4(name_len);
    size_t data_pad = pipa_ath11k_align4(sizeof payload);
    size_t inner_len = 8u + name_pad + 8u + data_pad;

    uint8_t *p = buf + PIPA_QCA6390_BOARD_MAGIC_ALIGN;
    put_le32(p, PIPA_QCA6390_BD_IE_BOARD);
    put_le32(p + 4u, (uint32_t)inner_len);
    p += 8u;

    put_le32(p, PIPA_QCA6390_BD_IE_BOARD_NAME);
    put_le32(p + 4u, (uint32_t)name_len);
    memcpy(p + 8u, bname, name_len);
    p += 8u + name_pad;

    put_le32(p, PIPA_QCA6390_BD_IE_BOARD_DATA);
    put_le32(p + 4u, (uint32_t)sizeof payload);
    memcpy(p + 8u, payload, sizeof payload);
    p += 8u + data_pad;

    size_t total_len = (size_t)(p - buf);

    const uint8_t *found = NULL;
    size_t found_len = 0;
    CHECK(pipa_ath11k_find_board_ie(buf, total_len, bname, &found, &found_len) == 0);
    CHECK(found_len == sizeof payload && memcmp(found, payload, sizeof payload) == 0);
    CHECK(pipa_ath11k_find_board_ie(buf, total_len, "bus=pci,qmi-board-id=999", &found, &found_len) == -2);

    // Corrupt magic must return -EINVAL (-22).
    buf[0] = 'X';
    CHECK(pipa_ath11k_find_board_ie(buf, total_len, bname, &found, &found_len) == -22);

    puts("PASS: PipaAth11kWifi ABI constants & QCA-ATH11K-BOARD TLV lookup");
    return 0;
}
