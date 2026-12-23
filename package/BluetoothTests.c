// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for BluetoothBoard.h (Xiaomi Pad 6 pipa, QCA6390 Bluetooth on QUP0 SE6 uart6).
// Build & run: cc -std=c11 -Wall -Wextra -Werror package/BluetoothTests.c -o /tmp/bt_tests && /tmp/bt_tests
#include "BluetoothBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(void) {
    // 1. Verify QUP0 SE6 (uart6) addresses, IRQ, SMMU SID, and GCC vote bits (sm8250.dtsi + gcc-sm8250.c).
    CHECK(BT_QUP_WRAPPER_BASE == 0x009c0000ULL);
    CHECK(BT_SE_BASE == 0x00998000ULL && BT_SE_SIZE == 0x4000ULL);
    CHECK(BT_SE_GIC_SPI == 607u && BT_SE_INTID == 639u);
    CHECK(BT_QUP_SMMU_SID == 0x5a3u);
    CHECK(BT_VOTE_ALL == ((1u << 6) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << 16)));
    CHECK(BT_HALT_S6 == 0x1772cu && BT_S6_RCG == 0x17730u);

    // 2. Verify TLMM NORTH tile addresses for UART6 pins (16..19), WLAN_EN (20), BT_EN (21), and SW_CTRL (124).
    CHECK(BT_TLMM_BASE + bt_tlmm_ctl(BT_GPIO_UART_CTS) == 0x0f910000ULL);
    CHECK(BT_TLMM_BASE + bt_tlmm_ctl(BT_GPIO_UART_RTS) == 0x0f911000ULL);
    CHECK(BT_TLMM_BASE + bt_tlmm_ctl(BT_GPIO_UART_TX)  == 0x0f912000ULL);
    CHECK(BT_TLMM_BASE + bt_tlmm_ctl(BT_GPIO_UART_RX)  == 0x0f913000ULL);
    CHECK(BT_TLMM_BASE + bt_tlmm_ctl(BT_GPIO_BT_EN)    == 0x0f915000ULL);
    CHECK(BT_TLMM_BASE + bt_tlmm_io(BT_GPIO_BT_EN)     == 0x0f915004ULL);
    CHECK(BT_TLMM_BASE + bt_tlmm_ctl(BT_GPIO_SW_CTRL)  == 0x0f97c000ULL);
    CHECK(bt_pin_cfg(BT_FUNC_QUP6, BT_DRIVE_2MA, BT_PULL_NONE, 0u) == (1u << 2));
    CHECK(bt_pin_cfg(BT_FUNC_GPIO, BT_DRIVE_16MA, BT_PULL_UP, 1u) == (3u | (7u << 6) | (1u << 9)));

    // 3. Verify GENI UART protocol extraction, all 12 verified s6 RCG entries (max 100 MHz), and baud clock selection.
    CHECK(bt_geni_proto(0x00000201u) == BT_GENI_PROTO_UART);
    CHECK(BT_S6_FREQ_COUNT == 12u && kBtS6FreqTable[BT_S6_FREQ_COUNT - 1u].freq_hz == 100000000ULL);
    uint64_t levels[BT_S6_FREQ_COUNT];
    for (unsigned i = 0; i < BT_S6_FREQ_COUNT; ++i) {
        const struct bt_rcg_freq *f = &kBtS6FreqTable[i];
        uint32_t cfg = bt_rcg_cfg(f->src_sel, f->pre_div, f->n);
        uint32_t mr  = bt_rcg_m_reg(f->m);
        uint32_t nr  = bt_rcg_n_reg(f->m, f->n);
        CHECK(bt_rcg_rate_hz(cfg, mr, nr) == f->freq_hz);
        levels[i] = f->freq_hz;
    }
    // Spot-check exact RCG2 register encodings for 7.3728 MHz (idx 0) and 48 MHz (idx 5).
    CHECK(bt_rcg_cfg(BT_SRC_GPLL0_EVEN, 1u, 15625u) == 0x2601u);
    CHECK(bt_rcg_m_reg(384u) == 0x0180u && bt_rcg_n_reg(384u, 15625u) == 0xC476u && bt_rcg_d_reg(15625u) == 0xC2F6u);
    CHECK(bt_rcg_cfg(BT_SRC_GPLL0_EVEN, 1u, 25u) == 0x2601u);
    CHECK(bt_rcg_m_reg(4u) == 0x0004u && bt_rcg_n_reg(4u, 25u) == 0xFFEAu && bt_rcg_d_reg(25u) == 0xFFE6u);

    struct bt_uart_clock_choice clk = {0};
    // 7.3728 MHz / (16 * 4) = 115200 exactly (0 bps error).
    CHECK(bt_choose_uart_clock(levels, BT_S6_FREQ_COUNT, BT_UART_OVERSAMPLING_V2, BT_INIT_BAUD, &clk) == 0);
    CHECK(clk.actual_baud == 115200u && clk.error_bps == 0u && clk.div == 4u && clk.sclk_hz == 7372800ULL && clk.level == 0u);
    // 48 MHz / (16 * 1) = 3000000 exactly (0 bps error; BT_OPER_BAUD).
    CHECK(BT_OPER_BAUD == 3000000u);
    CHECK(bt_choose_uart_clock(levels, BT_S6_FREQ_COUNT, BT_UART_OVERSAMPLING_V2, BT_OPER_BAUD, &clk) == 0);
    CHECK(clk.actual_baud == 3000000u && clk.error_bps == 0u && clk.div == 1u && clk.sclk_hz == 48000000ULL && clk.level == 5u);

    // 4. Verify H4 HCI command builders (HCI_Reset, EDL_PATCH_VER_REQ, QCA_SET_BAUDRATE).
    uint8_t pkt[32];
    CHECK(bt_build_hci_reset(pkt, sizeof pkt) == 4u);
    CHECK(pkt[0] == 0x01u && pkt[1] == 0x03u && pkt[2] == 0x0Cu && pkt[3] == 0x00u);

    CHECK(bt_build_qca_ver_req(pkt, sizeof pkt) == 5u);
    CHECK(pkt[0] == 0x01u && pkt[1] == 0x00u && pkt[2] == 0xFCu && pkt[3] == 0x01u && pkt[4] == 0x19u);

    CHECK(bt_build_qca_set_baud(pkt, sizeof pkt, BT_OPER_BAUD) == 5u);
    CHECK(pkt[0] == 0x01u && pkt[1] == 0x48u && pkt[2] == 0xFCu && pkt[3] == 0x01u && pkt[4] == BT_QCA_BAUD_3000000);
    CHECK(bt_build_qca_set_baud(pkt, sizeof pkt, 12345u) == 0u);

    // 5. Verify QCA6390 version reply parser across all formats:
    //    (a) 17-byte VSE (0x04 0xFF 0x0E 0x00 0x19 <12B>)
    const uint8_t ver_evt[17] = {
        0x04u, 0xFFu, 0x0Eu, 0x00u, 0x19u,
        0x08u, 0x00u, 0x00u, 0x00u, // product_id = 0x00000008
        0x00u, 0x00u,               // patch_ver = 0
        0x00u, 0x02u,               // rom_ver = 0x0200
        0x10u, 0x01u, 0x01u, 0x40u  // soc_id = 0x40010110 (QCA6390 Hastings)
    };
    struct bt_qca_version ver = {0};
    CHECK(bt_parse_qca_ver_evt(ver_evt, sizeof ver_evt, &ver) == 0);
    CHECK(ver.rom_ver == 0x0200u && ver.soc_id == 0x40010110u);
    CHECK(ver.soc_ver == 0x01100200u && ver.fw_rom_ver == 0x20u);

    //    (b) 20-byte Command Complete (0x04 0x0E 0x11 0x01 0x00 0xFC 0x00 0x19 <12B>)
    const uint8_t ver_cc20[20] = {
        0x04u, 0x0Eu, 0x11u, 0x01u, 0x00u, 0xFCu, 0x00u, 0x19u,
        0x10u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u,
        0x00u, 0x02u,
        0x10u, 0x01u, 0x01u, 0x40u
    };
    memset(&ver, 0, sizeof ver);
    CHECK(bt_parse_qca_ver_evt(ver_cc20, sizeof ver_cc20, &ver) == 0);
    CHECK(ver.product_id == 0x10u && ver.rom_ver == 0x0200u && ver.fw_rom_ver == 0x20u);

    // QCA6390 unified reply includes an extra byte before the version fields.
    uint8_t ver_cc21[21];
    memcpy(ver_cc21, ver_cc20, 8);
    ver_cc21[2] = 0x12u;
    ver_cc21[8] = 0x0Cu;
    memcpy(ver_cc21 + 9, ver_cc20 + 8, 12);
    CHECK(bt_parse_qca_ver_evt(ver_cc21, sizeof ver_cc21 - 1, &ver) != 0);
    CHECK(bt_parse_qca_ver_evt(ver_cc21, sizeof ver_cc21, &ver) == 0);
    CHECK(ver.product_id == 0x10u && ver.rom_ver == 0x0200u && ver.fw_rom_ver == 0x20u);

    //    (c) 19-byte Command Complete without sub-event byte (0x04 0x0E 0x10 0x01 0x00 0xFC 0x00 <12B>)
    const uint8_t ver_cc19[19] = {
        0x04u, 0x0Eu, 0x10u, 0x01u, 0x00u, 0xFCu, 0x00u,
        0x10u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u,
        0x00u, 0x02u,
        0x10u, 0x01u, 0x01u, 0x40u
    };
    memset(&ver, 0, sizeof ver);
    CHECK(bt_parse_qca_ver_evt(ver_cc19, sizeof ver_cc19, &ver) == 0);
    CHECK(ver.product_id == 0x10u && ver.fw_rom_ver == 0x20u);

    //    (d) Back-to-back 7-byte CC + 17-byte VSE (24 bytes) & 20-byte VSE with 3 extra trailing bytes
    uint8_t ver_stream[24] = {0x04u, 0x0Eu, 0x04u, 0x01u, 0x00u, 0xFCu, 0x00u};
    memcpy(ver_stream + 7, ver_evt, sizeof ver_evt);
    memset(&ver, 0, sizeof ver);
    CHECK(bt_parse_qca_ver_evt(ver_stream, sizeof ver_stream, &ver) == 0);
    CHECK(ver.soc_id == 0x40010110u && ver.fw_rom_ver == 0x20u);

    const uint8_t ver_vse20[20] = {
        0x04u, 0xFFu, 0x11u, 0x00u, 0x19u,
        0x10u, 0x00u, 0x00u, 0x00u,
        0x00u, 0x00u,
        0x00u, 0x02u,
        0x10u, 0x01u, 0x01u, 0x40u,
        0x00u, 0x00u, 0x00u
    };
    memset(&ver, 0, sizeof ver);
    CHECK(bt_parse_qca_ver_evt(ver_vse20, sizeof ver_vse20, &ver) == 0);
    CHECK(ver.fw_rom_ver == 0x20u);

    // Also check ROM v1.0 -> 0x0100 -> fw_rom_ver 0x10 -> htbtfw10.tlv / htnv10.bin.
    CHECK(bt_qca_fw_rom_ver(bt_qca_soc_ver(0x40010110u, 0x0100u)) == 0x10u);

    // 6. Verify QCA TLV header parsing (including download_mode=3 on actual pipa htbtfw20.tlv) & NVM IBS tag 27 patch.
    const uint8_t htbtfw20_hdr[32] = {
        0x01u, 0xD0u, 0xE0u, 0x02u, // type=1, len=0x02E0D0 = 188624 (+4 = 188628)
        0xB0u, 0xE0u, 0x02u, 0x00u,
        0x8Cu, 0xE0u, 0x02u, 0x00u,
        0x01u, 0x00u, 0x03u, 0x00u, // download_mode = 3 (SKIP_EVT_VSE_CC) at offset 14
        0x10u, 0x00u, 0x00u, 0x02u, 0xEDu, 0x27u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
    };
    struct bt_qca_tlv_info tlv = {0};
    CHECK(bt_parse_qca_tlv_header(htbtfw20_hdr, 188628u, &tlv) == 0);
    CHECK(tlv.type == BT_QCA_TLV_TYPE_PATCH && tlv.download_mode == BT_QCA_DL_SKIP_VSE_CC);
    CHECK(tlv.payload_len == 188624u && tlv.total_len == 188628u);
    CHECK(tlv.segments == (188628u + 242u) / 243u);
    CHECK(bt_qca_seg_expects_ack(tlv.download_mode, 0u, tlv.segments) == 0);
    CHECK(bt_qca_seg_expects_ack(tlv.download_mode, tlv.segments - 1u, tlv.segments) == 1);
    CHECK(bt_qca_seg_expects_ack(BT_QCA_DL_ACK_ALL, 0u, 10u) == 1);

    const uint8_t htnv20_hdr[4] = {0x02u, 0x61u, 0x16u, 0x00u}; // type=2, len=0x001661 = 5729 (+4 = 5733)
    CHECK(bt_parse_qca_tlv_header(htnv20_hdr, 5733u, &tlv) == 0);
    CHECK(tlv.type == BT_QCA_TLV_TYPE_NVM && tlv.download_mode == BT_QCA_DL_ACK_ALL);
    CHECK(tlv.payload_len == 5729u && tlv.total_len == 5733u);
    // Reject truncated/mismatched length or invalid type.
    CHECK(bt_parse_qca_tlv_header(htnv20_hdr, 100u, &tlv) != 0);

    // Verify NVM tag 27 IBS disable helper clears bit 0 without touching other tags.
    uint8_t sample_nvm[4 + 12 + 6 + 12 + 9] = {
        0x02u, 39u, 0x00u, 0x00u,
        // tag 2 (len=6)
        0x02u, 0x00u, 0x06u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
        0xADu, 0x5Au, 0x00u, 0x00u, 0x00u, 0x00u,
        // tag 27 (len=9): IBS enabled (0x01)
        27u, 0x00u, 0x09u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
        0x01u, 0x01u, 0x0Au, 0x28u, 0x00u, 0x00u, 0x00u, 0xFFu, 0xFFu
    };
    CHECK(bt_patch_qca_nvm_disable_ibs(sample_nvm, sizeof sample_nvm) == 1);
    CHECK(sample_nvm[4 + 12 + 6 + 12] == 0x00u);
    CHECK(sample_nvm[4 + 12] == 0xADu); // tag 2 untouched

    // Verify NVM tag 28 sleep clock helper switches Android external (09 02) to mainline internal LPO (01 01).
    uint8_t lpo_nvm[4 + 12 + 20] = {
        0x02u, 32u, 0x00u, 0x00u,
        28u, 0x00u, 20u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
        0x09u, 0x02u, 0x2Cu, 0x01u, 0x00u, 0x10u, 0x00u, 0x00u,
        0x14u, 0xF4u, 0x00u, 0x00u, 0x33u, 0xF4u, 0x00u, 0x00u,
        0x00u, 0x00u, 0x00u, 0x00u
    };
    CHECK(bt_patch_qca_nvm_sleep_clk(lpo_nvm, sizeof lpo_nvm) == 1);
    CHECK(lpo_nvm[16] == 0x01u && lpo_nvm[17] == 0x01u && lpo_nvm[18] == 0x2Cu && lpo_nvm[24] == 0x14u);
    CHECK(bt_patch_qca_nvm_sleep_clk(lpo_nvm, sizeof lpo_nvm) == 0); // already internal LPO: clean no-op
    CHECK(bt_patch_qca_nvm_sleep_clk(lpo_nvm, sizeof lpo_nvm - 1u) < 0);

    // Verify NVM tag 161/162 coex disable helper clears Android byte 0 (0x01 -> 0x00) and leaves bytes 1..end intact.
    uint8_t coex_nvm[4 + 12 + 4 + 12 + 4] = {
        0x02u, 32u, 0x00u, 0x00u,
        161u, 0x00u, 4u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
        0x01u, 0xF0u, 0x01u, 0x00u,
        162u, 0x00u, 4u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
        0x01u, 0x05u, 0x01u, 0x00u
    };
    CHECK(bt_patch_qca_nvm_coex(coex_nvm, sizeof coex_nvm) == 2);
    CHECK(coex_nvm[16] == 0x00u && coex_nvm[17] == 0xF0u && coex_nvm[32] == 0x00u && coex_nvm[33] == 0x05u);
    CHECK(bt_patch_qca_nvm_coex(coex_nvm, sizeof coex_nvm) == 0);
    CHECK(bt_patch_qca_nvm_coex(coex_nvm, sizeof coex_nvm - 1u) < 0);

    // 7. Verify EDL TLV segment command framing.
    uint8_t seg_cmd[260];
    uint8_t sample_seg[4] = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    CHECK(bt_build_qca_tlv_seg_cmd(seg_cmd, sizeof seg_cmd, sample_seg, 4u) == 10u);
    CHECK(seg_cmd[0] == 0x01u && seg_cmd[1] == 0x00u && seg_cmd[2] == 0xFCu &&
          seg_cmd[3] == 6u && seg_cmd[4] == 0x1Eu && seg_cmd[5] == 4u &&
          seg_cmd[6] == 0xDEu && seg_cmd[9] == 0xEFu);

    // 8. Verify GENI UART TX/RX packing config (bpw=8, pack=4, LSB-first) matches geni_se_config_packing.
    uint32_t pack0 = 0u, pack1 = 0u;
    CHECK(bt_geni_pack_cfg(8u, 4u, 0, &pack0, &pack1) == 0);
    CHECK(pack0 == 0x0004380Eu && pack1 == 0x000C3E0Eu);
    // Reject invalid packing parameters.
    CHECK(bt_geni_pack_cfg(0u, 4u, 0, &pack0, &pack1) != 0);
    CHECK(bt_geni_pack_cfg(8u, 5u, 0, &pack0, &pack1) != 0);

    // 9. Verify H4 RX ring buffer wrap-around, overflow accounting, and IOSerial state bits.
    static struct bt_rx_ring ring;
    bt_rx_ring_reset(&ring);
    CHECK(bt_rx_ring_count(&ring) == 0u && bt_rx_ring_free(&ring) == BT_RX_RING_SIZE);
    const uint8_t hci_cc[7] = {0x04u, 0x0Eu, 0x04u, 0x01u, 0x03u, 0x0Cu, 0x00u};
    CHECK(bt_rx_ring_push(&ring, hci_cc, sizeof hci_cc) == 7u);
    CHECK(bt_rx_ring_count(&ring) == 7u);
    uint32_t st = bt_serial_update_rx_state(BT_PD_S_ACQUIRED | BT_PD_S_ACTIVE, bt_rx_ring_count(&ring));
    CHECK((st & BT_PD_S_RX_EVENT) != 0u && (st & BT_PD_S_RXQ_EMPTY) == 0u);
    uint8_t popped[7] = {0};
    CHECK(bt_rx_ring_pop(&ring, popped, sizeof popped) == 7u);
    CHECK(memcmp(popped, hci_cc, sizeof hci_cc) == 0);
    CHECK(bt_rx_ring_count(&ring) == 0u);
    st = bt_serial_update_rx_state(st, 0u);
    CHECK((st & BT_PD_S_RX_EVENT) == 0u && (st & BT_PD_S_RXQ_EMPTY) != 0u);
    // Verify macOS 27.3 IORS232SerialStreamSync ABI constants.
    CHECK(BT_MACOS27_SERIAL_CLASS_SIZE == 0x98u && BT_MACOS27_SERIAL_VTABLE_SLOTS == 301u);

    // The NVM's HCI tag (17) gets the host's baud code and no in-band sleep; other tags stay.
    uint8_t uart_nvm[4 + 12 + 4 + 12 + 2] = {
        0x02u, 30u, 0x00u, 0x00u,
        17u, 0x00u, 0x04u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0, 0x95u, 0x11u, 0x22u, 0x00u,
        27u, 0x00u, 0x02u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0, 0x01u, 0x11u };
    uint8_t old_code = 0;
    CHECK(bt_patch_qca_nvm_uart(uart_nvm, sizeof uart_nvm, BT_OPER_BAUD, &old_code) == 1);
    CHECK(old_code == 0x11u && uart_nvm[16] == 0x15u && uart_nvm[17] == 14u && uart_nvm[18] == 0x22u && uart_nvm[33] == 0x11u);
    CHECK(bt_patch_qca_nvm_uart(uart_nvm, sizeof uart_nvm - 1u, BT_OPER_BAUD, NULL) < 0);
    CHECK(bt_patch_qca_nvm_uart(uart_nvm, sizeof uart_nvm, 12345u, NULL) < 0);
    // Command Complete is found behind another event or inter-packet IBS bytes, and only whole and for the right command.
    const uint8_t events[12] = { 0x04u, 0xffu, 0x01u, 0x00u, 0x04u, 0x0eu, 0x04u, 0x01u, 0x03u, 0x0cu, 0x00u, 0x55u };
    const uint8_t ibs_events[10] = { 0xFEu, 0xFDu, 0xFCu, 0x04u, 0x0eu, 0x04u, 0x01u, 0x17u, 0xfcu, 0x00u };
    CHECK(bt_find_cmd_complete(events, 11u, BT_HCI_OP_RESET) == 0);
    CHECK(bt_find_cmd_complete(events, 10u, BT_HCI_OP_RESET) == -1);
    CHECK(bt_find_cmd_complete(events, 11u, 0x1009u) == -1);
    CHECK(bt_find_cmd_complete(ibs_events, sizeof ibs_events, BT_QCA_OP_DISABLE_LOG) == 0);
    {   // In-band sleep bytes go away between packets only, also when a packet arrives in pieces.
        struct bt_h4_walk w = {0};
        unsigned saw = 0;
        uint8_t a[] = {0xFD, 0x04, 0x0E, 0x04, 0x01, 0xFD, 0xFE, 0xFC, 0xFE, 0x04, 0x13};
        const uint8_t want[] = {0x04, 0x0E, 0x04, 0x01, 0xFD, 0xFE, 0xFC, 0x04, 0x13};
        CHECK(bt_h4_pass(&w, a, sizeof a, &saw) == sizeof want && !memcmp(a, want, sizeof want));
        CHECK(saw == (BT_IBS_SAW_WAKE | BT_IBS_SAW_SLEEP) && !bt_h4_between(&w));
        uint8_t rest[] = {0x01, 0xFD, 0xFC, 0x02, 0x01, 0x20, 0x02, 0x00, 0xFE, 0xFD, 0xFD};
        saw = 0;
        CHECK(bt_h4_pass(&w, rest, sizeof rest, &saw) == 9u && rest[1] == 0xFD && rest[2] == 0x02 && rest[8] == 0xFD);
        CHECK(saw == (BT_IBS_SAW_ACK | BT_IBS_SAW_WAKE) && bt_h4_between(&w));
        uint8_t reset[] = {0x01, 0x03, 0x0C, 0x00};
        CHECK(bt_h4_pass(&w, reset, sizeof reset, NULL) == 4u && bt_h4_between(&w));
    }

    // 10. Verify QCA6390 BD_ADDR byte-order helpers (0xFC14 takes network/MSB-first, NVM tag 2 takes HCI LSB-first).
    {
        const uint8_t be[6] = {0x02u, 0x50u, 0x49u, 0x50u, 0x41u, 0xB7u};
        const uint8_t le[6] = {0xB7u, 0x41u, 0x50u, 0x49u, 0x50u, 0x02u};
        const uint8_t zero[6] = {0};
        uint8_t cmd[16] = {0};
        CHECK(bt_build_qca_write_bdaddr(cmd, sizeof cmd, be) == 10u);
        CHECK(cmd[0] == 0x01u && cmd[1] == 0x14u && cmd[2] == 0xFCu && cmd[3] == 0x06u);
        CHECK(memcmp(cmd + 4, be, 6u) == 0);
        // Reject reversed/multicast address (MSB 0xB7 has multicast bit 0 set), zero, and short cap.
        CHECK(bt_build_qca_write_bdaddr(cmd, sizeof cmd, le) == 0u);
        CHECK(bt_build_qca_write_bdaddr(cmd, sizeof cmd, zero) == 0u);
        CHECK(bt_build_qca_write_bdaddr(cmd, 9u, be) == 0u);

        uint8_t bd_nvm[4 + 12 + 6 + 12 + 9] = {
            0x02u, 39u, 0x00u, 0x00u,
            0x02u, 0x00u, 0x06u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
            0xADu, 0x5Au, 0x00u, 0x00u, 0x00u, 0x00u,
            27u, 0x00u, 0x09u, 0x00u, 0, 0, 0, 0, 0, 0, 0, 0,
            0x01u, 0x01u, 0x0Au, 0x28u, 0x00u, 0x00u, 0x00u, 0xFFu, 0xFFu
        };
        CHECK(bt_patch_qca_nvm_bdaddr(bd_nvm, sizeof bd_nvm, le) == 1);
        CHECK(memcmp(bd_nvm + 16, le, 6u) == 0);
        CHECK(bd_nvm[4 + 12 + 6 + 12] == 0x01u); // tag 27 untouched
        // Reject multicast in LSB-first (byte 5 is MSB = 0xB7, bit 0 set) and all-zero.
        CHECK(bt_patch_qca_nvm_bdaddr(bd_nvm, sizeof bd_nvm, be) < 0);
        CHECK(bt_patch_qca_nvm_bdaddr(bd_nvm, sizeof bd_nvm, zero) < 0);
        CHECK(bt_patch_qca_nvm_bdaddr(bd_nvm, sizeof bd_nvm - 1u, le) < 0);
    }

    // 11. Verify read-only TX H4 boundary walker and low-noise HCI connect/pair trace predicates.
    {
        struct bt_h4_walk tw = {0};
        const uint8_t acl_p1[] = {0x02u, 0x0Cu, 0x20u, 0x04u};
        const uint8_t acl_p2[] = {0x00u, 0xFDu, 0xFEu, 0xFCu, 0x55u};
        bt_h4_walk_bytes(&tw, acl_p1, sizeof acl_p1);
        CHECK(!bt_h4_between(&tw));
        bt_h4_walk_bytes(&tw, acl_p2, sizeof acl_p2);
        CHECK(bt_h4_between(&tw));

        CHECK(bt_hci_should_trace_cmd(0x0C03u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x0C37u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x0405u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x0803u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x0804u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x080Bu) == 1);
        CHECK(bt_hci_should_trace_cmd(0x080Du) == 1);
        CHECK(bt_hci_should_trace_cmd(0x080Fu) == 1);
        CHECK(bt_hci_should_trace_cmd(0x1408u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x2005u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x200Eu) == 1);
        CHECK(bt_hci_should_trace_cmd(0x2011u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x2041u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x2042u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x2043u) == 1);
        CHECK(bt_hci_should_trace_cmd(0x0401u) == 0); // Inquiry not traced

        const uint8_t cc_bd[12] = {0x0Eu, 0x0Au, 0x01u, 0x09u, 0x10u, 0x00u, 0xB7u, 0x41u, 0x50u, 0x49u, 0x50u, 0x02u};
        const uint8_t cc_ok[6]  = {0x0Eu, 0x04u, 0x01u, 0x03u, 0x0Cu, 0x00u};
        const uint8_t cc_err[6] = {0x0Eu, 0x04u, 0x01u, 0x43u, 0x20u, 0x0Cu};
        const uint8_t cs_ok[6]  = {0x0Fu, 0x04u, 0x00u, 0x01u, 0x05u, 0x04u};
        const uint8_t cs_err[6] = {0x0Fu, 0x04u, 0x0Cu, 0x01u, 0x05u, 0x04u};
        const uint8_t le_adv[4] = {0x3Eu, 0x02u, 0x0Du, 0x01u};
        const uint8_t le_con[6] = {0x3Eu, 0x04u, 0x0Au, 0x00u, 0x40u, 0x00u};
        const uint8_t sp_cmp[9] = {0x36u, 0x07u, 0x05u, 0, 0, 0, 0, 0, 0};
        const uint8_t role_chg[10] = {0x12u, 0x08u, 0x00u, 0, 0, 0, 0, 0, 0, 0x01u};
        const uint8_t mode_chg[8]  = {0x14u, 0x06u, 0x00u, 0x0Cu, 0x00u, 0x02u, 0x20u, 0x03u};
        const uint8_t lsto_chg[6]  = {0x38u, 0x04u, 0x0Cu, 0x00u, 0x80u, 0x25u};
        CHECK(bt_hci_should_trace_evt(cc_bd, sizeof cc_bd) == 1);
        CHECK(bt_hci_should_trace_evt(cc_ok, sizeof cc_ok) == 0);
        CHECK(bt_hci_should_trace_evt(cc_err, sizeof cc_err) == 1);
        CHECK(bt_hci_should_trace_evt(cs_ok, sizeof cs_ok) == 0);
        CHECK(bt_hci_should_trace_evt(cs_err, sizeof cs_err) == 1);
        CHECK(bt_hci_should_trace_evt(le_adv, sizeof le_adv) == 0);
        CHECK(bt_hci_should_trace_evt(le_con, sizeof le_con) == 1);
        CHECK(bt_hci_should_trace_evt(sp_cmp, sizeof sp_cmp) == 1);
        CHECK(bt_hci_should_trace_evt(role_chg, sizeof role_chg) == 1);
        CHECK(bt_hci_should_trace_evt(mode_chg, sizeof mode_chg) == 1);
        CHECK(bt_hci_should_trace_evt(lsto_chg, sizeof lsto_chg) == 1);
        CHECK((BT_GENI_S_IRQ_POLL_MASK & BT_GENI_S_RX_ERRORS) == BT_GENI_S_RX_ERRORS);

        // Number_Of_Completed_Packets (evt=0x13): sum completed packets across handles cleanly.
        const uint8_t ncp2[11] = {0x13u, 0x09u, 0x02u, 0x02u, 0x00u, 0x03u, 0x00u, 0x09u, 0x00u, 0x05u, 0x00u};
        const uint8_t ncp_trunc[6] = {0x13u, 0x05u, 0x02u, 0x02u, 0x00u, 0x01u};
        CHECK(bt_hci_num_completed_pkts(ncp2, sizeof ncp2) == 8u);
        CHECK(bt_hci_num_completed_pkts(ncp_trunc, sizeof ncp_trunc) == 0u);
        CHECK(bt_hci_num_completed_pkts(cc_ok, sizeof cc_ok) == 0u);
    }

    // 12. Verify IBS sleep/wake state machine, ACL/A2DP headroom, baud selection, and IRQ storm guard.
    {
        struct bt_ibs_sm sm;
        bt_ibs_init(&sm, 1000u);
        CHECK(sm.state == BT_IBS_ASLEEP);
        CHECK(bt_ibs_next_tx_action(&sm, 1, 1000u) == 1 && sm.state == BT_IBS_WAKING && sm.wake_tries == 1u);
        CHECK(bt_ibs_next_tx_action(&sm, 1, 1010u) == 0); // within retry window
        CHECK(bt_ibs_next_tx_action(&sm, 1, 1025u) == 1 && sm.wake_tries == 2u);
        bt_ibs_on_rx(&sm, BT_IBS_SAW_ACK, 1030u);
        CHECK(sm.state == BT_IBS_AWAKE && sm.wake_ack_count == 1u && sm.wake_tries == 0u);
        CHECK(bt_ibs_should_send_sleep(&sm, 1, 0, 1, 1400u, BT_IBS_IDLE_SLEEP_MS) == 0);
        CHECK(bt_ibs_should_send_sleep(&sm, 1, 1, 1, 1600u, BT_IBS_IDLE_SLEEP_MS) == 0);
        CHECK(bt_ibs_should_send_sleep(&sm, 1, 0, 0, 1600u, BT_IBS_IDLE_SLEEP_MS) == 0);
        CHECK(bt_ibs_should_send_sleep(&sm, 1, 0, 1, 1600u, BT_IBS_IDLE_SLEEP_MS) == 1);
        bt_ibs_note_sleep_sent(&sm, 1600u);
        CHECK(sm.state == BT_IBS_ASLEEP && sm.sleep_sent_count == 1u);

        // Retry exhaustion forces awake to avoid permanent TX stall.
        uint64_t t = 2000u;
        for (unsigned i = 0; i < BT_IBS_WAKE_MAX_TRIES; ++i) {
            CHECK(bt_ibs_next_tx_action(&sm, 1, t) == 1);
            t += 25u;
        }
        CHECK(bt_ibs_next_tx_action(&sm, 1, t) == 2 && sm.state == BT_IBS_AWAKE && sm.wake_timeout_count == 1u);

        CHECK(bt_acl_has_tx_headroom(512u, 100u, 256u) == 1);
        CHECK(bt_acl_has_tx_headroom(64u, 0u, 16u) == 0);
        CHECK(bt_acl_has_tx_headroom(256u, 200u, 64u) == 0);

        CHECK(bt_select_oper_baud(3000000u) == 3000000u);
        CHECK(bt_select_oper_baud(3200000u) == 3200000u);
        CHECK(bt_select_oper_baud(999999u) == BT_OPER_BAUD);

        CHECK(bt_irq_storm_tripped(500u, 1000u, BT_IRQ_STORM_MAX_PER_SEC) == 0);
        CHECK(bt_irq_storm_tripped(25000u, 1000u, BT_IRQ_STORM_MAX_PER_SEC) == 1);

        // SCO (0x03) packet framing & header parse.
        {
            uint8_t payload[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
            uint8_t pkt[16];
            size_t n = bt_build_hci_sco_pkt(pkt, sizeof pkt, 0x0105u, 0x02u, payload, 4u);
            CHECK(n == 8u && pkt[0] == BT_HCI_PKT_SCO && pkt[3] == 4u);
            struct bt_sco_hdr hdr = {0};
            CHECK(bt_parse_hci_sco_hdr(pkt, n, &hdr) == 0);
            CHECK(hdr.handle == 0x0105u && hdr.pkt_status == 0x02u && hdr.data_len == 4u);
            CHECK(bt_parse_hci_sco_hdr(pkt + 1, n - 1u, &hdr) == 0);
            CHECK(hdr.handle == 0x0105u && hdr.pkt_status == 0x02u && hdr.data_len == 4u);
        }

        // Write_Voice_Setting + eSCO handle tracking.
        {
            struct bt_sco_state sc;
            bt_sco_init(&sc);
            CHECK(bt_sco_has_active(&sc) == 0 && sc.voice_setting == 0x0060u);
            uint8_t vs_cmd[5] = { 0x26u, 0x0Cu, 0x02u, 0x63u, 0x00u };
            bt_sco_on_cmd(&sc, vs_cmd, sizeof vs_cmd);
            CHECK(sc.voice_setting_valid == 1u && sc.voice_setting == 0x0063u);
            uint8_t sync_evt[5] = { 0x2Cu, 0x11u, 0x00u, 0x42u, 0x00u };
            bt_sco_on_evt(&sc, sync_evt, sizeof sync_evt);
            CHECK(bt_sco_has_active(&sc) == 1 && sc.handles[0] == 0x0042u);
            uint8_t disc_evt[5] = { 0x05u, 0x04u, 0x00u, 0x42u, 0x00u };
            bt_sco_on_evt(&sc, disc_evt, sizeof disc_evt);
            CHECK(bt_sco_has_active(&sc) == 0);
            CHECK(bt_hci_should_trace_cmd(0x0C26u) == 1);
            CHECK(bt_hci_should_trace_evt(sync_evt, sizeof sync_evt) == 1);
        }

        // A2DP ACL pacing check.
        CHECK(bt_a2dp_acl_can_burst(512u, 0u, 256u, 1000u, 995u, BT_A2DP_MIN_PACING_INTERVAL_MS) == 0);
        CHECK(bt_a2dp_acl_can_burst(512u, 0u, 256u, 1010u, 995u, BT_A2DP_MIN_PACING_INTERVAL_MS) == 1);
        CHECK(bt_a2dp_acl_can_burst(64u, 0u, 16u, 2000u, 995u, BT_A2DP_MIN_PACING_INTERVAL_MS) == 0);

        // Opt-in gated IBS safe idle sleep (default disabled unless suspended).
        {
            struct bt_ibs_sm g;
            bt_ibs_init(&g, 0u);
            g.state = BT_IBS_AWAKE;
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 0, 0, 0, 0, 1, 10000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 0);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 1, 1, 0, 0, 1, 10000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 0);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 1, 0, 1, 0, 1, 10000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 0);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 1, 0, 0, 0, 1, 4000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 0);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 1, 0, 0, 0, 1, 5000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 1);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 1, 0, 0, 0, 0, 1, 10u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 1);
        }
        // Active ACL connection handle tracking (0x03 conn complete / 0x05 disconn complete).
        {
            struct bt_acl_state acl;
            bt_acl_init(&acl);
            CHECK(bt_acl_has_active(&acl) == 0 && acl.active_count == 0u);
            const uint8_t conn1[5] = { 0x03u, 0x0Bu, 0x00u, 0x0Cu, 0x00u };
            const uint8_t conn2[5] = { 0x03u, 0x0Bu, 0x00u, 0x0Du, 0x00u };
            const uint8_t conn_fail[5] = { 0x03u, 0x0Bu, 0x04u, 0x0Eu, 0x00u };
            const uint8_t disc1[5] = { 0x05u, 0x04u, 0x00u, 0x0Cu, 0x00u };
            const uint8_t disc2[5] = { 0x05u, 0x04u, 0x00u, 0x0Du, 0x00u };
            bt_acl_on_evt(&acl, conn_fail, sizeof conn_fail);
            CHECK(bt_acl_has_active(&acl) == 0);
            bt_acl_on_evt(&acl, conn1, sizeof conn1);
            CHECK(bt_acl_has_active(&acl) == 1 && acl.active_count == 1u);
            bt_acl_on_evt(&acl, conn1, sizeof conn1);  // duplicate ignored
            CHECK(acl.active_count == 1u);
            bt_acl_on_evt(&acl, conn2, sizeof conn2);
            CHECK(acl.active_count == 2u);
            bt_acl_on_evt(&acl, disc1, sizeof disc1);
            CHECK(bt_acl_has_active(&acl) == 1 && acl.active_count == 1u && acl.handles[0] == 0x000Du);
            bt_acl_on_evt(&acl, disc2, sizeof disc2);
            CHECK(bt_acl_has_active(&acl) == 0 && acl.active_count == 0u);
            // Active ACL handle blocks gated IBS idle sleep.
            struct bt_ibs_sm g;
            bt_ibs_init(&g, 0u);
            g.state = BT_IBS_AWAKE;
            bt_acl_on_evt(&acl, conn1, sizeof conn1);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 1, 0, bt_acl_has_active(&acl), 0, 1, 10000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 0);
            bt_acl_on_evt(&acl, disc1, sizeof disc1);
            CHECK(bt_ibs_should_send_sleep_gated(&g, 1, 0, 1, 0, bt_acl_has_active(&acl), 0, 1, 10000u, BT_IBS_SAFE_IDLE_SLEEP_MS) == 1);
        }
    }

    puts("PASS: pipa bluetooth board (uart6 QUP0 SE6, TLMM NORTH, GENI init/pack, H4/EDL TLV, RX ring, macOS27 serial ABI, IBS/headroom/storm guard)");
    return 0;
}
