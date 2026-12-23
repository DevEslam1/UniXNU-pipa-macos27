// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa (Xiaomi Pad 6, SM8250 "kona") internal audio board facts and pure helpers for PipaAudio.cpp;
// host-tested by AudioTests.c.
//
// Hardware topology:
//   1. Quad Awinic AW88261 smart speaker amplifiers on QUP0 SE1 (i2c1 @ 0x00984000: 0x36, 0x37) and
//      QUP0 SE3 (i2c3 @ 0x0098c000: 0x34, 0x35), fed over LPASS TERTIARY_TDM_RX_0 (TLMM WEST GPIOs 133, 134, 135, 137).
//   2. Qualcomm WCD9380 audio codec (headset/mic, reset GPIO 32 SOUTH) on SoundWire SWR1 (RX @ 0x03210000) &
//      SWR2 (TX @ 0x03230000), backed by LPASS RX/TX/VA macros (0x03200000, 0x03220000, 0x03370000).
//   3. Qualcomm ADSP remoteproc @ 0x17300000 (adsp_mem @ 0x8bb00000 size 0x2500000, Xiaomi-signed adsp.mbn,
//      IPCC mailbox @ 0x00408000 GIC_SPI 229).
//
// Sources:
//   - ref_linux/sm8250-xiaomi-pipa-pipamainline.dts (lines 231-268 wcd938x & adsp_mem, 303-306 adsp, 748-779 i2c1 amps,
//     801-831 i2c3 amps, 967-1126 q6afedai/q6asmdai/macros/swr1/swr2/sound, 1354-1417 tert_tdm_active & aw88230_*_int)
//   - pipa_firmware/dtb/dtbo_dts/dtbo_16.dts (lines 14913-15005 aw882xx_smartpa@34..37, AFE ports 0x9020/0x9021)
//   - ref_linux/sm8250.dtsi (lines 976-983 ipcc, 1364-1374 qupv3_id_0, 1421-1442 i2c1, 1528-1549 i2c3,
//     2689-2908 vamacro/rxmacro/swr1/txmacro/swr2/lpass_tlmm, 5304-5323 qup_i2c1/3_default, 6002-6036 adsp)
//   - ref_linux/gcc-sm8250.c (lines 391-446 s1/s3_clk_src, 2067-2163 wrap0 core/s1/s3, 2505-2531 wrap0 m/s_ahb)
//   - Linux mainline drivers/pinctrl/qcom/pinctrl-sm8250.c (PINGROUP 4..7, 32, 62, 67, 78, 92, 119, 120, 129, 133..135, 137, 144)
//   - Linux mainline sound/soc/codecs/aw88261.h (register map, SYSST/SYSCTRL/SYSCTRL2 bitfields, 6 dB / 0.125 dB volume math)
//   - Linux mainline include/linux/soc/qcom/geni-se.h & drivers/i2c/busses/i2c-qcom-geni.c
#ifndef PIPA_AUDIO_BOARD_H
#define PIPA_AUDIO_BOARD_H
#include <stddef.h>
#include <stdint.h>

// QUPv3 wrapper 0 and I2C serial engines for quad AW88261 amps: sm8250.dtsi lines 1364-1374, 1421-1442, 1528-1549.
#define AUD_QUP0_WRAPPER_BASE   0x009c0000ULL
#define AUD_QUP0_WRAPPER_SIZE   0x6000ULL
#define AUD_QUP0_SMMU_SID       0x5a3u

#define AUD_I2C1_BASE           0x00984000ULL   // QUP0 SE1: aw88261 @ 0x36, 0x37
#define AUD_I2C1_SIZE           0x4000ULL
#define AUD_I2C1_GIC_SPI        602u
#define AUD_I2C1_INTID          (AUD_I2C1_GIC_SPI + 32u)

#define AUD_I2C3_BASE           0x0098c000ULL   // QUP0 SE3: aw88261 @ 0x34, 0x35
#define AUD_I2C3_SIZE           0x4000ULL
#define AUD_I2C3_GIC_SPI        604u
#define AUD_I2C3_INTID          (AUD_I2C3_GIC_SPI + 32u)
#define AUD_I2C_FREQ_HZ         400000u

