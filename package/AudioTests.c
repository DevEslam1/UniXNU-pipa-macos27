// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for AudioBoard.h (Xiaomi Pad 6 pipa: quad AW88261 smart amps + Tertiary TDM + LPASS/ADSP/WCD9380).
// Build & run: cc -std=c11 -Wall -Wextra -Werror package/AudioTests.c -o /tmp/audio_tests && /tmp/audio_tests
#include "AprWindow.h"
#include "AudioBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

int main(void) {
    // 1. Verify QUP0 I2C1/I2C3 and LPASS/ADSP/SWR/IPCC physical bases and IRQs (sm8250.dtsi + pipamainline.dts).
    CHECK(AUD_QUP0_WRAPPER_BASE == 0x009c0000ULL && AUD_QUP0_SMMU_SID == 0x5a3u);
    CHECK(AUD_I2C1_BASE == 0x00984000ULL && AUD_I2C1_GIC_SPI == 602u && AUD_I2C1_INTID == 634u);
    CHECK(AUD_I2C3_BASE == 0x0098c000ULL && AUD_I2C3_GIC_SPI == 604u && AUD_I2C3_INTID == 636u);
    CHECK(AUD_VOTE_ALL == ((1u << 6) | (1u << 7) | (1u << 8) | (1u << 9) | (1u << 11) | (1u << 13)));
    CHECK(AUD_HALT_S1 == 0x1713cu && AUD_S1_RCG == 0x17140u);
    CHECK(AUD_HALT_S3 == 0x1739cu && AUD_S3_RCG == 0x173a0u);

    CHECK(AUD_ADSP_BASE == 0x17300000ULL && AUD_ADSP_MEM_BASE == 0x8bb00000ULL && AUD_ADSP_MEM_SIZE == 0x02500000ULL);
    CHECK(AUD_IPCC_BASE == 0x00408000ULL && AUD_IPCC_GIC_SPI == 229u);
    CHECK(AUD_RXMACRO_BASE == 0x03200000ULL && AUD_SWR1_BASE == 0x03210000ULL && AUD_SWR1_GIC_SPI == 298u);
    CHECK(AUD_TXMACRO_BASE == 0x03220000ULL && AUD_SWR2_BASE == 0x03230000ULL && AUD_SWR2_GIC_SPI == 297u);
    CHECK(AUD_VAMACRO_BASE == 0x03370000ULL && AUD_LPASS_TLMM_BASE == 0x033c0000ULL);

    // 2. Verify quad AW88261 amp descriptor table against sm8250-xiaomi-pipa-pipamainline.dts.
    CHECK(kPipaAmps[0].i2c_bus == 1u && kPipaAmps[0].i2c_addr == 0x36u && kPipaAmps[0].reset_gpio == 144u && kPipaAmps[0].rx_slot == 1u);
    CHECK(kPipaAmps[1].i2c_bus == 1u && kPipaAmps[1].i2c_addr == 0x37u && kPipaAmps[1].reset_gpio ==  62u && kPipaAmps[1].rx_slot == 1u);
    CHECK(kPipaAmps[2].i2c_bus == 3u && kPipaAmps[2].i2c_addr == 0x34u && kPipaAmps[2].reset_gpio ==   6u && kPipaAmps[2].rx_slot == 0u);
    CHECK(kPipaAmps[3].i2c_bus == 3u && kPipaAmps[3].i2c_addr == 0x35u && kPipaAmps[3].reset_gpio ==  78u && kPipaAmps[3].rx_slot == 0u);

    // 3. Verify TLMM tile addresses for I2C1, I2C3, Tertiary TDM (incl. GPIO 137 func 3!), amp resets, and WCD9380 reset.
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_I2C1_SDA)    == 0x0f904000ULL);
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_I2C3_SDA)    == 0x0f977000ULL);
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_TDM_SCK)     == 0x0f185000ULL);
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_TDM_DIN)     == 0x0f186000ULL);
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_TDM_WS)      == 0x0f187000ULL);
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_TDM_DOUT)    == 0x0f189000ULL);
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(144u)                 == 0x0f190000ULL); // AMP0 reset WEST
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(62u)                  == 0x0f53e000ULL); // AMP1 reset SOUTH
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(6u)                   == 0x0f906000ULL); // AMP2 reset NORTH
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(78u)                  == 0x0f94e000ULL); // AMP3 reset NORTH
    CHECK(AUD_TLMM_BASE + aud_tlmm_ctl(AUD_GPIO_WCD9380_RST) == 0x0f520000ULL); // WCD9380 reset SOUTH
    CHECK(aud_pin_cfg(AUD_FUNC_MI2S2_DATA1, AUD_DRIVE_8MA, 0u, 0u) == ((3u << 2) | (3u << 6)));

    // 4. Verify AW88261 chip IDs and 6 dB / 0.125 dB volume math (Linux sound/soc/codecs/aw88261.h).
    CHECK(aw_is_valid_chip_id(AW_CHIP_ID_2113) && aw_is_valid_chip_id(AW_CHIP_ID_2013));
    CHECK(!aw_is_valid_chip_id(0x0000u) && !aw_is_valid_chip_id(0xFFFFu));
    CHECK(aw_atten_steps_to_reg(0u) == 0x0000u);
    CHECK(aw_atten_steps_to_reg(48u) == 0x0040u);  // -6.0 dB = 1 coarse step
    CHECK(aw_atten_steps_to_reg(96u) == 0x0080u);  // -12.0 dB = 2 coarse steps (safe initial cap)
    CHECK(aw_atten_steps_to_reg(720u) == 0x03C0u); // -90.0 dB = 15 coarse steps (mute)
    CHECK(aw_reg_to_atten_steps(0x0080u) == 96u);
    CHECK(aw_reg_to_atten_steps(0x0011u) == 17u);  // 2.125 dB (pipa ACF default reg 0x05 = 0x11)
    CHECK(aw_reg_to_atten_steps(aw_atten_steps_to_reg(317u)) == 317u);
    CHECK(aw_percent_to_vol_reg(0u, AW_VOL_SAFE_CAP_STEPS) == aw_atten_steps_to_reg(AW_VOL_MUTE_STEPS));
    CHECK(aw_percent_to_vol_reg(100u, AW_VOL_SAFE_CAP_STEPS) == aw_atten_steps_to_reg(AW_VOL_SAFE_CAP_STEPS));

    // 5. Build a synthetic valid Awinic ACF v1.0.0 container and verify magic, CRC-8 (0x8C), checksum, and lookup.
    uint8_t acf[AW_ACF_HDR_SIZE + AW_ACF_DDE_SIZE + AW_ACF_BIN_HDR_SIZE + 8u];
    memset(acf, 0, sizeof acf);
    put_le32(acf + 0, AW_ACF_MAGIC_ID);
    put_le32(acf + 56, 1u);                // dde_num = 1
    put_le32(acf + 60, AW_ACF_HDR_SIZE);   // hdr_size = 80

    uint32_t data_off = AW_ACF_HDR_SIZE + AW_ACF_DDE_SIZE;
    uint32_t data_sz  = AW_ACF_BIN_HDR_SIZE + 8u; // 2 register pairs
    uint8_t *chunk = acf + data_off;
    put_le32(chunk + 60, 2u); // reg_num = 2
    put_le16(chunk + 64, AW_REG_SYSCTRL);  put_le16(chunk + 66, AW_SYSCTRL_ACTIVE_DEF);
    put_le16(chunk + 68, AW_REG_I2SCTRL1); put_le16(chunk + 70, 0x34E8u);
    uint32_t csum = 0u;
    for (uint32_t k = 4u; k < data_sz; ++k) csum += chunk[k];
    put_le32(chunk + 0, csum);
    uint8_t crc = aw_acf_crc8(chunk, data_sz);

    uint8_t *dde = acf + AW_ACF_HDR_SIZE;
    put_le16(dde + 20, 2u); // dev_index = 2
    put_le16(dde + 26, AW_ACF_PROFILE_MUSIC);
    put_le32(dde + 28, AW_ACF_DATA_TYPE_REG);
    put_le32(dde + 32, data_sz);
    put_le32(dde + 36, data_off);
    put_le32(dde + 40, crc);

    struct aw_acf_dde_summary out = {0};
    CHECK(aw_acf_find_reg_dde(acf, sizeof acf, 2u, AW_ACF_PROFILE_MUSIC, &out) == 0);
    CHECK(out.dev_index == 2u && out.reg_count == 2u && out.data_offset == data_off);
    // Non-existent device index fails cleanly.
    CHECK(aw_acf_find_reg_dde(acf, sizeof acf, 3u, AW_ACF_PROFILE_MUSIC, &out) != 0);
    // Corrupted payload triggers CRC-8 failure.
    chunk[66] ^= 0x01u;
    CHECK(aw_acf_find_reg_dde(acf, sizeof acf, 2u, AW_ACF_PROFILE_MUSIC, &out) == -6);

    // 6. Verify HakiOS-informed CoreAudio 48 dB linear-dB volume curve and PCM silence/peak speaker guard.
    CHECK(AUD_HAL_TRANSPORT_BUILTIN == 0x626c746eu && AUD_HAL_TIMESTAMP_PERIOD == 16384u);
    CHECK(aud_hal_milli_scalar_to_db_tenths(0u) == AUD_HAL_VOLUME_MIN_DB_TENTH);
    CHECK(aud_hal_milli_scalar_to_db_tenths(500u) == -240);
    CHECK(aud_hal_milli_scalar_to_db_tenths(1000u) == 0);
    CHECK(aud_hal_milli_scalar_to_db_tenths(1500u) == 0);
    CHECK(aw_db_tenths_to_vol_reg(AUD_HAL_VOLUME_MIN_DB_TENTH, AW_VOL_SAFE_CAP_STEPS) == aw_atten_steps_to_reg(AW_VOL_MUTE_STEPS));
    CHECK(aw_db_tenths_to_vol_reg(0, AW_VOL_SAFE_CAP_STEPS) == aw_atten_steps_to_reg(AW_VOL_SAFE_CAP_STEPS)); // -12 dB cap respected!
    CHECK(aw_db_tenths_to_vol_reg(-60, AW_VOL_SAFE_CAP_STEPS) == aw_atten_steps_to_reg(AW_VOL_SAFE_CAP_STEPS + 48u));

    struct aud_pcm_guard_state guard;
    aud_pcm_guard_init(&guard);
    CHECK(guard.auto_muted == 1u && guard.peak_abs == 0u);
    int16_t loud_pcm[8] = { 0, 4, -8, 1200, -32768, 500, 0, 0 };
    CHECK(aud_pcm_guard_observe(&guard, loud_pcm, 4u, 2u) == 1);
    CHECK(guard.auto_muted == 0u && guard.peak_abs == 32768u && guard.sound_frames == 4u);
    int16_t quiet_pcm[16] = { 0, 1, -2, 8, -8, 0, 3, -4, 0, 0, 5, -5, 1, -1, 0, 0 };
    for (unsigned i = 0; i < (AUD_SILENCE_MUTE_FRAMES / 8u); ++i) {
        CHECK(aud_pcm_guard_observe(&guard, quiet_pcm, 8u, 2u) == 0);
    }
    CHECK(guard.auto_muted == 1u && guard.silent_streak_frames >= AUD_SILENCE_MUTE_FRAMES);

    // Stock ACF per-amp TDM slots: distinct I2SCTRL2 for every amp; amp 0 matches the old shared fallback row.
    CHECK(kAwStockI2sCtrl[0][0] == 0x34E8u && kAwStockI2sCtrl[0][1] == 0x3000u && kAwStockI2sCtrl[0][2] == 0x00F6u);
    for (unsigned i = 0; i < 4u; ++i)
        for (unsigned j = i + 1u; j < 4u; ++j) CHECK(kAwStockI2sCtrl[i][1] != kAwStockI2sCtrl[j][1]);
    for (unsigned i = 0; i < AUD_AMP_COUNT; ++i) CHECK(kPipaAmps[i].index < 4u);
    {   // The DSP's window: only the buffer is mapped, and packet headers of both lengths are found.
        static uint64_t t[APR_WINDOW_TABLES / 8u];
        const uint64_t tpa = 0x1a0000000ull, bpa = 0x234560000ull;
        CHECK(apr_window_fill(t, tpa, bpa, 256u * 1024u) == 0);
        CHECK(t[1] == (tpa + 0x1003u) && t[512] == (tpa + 0x2003u));
        unsigned used = 0;
        for (unsigned i = 0; i < APR_WINDOW_TABLES / 8u; ++i) used += t[i] != 0;
        CHECK(used == 2u + 64u && (t[1024 + 63] & 0xffffff000ull) == bpa + 63u * 4096u && !t[1024 + 64]);
        CHECK((t[1024] & 0xfffu) == 0x647u);
        CHECK(apr_window_fill(t, tpa, bpa + 512u, 4096u) && apr_window_fill(t, tpa, bpa, 4u << 20));
        const uint8_t ours[20] = {0x50, 2}, dsp[52] = {0x80, 2};
        CHECK(apr_header_bytes(ours, 20) == 20u && apr_header_bytes(dsp, 52) == 32u && !apr_header_bytes(dsp, 20));
    }
    // 7. IV2CH TDM8s feedback (patch 0235), Pipa SYSST check (patch 0086), and IV-gated volume cap.
    for (unsigned s = 0; s < 4u; ++s) {
        CHECK(aw_iv2ch_i2sctrl1(s) == kAwIv2chI2sCtrl[s][0]);
        CHECK(aw_iv2ch_i2sctrl2(s) == kAwIv2chI2sCtrl[s][1]);
        CHECK(aw_iv2ch_i2sctrl3(s) == kAwIv2chI2sCtrl[s][2]);
        // Verify TX_SLOTVLD = 2 * s (consecutive IV slot pairs 0/1, 2/3, 4/5, 6/7) and RX slots 0..3.
        uint16_t r2 = aw_iv2ch_i2sctrl2(s);
        CHECK(((r2 >> 12) & 0xFu) == 0x5u);
        CHECK(((r2 >> 8) & 0xFu) == (s * 2u));
        CHECK(((r2 >> 4) & 0xFu) == s);
        CHECK((r2 & 0xFu) == s);
        for (unsigned t = s + 1u; t < 4u; ++t) CHECK(kAwIv2chI2sCtrl[s][1] != kAwIv2chI2sCtrl[t][1]);
    }
    CHECK(aw_pipa_iis_ok(AW_SYSST_PLLS) == 1);
    CHECK(aw_pipa_iis_ok(AW_SYSST_PLLS | AW_SYSST_NOCLKS) == 0);
    CHECK(aw_pipa_iis_ok(0u) == 0);
    CHECK(aw_safe_cap_steps(0, 0) == AW_VOL_SAFE_CAP_STEPS);
    CHECK(aw_safe_cap_steps(0, 1) == AW_VOL_SAFE_CAP_STEPS);
    CHECK(aw_safe_cap_steps(1, 0) == AW_VOL_IV2CH_CAP_STEPS);
    CHECK(aw_safe_cap_steps(1, 1) == AW_VOL_IV2CH_FULL_STEPS);
    // Without IV2CH active, full-scale request must still clamp to -12.0 dB (96 steps = 0x0080).
    CHECK(aw_db_tenths_to_vol_reg(0, aw_safe_cap_steps(0, 1)) == 0x0080u);
    CHECK(aw_db_tenths_to_vol_reg(0, aw_safe_cap_steps(1, 0)) == aw_atten_steps_to_reg(AW_VOL_IV2CH_CAP_STEPS));
    CHECK(aw_db_tenths_to_vol_reg(0, aw_safe_cap_steps(1, 1)) == 0x0000u);

    puts("PASS: pipa audio board (i2c1/i2c3 quad AW88261, TDM GPIO137 func3, LPASS/ADSP, ACF CRC-8, 48dB HAL & silence guard)");
    return 0;
}
