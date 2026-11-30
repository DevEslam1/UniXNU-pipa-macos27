// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for Wcd9380Board.h (Xiaomi Pad 6 pipa: WCD9380 + SoundWire v1.5.1 + LPASS LPI TLMM).
// Build & run: cc -std=c11 -O2 -Wall -Wextra -Werror package/Wcd9380Tests.c -o /tmp/wcd_tests && /tmp/wcd_tests
#include "Wcd9380Board.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(void) {
    // 1. Verify LPASS macro, SoundWire v1.5.1 master, and LPI TLMM addresses & IRQs (sm8250.dtsi).
    CHECK(WCD_RXMACRO_BASE == 0x03200000ULL && WCD_SWR1_BASE == 0x03210000ULL);
    CHECK(WCD_SWR1_GIC_SPI == 298u && WCD_SWR1_INTID == 330u);
    CHECK(WCD_TXMACRO_BASE == 0x03220000ULL && WCD_SWR2_BASE == 0x03230000ULL);
    CHECK(WCD_SWR2_GIC_SPI == 297u && WCD_SWR2_INTID == 329u);
    CHECK(WCD_VAMACRO_BASE == 0x03370000ULL && WCD_VAMACRO_DMIC_HZ == 4800000u);
    CHECK(WCD_LPASS_TLMM_BASE == 0x033c0000ULL && WCD_LPASS_SLEW_BASE == 0x03550000ULL);
    CHECK(SWRM_VERSION_1_5_1 == 0x01050001u);

    // 2. Verify WCD9380 reset GPIO 32 (SOUTH) and LPASS LPI SoundWire pin offsets & func slots (incl. GPIO 5 func 2!).
    CHECK(WCD_TLMM_BASE + wcd_reset_tlmm_ctl() == 0x0f520000ULL);
    CHECK(WCD_TLMM_BASE + wcd_reset_tlmm_io()  == 0x0f520004ULL);
    CHECK(wcd_lpi_cfg_offset(WCD_LPI_TX_SWR_CLK)   == 0x0000u);
    CHECK(wcd_lpi_cfg_offset(WCD_LPI_RX_SWR_CLK)   == 0x3000u);
    CHECK(wcd_lpi_cfg_offset(WCD_LPI_RX_SWR_DATA1) == 0x5000u);
    CHECK(wcd_lpi_pin_cfg(WCD_LPI_FUNC_RX_DATA1, WCD_LPI_DRIVE_2MA, WCD_LPI_PULL_KEEPER, 0u) ==
          ((2u << 2) | 2u));

    // 3. Verify SoundWire v1.5.1 command FIFO packing, COMP_PARAMS decode, and slave DevID `sdw20217010d00`.
    CHECK(swrm_pack_cmd(0xA5u, 4u, 7u, WCD_REG_ANA_MICB1) ==
          (0x3022u | (7u << 16) | (4u << 20) | (0xA5u << 24)));
    uint32_t sample_params = 5u | (5u << 5) | (16u << 10) | (16u << 15);
    CHECK(swrm_params_dout_ports(sample_params) == 5u && swrm_params_din_ports(sample_params) == 5u);
    CHECK(swrm_params_wr_fifo(sample_params) == 16u && swrm_params_rd_fifo(sample_params) == 16u);
    CHECK(swrm_slave_status(0x00000140u, 3u) == 1u && swrm_slave_status(0x00000140u, 4u) == 1u);

    // Construct `sdw20217010d00` with unique_id = 4 (RX) and 3 (TX):
    // byte0 = (ver=2 << 4) | uid, byte1 = mfg_hi (0x02), byte2 = mfg_lo (0x17), byte3 = part_hi (0x01),
    // byte4 = part_lo (0x0D), byte5 = class_id (0x00).
    uint32_t rx_id1 = 0x24u | (0x02u << 8) | (0x17u << 16) | (0x01u << 24);
    uint32_t rx_id2 = 0x0Du | (0x00u << 8);
    struct wcd_sdw_dev_id dev = {0};
    swrm_decode_dev_id(rx_id1, rx_id2, &dev);
    CHECK(wcd_is_wcd9380_dev_id(&dev) == 1 && dev.unique_id == WCD_SDW_RX_INSTANCE);
    CHECK(dev.mfg_id == 0x0217u && dev.part_id == 0x010Du && dev.version == 2u && dev.class_id == 0u);

    uint32_t tx_id1 = 0x23u | (0x02u << 8) | (0x17u << 16) | (0x01u << 24);
    swrm_decode_dev_id(tx_id1, rx_id2, &dev);
    CHECK(wcd_is_wcd9380_dev_id(&dev) == 1 && dev.unique_id == WCD_SDW_TX_INSTANCE);

    // 4. Verify WCD9380 MICBIAS voltage encoding (pipa: 2750 mV -> 35 = 0x23) and variant EFUSE decode.
    CHECK(wcd_micb_mv_to_vout(1000u) == 0);
    CHECK(wcd_micb_mv_to_vout(1800u) == 16);
    CHECK(wcd_micb_mv_to_vout(WCD_PIPA_MICB_MV) == 35); // (2750 - 1000) / 50 = 35
    CHECK(wcd_micb_mv_to_vout(2850u) == 37);
    CHECK(wcd_micb_mv_to_vout(950u) == -1 && wcd_micb_mv_to_vout(2900u) == -1);
    CHECK(wcd_micb_reg_val(WCD_MICB_ENABLE, 35u) == ((1u << 6) | 35u));
    CHECK(wcd_micb_reg_val(WCD_MICB_DISABLE, 35u) == 35u);
    CHECK(wcd_decode_variant(0x00u) == WCD_VARIANT_WCD9380);
    CHECK(wcd_decode_variant(0x0Au) == WCD_VARIANT_WCD9385);

    // 5. Verify pipa MBHC jack classification & button threshold matching (sm8250-xiaomi-pipa-pipamainline.dts L245-247).
    CHECK(wcd_classify_jack_mv(20u) == 1);   // 3-pole headphone (< 50 mV)
    CHECK(wcd_classify_jack_mv(50u) == 2);   // 4-pole headset (50..1700 mV)
    CHECK(wcd_classify_jack_mv(1700u) == 2);
    CHECK(wcd_classify_jack_mv(1800u) == 0); // open / detached
    CHECK(wcd_match_mbhc_button_mv(60u) == 0);
    CHECK(wcd_match_mbhc_button_mv(120u) == 1);
    CHECK(wcd_match_mbhc_button_mv(200u) == 2);
    CHECK(wcd_match_mbhc_button_mv(400u) == 3);
    CHECK(wcd_match_mbhc_button_mv(600u) == -1);

    // 6. Verify Darwin 26/27 VirtualAudio 'Codec' 4-mic ('MCCs'=4) FourCC-to-MICBIAS1..4 mapping.
    CHECK(WCD_HAL_CODEC_MAX_IN_CH == 4u && WCD_HAL_FOURCC_MCCS == 0x4D434373u);
    CHECK(wcd_mic_fourcc_to_bias_bit(WCD_HAL_MIC_IMIC) == 0x1u);
    CHECK(wcd_mic_fourcc_to_bias_bit(WCD_HAL_MIC_SMIC) == 0x2u);
    CHECK(wcd_mic_fourcc_to_bias_bit(WCD_HAL_MIC_FMIC) == 0x4u);
    CHECK(wcd_mic_fourcc_to_bias_bit(WCD_HAL_MIC_LMIC) == 0x8u);
    CHECK(wcd_mic_fourcc_to_bias_bit(0x3F3F3F3Fu) == 0u);
    const uint32_t all4[4] = { WCD_HAL_MIC_IMIC, WCD_HAL_MIC_SMIC, WCD_HAL_MIC_FMIC, WCD_HAL_MIC_LMIC };
    CHECK(wcd_mic_sources_to_bias_mask(all4, 4u) == 0x0Fu);
    CHECK(wcd_mic_sources_to_bias_mask(all4, 1u) == 0x01u);
    CHECK(wcd_mic_sources_to_bias_mask(NULL, 4u) == 0u);

    puts("PASS: pipa WCD9380 board (SWR1/SWR2 v1.5.1, LPI GPIO5 func2, sdw20217010d00, MICBIAS 2750mV, MBHC, 4-mic HAL)");
    return 0;
}