// GCC clocks: ref_linux/gcc-sm8250.c (GCC base 0x00100000, vote reg 0x52008).
#define AUD_GCC_BASE            0x00100000ULL
#define AUD_GCC_VOTE_ENABLE     0x52008u
#define AUD_VOTE_WRAP0_M_AHB    (1u << 6)       // halt 0x17004
#define AUD_VOTE_WRAP0_S_AHB    (1u << 7)       // halt 0x17008
#define AUD_VOTE_WRAP0_CORE     (1u << 8)       // halt 0x23000
#define AUD_VOTE_WRAP0_CORE_2X  (1u << 9)       // halt 0x23008
#define AUD_VOTE_WRAP0_S1       (1u << 11)      // gcc_qupv3_wrap0_s1_clk, halt 0x1713c, RCG 0x17140
#define AUD_VOTE_WRAP0_S3       (1u << 13)      // gcc_qupv3_wrap0_s3_clk, halt 0x1739c, RCG 0x173a0
#define AUD_VOTE_ALL            (AUD_VOTE_WRAP0_M_AHB | AUD_VOTE_WRAP0_S_AHB | \
                                 AUD_VOTE_WRAP0_CORE | AUD_VOTE_WRAP0_CORE_2X | \
                                 AUD_VOTE_WRAP0_S1 | AUD_VOTE_WRAP0_S3)
#define AUD_HALT_M_AHB          0x17004u
#define AUD_HALT_S_AHB          0x17008u
#define AUD_HALT_S1             0x1713cu
#define AUD_S1_RCG              0x17140u
#define AUD_HALT_S3             0x1739cu
#define AUD_S3_RCG              0x173a0u
#define AUD_HALT_CORE           0x23000u
#define AUD_HALT_CORE_2X        0x23008u
#define AUD_CBCR_CLK_OFF        (1u << 31)

// LPASS / ADSP / SoundWire / IPCC hardware blocks (sm8250.dtsi & sm8250-xiaomi-pipa-pipamainline.dts).
#define AUD_ADSP_BASE           0x17300000ULL   // adsp: remoteproc@17300000
#define AUD_ADSP_SIZE           0x100ULL
#define AUD_ADSP_MEM_BASE       0x8bb00000ULL   // pipa reserved-memory adsp@8bb00000
#define AUD_ADSP_MEM_SIZE       0x02500000ULL
#define AUD_ADSP_PAS_ID         1u
#define AUD_IPCC_BASE           0x00408000ULL   // ipcc: mailbox@408000
#define AUD_IPCC_SIZE           0x1000ULL
#define AUD_IPCC_GIC_SPI        229u

#define AUD_RXMACRO_BASE        0x03200000ULL   // rxmacro@3200000
#define AUD_RXMACRO_SIZE        0x1000ULL
#define AUD_SWR1_BASE           0x03210000ULL   // swr1: soundwire@3210000 (WCD9380-rx @ 0,4)
#define AUD_SWR1_SIZE           0x2000ULL
#define AUD_SWR1_GIC_SPI        298u
#define AUD_TXMACRO_BASE        0x03220000ULL   // txmacro@3220000
#define AUD_TXMACRO_SIZE        0x1000ULL
#define AUD_SWR2_BASE           0x03230000ULL   // swr2: soundwire@3230000 (WCD9380-tx @ 0,3)
#define AUD_SWR2_SIZE           0x2000ULL
#define AUD_SWR2_GIC_SPI        297u
#define AUD_VAMACRO_BASE        0x03370000ULL   // vamacro: codec@3370000 (DMIC 4.8 MHz)
#define AUD_VAMACRO_SIZE        0x1000ULL
#define AUD_LPASS_TLMM_BASE     0x033c0000ULL   // lpass_tlmm: pinctrl@33c0000
#define AUD_LPASS_TLMM_SIZE     0x20000ULL
#define AUD_LPASS_TLMM_SLEW     0x03550000ULL
#define AUD_LPASS_TLMM_SLEW_SZ  0x10000ULL

// Q6AFE / TDM routing identifiers (sm8250-xiaomi-pipa-pipamainline.dts lines 968-984 & dtbo_16.dts).
#define AUD_DAI_TERT_TDM_RX_0   56u             // TERTIARY_TDM_RX_0
#define AUD_DAI_RX_CODEC_DMA_0  113u            // RX_CODEC_DMA_RX_0
#define AUD_DAI_TX_CODEC_DMA_3  120u            // TX_CODEC_DMA_TX_3
#define AUD_AFE_PORT_TDM_RX     0x9020u         // dtbo_16 aw-rx-port-id
#define AUD_AFE_PORT_TDM_TX     0x9021u         // dtbo_16 aw-tx-port-id
#define AUD_TDM_SYNC_MODE       1u              // secondary
#define AUD_TDM_SYNC_SRC        1u              // internal
#define AUD_TDM_DATA_OUT        0u              // enabled
#define AUD_TDM_INVERT_SYNC     0u
#define AUD_TDM_DATA_DELAY      1u              // 1-bit delay
#define AUD_TDM_DATA_ALIGN      0u

// TLMM tiles and GPIO pins (pinctrl-sm8250.c).
#define AUD_TLMM_BASE           0x0f000000ULL
#define AUD_TILE_WEST           0x100000u
#define AUD_TILE_SOUTH          0x500000u
#define AUD_TILE_NORTH          0x900000u
#define AUD_GPIO_STRIDE         0x1000u

// I2C1 (QUP0 SE1): GPIO 4/5 NORTH func 1 (qup1); I2C3 (QUP0 SE3): GPIO 119/120 NORTH func 1 (qup3).
#define AUD_GPIO_I2C1_SDA       4u
#define AUD_GPIO_I2C1_SCL       5u
#define AUD_GPIO_I2C3_SDA       119u
#define AUD_GPIO_I2C3_SCL       120u

// Tertiary TDM (tert_tdm_active): all WEST, 8 mA drive (code 3), bias-disable.
// Note: GPIO 137 mi2s2_data1 is function slot 3 (slot 1 = sec_mi2s, slot 2 = audio_ref)!
#define AUD_GPIO_TDM_SCK        133u            // WEST, func 1 = mi2s2_sck
#define AUD_GPIO_TDM_DIN        134u            // WEST, func 1 = mi2s2_data0
#define AUD_GPIO_TDM_WS         135u            // WEST, func 1 = mi2s2_ws
#define AUD_GPIO_TDM_DOUT       137u            // WEST, func 3 = mi2s2_data1
#define AUD_FUNC_GPIO           0u
#define AUD_FUNC_QUP1           1u
#define AUD_FUNC_QUP3           1u
#define AUD_FUNC_MI2S2_SCK      1u
#define AUD_FUNC_MI2S2_DATA0    1u
#define AUD_FUNC_MI2S2_WS       1u
#define AUD_FUNC_MI2S2_DATA1    3u
#define AUD_DRIVE_2MA           0u
#define AUD_DRIVE_8MA           3u              // (8/2 - 1) = 3

// WCD9380 codec reset GPIO (active-low, SOUTH).
#define AUD_GPIO_WCD9380_RST    32u

// Quad AW88261 smart speaker amplifier instances (sm8250-xiaomi-pipa-pipamainline.dts lines 753-778, 806-830).
#define AUD_AMP_COUNT           4u
struct aud_amp_desc {
    uint8_t  index;
    uint8_t  i2c_bus;       // 1 = i2c1 (QUP0 SE1), 3 = i2c3 (QUP0 SE3)
    uint8_t  i2c_addr;      // 7-bit I2C address
    uint8_t  channel;       // awinic,audio-channel
    uint8_t  rx_slot;       // TDM rx_slot (0 or 1)
    uint16_t reset_gpio;    // active-high TLMM GPIO
    uint16_t int_gpio;      // TLMM IRQ GPIO
    const char *label;
};

// Per-amp I2SCTRL1/2/3 of the stock pipa vendor/firmware/aw882xx_acf.bin (SHA-256 febde010...fac3), music profile,
// by ACF device index, read with aw_acf_find_reg_dde on the host. The values give each amp its own TDM slot.
static const uint16_t kAwStockI2sCtrl[4][3] = {
    { 0x34E8u, 0x3000u, 0x00F6u },
    { 0x38E8u, 0x3111u, 0x00F7u },
    { 0x34E8u, 0x3222u, 0x00F6u },
    { 0x38E8u, 0x3333u, 0x00F7u },
};

// IV2CH TDM8s feedback mode (linux-pipa-patches 0235-ASoC-codecs-aw88261-enable-Pipa-IV2CH-TDM-feedback-slots.patch):
// CFSEL=3 (IV sense), slot-parity CHSEL, TX_SLOTVLD = 2 * slot_num so current+voltage occupy consecutive TDM slots
// (0/1, 2/3, 4/5, 6/7) while playback RX remains on slots 0..3.
#define AW_I2SCTRL1_IV_BASE         0x30E8u
#define AW_I2SCTRL2_TDM8S_IV2CH     0x5000u
#define AW_I2SCTRL3_IV2CH_BASE      0x00FEu

static inline uint16_t aw_iv2ch_i2sctrl1(uint32_t slot_num) {
    return (uint16_t)(AW_I2SCTRL1_IV_BASE | ((slot_num & 1u) ? 0x0800u : 0x0400u));
}

static inline uint16_t aw_iv2ch_i2sctrl2(uint32_t slot_num) {
    uint32_t s = slot_num & 3u;
    return (uint16_t)(AW_I2SCTRL2_TDM8S_IV2CH | ((s * 2u) << 8) | (s << 4) | s);
}

static inline uint16_t aw_iv2ch_i2sctrl3(uint32_t slot_num) {
    return (uint16_t)(AW_I2SCTRL3_IV2CH_BASE | (slot_num & 1u));
}

static const uint16_t kAwIv2chI2sCtrl[4][3] = {
    { 0x34E8u, 0x5000u, 0x00FEu },
    { 0x38E8u, 0x5211u, 0x00FFu },
    { 0x34E8u, 0x5422u, 0x00FEu },
    { 0x38E8u, 0x5633u, 0x00FFu },
};

static const struct aud_amp_desc kPipaAmps[AUD_AMP_COUNT] = {
    { 0u, 1u, 0x36u, 0u, 1u, 144u, 129u, "aw88261_pr" }, // top-right (landscape)
    { 1u, 1u, 0x37u, 1u, 1u,  62u,  67u, "aw88261_sl" }, // bottom-right (landscape)
    { 2u, 3u, 0x34u, 2u, 0u,   6u,   7u, "aw88261_pl" }, // left-1 (landscape)
    { 3u, 3u, 0x35u, 3u, 0u,  78u,  92u, "aw88261_sr" }, // left-2 (landscape)
};

// AW88261 register map and bitfields (Linux mainline sound/soc/codecs/aw88261.h).
#define AW_REG_ID               0x00u
#define AW_REG_SYSST            0x01u
#define AW_REG_SYSINT           0x02u
#define AW_REG_SYSINTM          0x03u
#define AW_REG_SYSCTRL          0x04u
#define AW_REG_SYSCTRL2         0x05u
#define AW_REG_I2SCTRL1         0x06u
#define AW_REG_I2SCTRL2         0x07u
#define AW_REG_I2SCTRL3         0x08u
#define AW_REG_MAX              0x7Fu

#define AW_CHIP_ID_2013         0x2013u
#define AW_CHIP_ID_2113         0x2113u         // AW88261_CHIP_ID
#define AW_SOFT_RESET_VAL       0x55AAu

// SYSST (0x01) bits (aw88261.h lines 137-185).
#define AW_SYSST_PLLS           (1u << 0)       // PLL locked
#define AW_SYSST_OTHS           (1u << 1)       // over-temperature
#define AW_SYSST_OCDS           (1u << 3)       // over-current
#define AW_SYSST_CLKS           (1u << 4)       // clock stable
#define AW_SYSST_NOCLKS         (1u << 5)       // no clock
#define AW_SYSST_SWS            (1u << 8)       // boost switching
#define AW_SYSST_BSTS           (1u << 9)       // boost finished
#define AW_SYSST_BSTOCS         (1u << 11)      // boost over-current
#define AW_SYSST_UVLS           (1u << 14)      // under-voltage
#define AW_SYSST_PLL_CHECK      (AW_SYSST_CLKS | AW_SYSST_PLLS)

// Pipa IIS status check (linux-pipa-patches 0086-ASoC-aw88261-restore-Pipa-codec-quirks.patch):
// PLLS (bit 0) asserted and NOCLKS (bit 5) clear.
static inline int aw_pipa_iis_ok(uint16_t sysst) {
    return ((sysst & AW_SYSST_PLLS) != 0u && (sysst & AW_SYSST_NOCLKS) == 0u) ? 1 : 0;
}

// SYSCTRL (0x04) bits (aw88261.h lines 197-247).
#define AW_SYSCTRL_PWDN         (1u << 0)       // 1 = power down, 0 = working
#define AW_SYSCTRL_AMPPD        (1u << 1)       // 1 = amp power down, 0 = working
#define AW_SYSCTRL_I2SEN        (1u << 6)       // 1 = I2S/TDM enable
#define AW_SYSCTRL_HMUTE        (1u << 8)       // 1 = hard mute, 0 = unmuted
#define AW_SYSCTRL_ULS_HMUTE    (1u << 14)
#define AW_SYSCTRL_ACTIVE_DEF   0x3240u         // verified from pipa aw882xx_acf.bin DDE reg 0x04

// SYSCTRL2 (0x05) volume encoding (aw88261.h lines 249-257, 538-543):
// bits [9:6] = 6 dB coarse steps (each = 48 eighth-dB steps), bits [5:0] = 0.125 dB fine steps (0..47).
#define AW_VOL_MASK             0x03FFu
#define AW_VOL_6DB_SHIFT        6u
#define AW_VOL_STEP_PER_6DB     48u             // 6 * 8 = 48 eighth-dB steps
#define AW_VOL_MUTE_STEPS       720u            // 90 dB * 8 = 720 eighth-dB steps (AW88261_MUTE_VOL)
#define AW_VOL_SAFE_CAP_STEPS   96u             // -12.0 dB safe default attenuation cap (no IV2CH feedback)
#define AW_VOL_IV2CH_CAP_STEPS  24u             // -3.0 dB safe ceiling when IV2CH feedback is active
#define AW_VOL_IV2CH_FULL_STEPS 0u              // 0.0 dB ceiling when IV2CH active and full scale requested

static inline uint32_t aw_safe_cap_steps(int iv2ch_active, int allow_full) {
    if (!iv2ch_active) return AW_VOL_SAFE_CAP_STEPS;
    return allow_full ? AW_VOL_IV2CH_FULL_STEPS : AW_VOL_IV2CH_CAP_STEPS;
}

// Awinic ACF v1.0.0 binary container constants (verified against pipa_firmware/misc/aw882xx_acf.bin).
#define AW_ACF_MAGIC_ID         0x0A15F908u
#define AW_ACF_HDR_SIZE         80u
#define AW_ACF_DDE_SIZE         64u
#define AW_ACF_BIN_HDR_SIZE     64u
#define AW_ACF_DATA_TYPE_REG    4u
#define AW_ACF_PROFILE_MUSIC    0u
#define AW_ACF_CRC8_POLY        0x8Cu

// GENI I2C registers & 400 kHz timing at 19.2 MHz TCXO (shared with BacklightBoard.h; self-contained).
#define AUD_GENI_STATUS         0x040u
#define AUD_GENI_SER_M_CLK_CFG  0x048u
#define AUD_GENI_FW_REVISION_RO 0x068u
#define AUD_GENI_BYTE_GRAN      0x254u
#define AUD_GENI_DMA_MODE_EN    0x258u
#define AUD_GENI_TX_PACK0       0x260u
#define AUD_GENI_TX_PACK1       0x264u
#define AUD_I2C_TX_TRANS_LEN    0x26cu
#define AUD_I2C_RX_TRANS_LEN    0x270u
#define AUD_I2C_SCL_COUNTERS    0x278u
#define AUD_GENI_RX_PACK0       0x284u
#define AUD_GENI_RX_PACK1       0x288u
#define AUD_GENI_M_CMD0         0x600u
#define AUD_GENI_M_CMD_CTRL     0x604u
#define AUD_GENI_M_IRQ_STATUS   0x610u
#define AUD_GENI_M_IRQ_CLEAR    0x618u
#define AUD_GENI_TX_FIFO0       0x700u
// Four 8-bit FIFO vectors, shifting each I2C byte MSB first.
#define AUD_GENI_I2C_PACK_0     0x0007f8feu
#define AUD_GENI_I2C_PACK_1     0x000ffefeu
#define AUD_GENI_RX_FIFO_STATUS  0x804u
#define AUD_GENI_RX_FIFO_WORDS   0x01ffffffu
#define AUD_GENI_RX_FIFO0       0x780u
#define AUD_GENI_PROTO_I2C      3u
#define AUD_I2C_400K_CLK_DIV    2u
#define AUD_I2C_400K_SCL_CNT    ((5u << 20) | (11u << 10) | 22u)

// CoreAudio default stream format & Darwin 26/27 VirtualAudio HAL descriptors for PipaAudioEngine.
// Darwin VirtualAudio.plugin UID/volume/silence-guard patterns informed by oosexgang/hakios-xnu-kernel
// (components/audio/audio_plugin.c & drivers/board/audio.c; APSL-2.0, clean-room BSD-2-Clause-Patent impl).
#define AUD_DEFAULT_RATE_HZ         48000u
#define AUD_DEFAULT_CHANNELS        2u
#define AUD_QUAD_CHANNELS           4u
#define AUD_DEFAULT_BIT_DEPTH       16u
#define AUD_HAL_TIMESTAMP_PERIOD    16384u
#define AUD_HAL_TRANSPORT_BUILTIN   0x626c746eu     // 'bltn' kAudioDeviceTransportTypeBuiltIn
#define AUD_HAL_VOLUME_RANGE_DB     48u             // 48 dB linear-dB CoreAudio scale (16 steps x 3 dB)
#define AUD_HAL_VOLUME_MIN_DB_TENTH (-480)          // -48.0 dB in tenths of dB
#define AUD_HAL_VOLUME_MAX_DB_TENTH 0               // 0.0 dB relative to safe hardware cap
#define AUD_SILENCE_SAMPLE_THRESH   8               // |sample| <= 8 (16-bit PCM) treated as silence
#define AUD_SILENCE_MUTE_FRAMES     (AUD_DEFAULT_RATE_HZ / 2u) // 500 ms continuous silence before auto-mute guard

struct aud_pcm_guard_state {
    uint64_t total_frames;
    uint64_t sound_frames;
    uint64_t silent_streak_frames;
    uint32_t peak_abs;          // 0..32768 peak sample magnitude in current burst
    uint8_t  auto_muted;        // 1 when speaker protection guard muted idle silence
};

static inline void aud_pcm_guard_init(struct aud_pcm_guard_state *g) {
    if (!g) return;
    g->total_frames         = 0ULL;
    g->sound_frames         = 0ULL;
    g->silent_streak_frames = 0ULL;
    g->peak_abs             = 0u;
    g->auto_muted           = 1u;
}

// Inspect a 16-bit PCM buffer for non-silent audio, tracking peak magnitude and idle-silence auto-mute.
// Returns 1 if active sound was detected (amps should be unmuted), 0 if silent (auto_muted set after 500 ms).
static inline int aud_pcm_guard_observe(struct aud_pcm_guard_state *g, const int16_t *samples,
                                        size_t frames, unsigned channels) {
    if (!g || !samples || frames == 0u || channels == 0u) return 0;
    size_t count = frames * (size_t)channels;
    uint32_t local_peak = 0u;
    for (size_t i = 0; i < count; ++i) {
        int32_t s = (int32_t)samples[i];
        uint32_t mag = (s < 0) ? (uint32_t)(-s) : (uint32_t)s;
        if (mag > local_peak) local_peak = mag;
    }
    g->total_frames += (uint64_t)frames;
    if (local_peak > g->peak_abs) g->peak_abs = local_peak;
    if (local_peak > AUD_SILENCE_SAMPLE_THRESH) {
        g->sound_frames += (uint64_t)frames;
        g->silent_streak_frames = 0ULL;
        g->auto_muted = 0u;
        return 1;
    }
    g->silent_streak_frames += (uint64_t)frames;
    if (g->silent_streak_frames >= AUD_SILENCE_MUTE_FRAMES) {
        g->auto_muted = 1u;
    }
    return 0;
}

struct aw_acf_dde_summary {
    uint16_t dev_index;
    uint16_t profile;
    uint32_t data_type;
    uint32_t data_offset;
    uint32_t data_size;
    uint32_t data_crc;
    uint32_t reg_count;
};

static inline uint32_t aud_tlmm_tile(unsigned gpio) {
    // Verified against Linux mainline pinctrl-sm8250.c PINGROUP tiles.
    if (gpio == 32u || gpio == 62u || gpio == 129u) return AUD_TILE_SOUTH;
    if (gpio == 133u || gpio == 134u || gpio == 135u || gpio == 137u || gpio == 144u) return AUD_TILE_WEST;
    return AUD_TILE_NORTH; // GPIOs 4, 5, 6, 7, 67, 78, 92, 119, 120
}

static inline uint32_t aud_tlmm_ctl(unsigned gpio) {
    return aud_tlmm_tile(gpio) + (uint32_t)gpio * AUD_GPIO_STRIDE;
}

static inline uint32_t aud_tlmm_io(unsigned gpio) {
    return aud_tlmm_ctl(gpio) + 4u;
}

static inline uint32_t aud_pin_cfg(unsigned func, unsigned drive_code, unsigned pull, unsigned oe) {
    return (pull & 3u) | ((func & 15u) << 2) | ((drive_code & 7u) << 6) | ((oe ? 1u : 0u) << 9);
}

static inline int aw_is_valid_chip_id(uint16_t id) {
    return (id == AW_CHIP_ID_2113 || id == AW_CHIP_ID_2013) ? 1 : 0;
}

// Convert attenuation in 0.125 dB steps (0 = 0 dB, 720 = -90 dB mute) to AW88261 SYSCTRL2[9:0] value.
static inline uint16_t aw_atten_steps_to_reg(uint32_t steps_eighth_db) {
    if (steps_eighth_db > AW_VOL_MUTE_STEPS) steps_eighth_db = AW_VOL_MUTE_STEPS;
    uint32_t coarse = steps_eighth_db / AW_VOL_STEP_PER_6DB;
    uint32_t fine   = steps_eighth_db % AW_VOL_STEP_PER_6DB;
    return (uint16_t)(((coarse << AW_VOL_6DB_SHIFT) | fine) & AW_VOL_MASK);
}

// Convert AW88261 SYSCTRL2[9:0] value back to attenuation in 0.125 dB steps (aw88261.h REG_VAL_TO_DB).
static inline uint32_t aw_reg_to_atten_steps(uint16_t reg_val) {
    uint32_t v = reg_val & AW_VOL_MASK;
    return ((v >> AW_VOL_6DB_SHIFT) * AW_VOL_STEP_PER_6DB) + (v & 0x3Fu);
}

// Map linear user volume percent (0..100, 100 = loudest) to AW88261 attenuation register with a minimum attenuation floor.
static inline uint16_t aw_percent_to_vol_reg(unsigned percent, uint32_t min_atten_steps) {
    if (percent == 0u) return aw_atten_steps_to_reg(AW_VOL_MUTE_STEPS);
    if (percent > 100u) percent = 100u;
    uint32_t max_atten = AW_VOL_MUTE_STEPS;
    if (min_atten_steps >= max_atten) return aw_atten_steps_to_reg(max_atten);
    uint32_t span = max_atten - min_atten_steps;
    uint32_t atten = min_atten_steps + ((100u - percent) * span + 50u) / 100u;
    return aw_atten_steps_to_reg(atten);
}

// Convert CoreAudio linear-dB volume in tenths of dB ([-480..0], <= -480 = mute) to AW88261 SYSCTRL2[9:0]
// attenuation register while strictly respecting `min_atten_steps` (e.g. AW_VOL_SAFE_CAP_STEPS = -12.0 dB).
static inline uint16_t aw_db_tenths_to_vol_reg(int32_t db_tenths, uint32_t min_atten_steps) {
    if (db_tenths <= AUD_HAL_VOLUME_MIN_DB_TENTH) {
        return aw_atten_steps_to_reg(AW_VOL_MUTE_STEPS);
    }
    if (db_tenths > AUD_HAL_VOLUME_MAX_DB_TENTH) {
        db_tenths = AUD_HAL_VOLUME_MAX_DB_TENTH;
    }
    // Each dB = 8 eighth-dB steps -> (-db_tenths * 8 + 5) / 10
    uint32_t rel_steps = ((uint32_t)(-db_tenths) * 8u + 5u) / 10u;
    uint32_t total = min_atten_steps + rel_steps;
    if (total > AW_VOL_MUTE_STEPS) total = AW_VOL_MUTE_STEPS;
    return aw_atten_steps_to_reg(total);
}

// Convert CoreAudio milli-scalar (0..1000; 0 = silence, 1000 = 0 dB) to tenths of dB over the 48 dB curve.
static inline int32_t aud_hal_milli_scalar_to_db_tenths(uint32_t milli_scalar) {
    if (milli_scalar == 0u) return AUD_HAL_VOLUME_MIN_DB_TENTH;
    if (milli_scalar >= 1000u) return AUD_HAL_VOLUME_MAX_DB_TENTH;
    int32_t drop = (int32_t)(((1000u - milli_scalar) * (AUD_HAL_VOLUME_RANGE_DB * 10u) + 500u) / 1000u);
    return -drop;
}

// Reflected CRC-8 (polynomial 0x8C, init 0x00) used by Awinic ACF v1.0.0 DDE chunks.
static inline uint8_t aw_acf_crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0u;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8u; ++b) {
            if (crc & 1u) crc = (uint8_t)((crc >> 1) ^ AW_ACF_CRC8_POLY);
            else crc = (uint8_t)(crc >> 1);
        }
    }
    return crc;
}

static inline uint32_t aud_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint16_t aud_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

// Locate and validate a register-table DDE inside an aw882xx_acf.bin buffer for (dev_index, profile).
// Verifies ACF magic, DDE bounds, CRC-8, BIN_HDR byte-sum checksum, and reg_count bounds. Returns 0 on success.
static inline int aw_acf_find_reg_dde(const uint8_t *acf, size_t acf_len, uint16_t dev_index,
                                      uint16_t profile, struct aw_acf_dde_summary *out) {
    if (!acf || !out || acf_len < AW_ACF_HDR_SIZE) return -1;
    if (aud_le32(acf + 0) != AW_ACF_MAGIC_ID) return -2;
    uint32_t dde_num = aud_le32(acf + 56);
    uint32_t hdr_sz  = aud_le32(acf + 60);
    if (hdr_sz < AW_ACF_HDR_SIZE || dde_num == 0u || dde_num > 256u) return -3;
    if ((size_t)hdr_sz + (size_t)dde_num * AW_ACF_DDE_SIZE > acf_len) return -4;

    for (uint32_t i = 0; i < dde_num; ++i) {
        const uint8_t *d = acf + hdr_sz + (size_t)i * AW_ACF_DDE_SIZE;
        uint16_t d_idx  = aud_le16(d + 20);
        uint16_t d_prof = aud_le16(d + 26);
        uint32_t dtype  = aud_le32(d + 28);
        uint32_t dsize  = aud_le32(d + 32);
        uint32_t doff   = aud_le32(d + 36);
        uint32_t dcrc   = aud_le32(d + 40);
        if (d_idx != dev_index || d_prof != profile || dtype != AW_ACF_DATA_TYPE_REG) continue;
        if (dsize < AW_ACF_BIN_HDR_SIZE || (size_t)doff + (size_t)dsize > acf_len) return -5;

        const uint8_t *chunk = acf + doff;
        if ((uint32_t)aw_acf_crc8(chunk, dsize) != (dcrc & 0xFFu)) return -6;

        uint32_t expected_sum = aud_le32(chunk + 0);
        uint32_t calc_sum = 0u;
        for (uint32_t k = 4u; k < dsize; ++k) calc_sum += chunk[k];
        if (calc_sum != expected_sum) return -7;

        uint32_t reg_num = aud_le32(chunk + 60);
        if (reg_num == 0u || AW_ACF_BIN_HDR_SIZE + (size_t)reg_num * 4u > dsize) return -8;

        out->dev_index   = d_idx;
        out->profile     = d_prof;
        out->data_type   = dtype;
        out->data_offset = doff;
        out->data_size   = dsize;
        out->data_crc    = dcrc;
        out->reg_count   = reg_num;
        return 0;
    }
    return -9;
}

#endif
