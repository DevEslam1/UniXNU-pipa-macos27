// Host test for pipa's TouchBoard.h helpers and the SMMU pass-through plan against values read on the tablet or computed by hand
// from the cited Linux tables. cc -std=c11 -Wall -Wextra -Werror package/TouchBoardTests.c && ./a.out
#include "TouchBoard.h"
#include "SmmuBypass.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(c) do{if(!(c)){printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);exit(1);}}while(0)

// The apps SMMU as NativeUfs's survey read it on pipa (2026-10-23): IDR0 0x4c017e57 (87 stream-match groups), IDR1 0x6000004a (74
// context banks, 128 global pages), IDR2 0x00005111; UEFI's UFS streams 0xe0 -> bank 3 and 0x4e0 -> bank 2 among 7 valid groups.
struct fake {uint32_t reg[0x100000 / 4]; unsigned writes;};
static uint32_t frd(void *c, unsigned o) {return ((struct fake *)c)->reg[o / 4];}
static void fwr(void *c, unsigned o, uint32_t v) {((struct fake *)c)->reg[o / 4] = v; ((struct fake *)c)->writes++;}
static struct fake f;
static void pipa_smmu(void) {
    memset(&f, 0, sizeof f);
    f.reg[0x20 / 4] = 0x4c017e57; f.reg[0x24 / 4] = 0x6000004a; f.reg[0x28 / 4] = 0x00005111;
    static const uint32_t smr[7] = {0x80000c00, 0x80000c01, 0x800004e0, 0x800000e0, 0x80001000, 0x80001001, 0x80001002};
    static const uint32_t s2cr[7] = {0, 1, 2, 3, 4, 5, 6};
    for (unsigned i = 0; i < 7; ++i) {f.reg[0x800 / 4 + i] = smr[i]; f.reg[0xc00 / 4 + i] = s2cr[i];}
    for (unsigned b = 0; b < 7; ++b) {f.reg[0x1000 / 4 + b] = 0x1f000; f.reg[0x1800 / 4 + b] = 1; f.reg[(128 + b) * 1024] = 0x009f00e0;}
}

int main(void) {
    // TLMM: the SPI pins in the north tile, the attention line in the south one (pinctrl-sm8250.c PINGROUP tiles).
    CHECK(TB_TLMM_BASE + tb_tlmm_ctl(8) == 0x0f908000ULL && TB_TLMM_BASE + tb_tlmm_ctl(11) == 0x0f90b000ULL);
    CHECK(TB_TLMM_BASE + tb_tlmm_ctl(TB_GPIO_IRQ) == 0x0f527000ULL && TB_TLMM_BASE + tb_tlmm_io(TB_GPIO_IRQ) == 0x0f527004ULL);
    CHECK(TB_TLMM_SUMMARY_INTID == 240u && TB_TLMM_CFG_RISE_POLL == 0x16u && TB_TLMM_CFG_RISE_IRQ == 0x77u);
    CHECK(tb_pin_cfg(TB_FUNC_QUP4, TB_DRIVE_6MA) == ((1u << 2) | (2u << 6)));
    // Clock sources: 100 MHz = GPLL0 main / 6 (hid 11), 75 MHz = GPLL0 even / 4 (src 6, hid 7), 19.2 MHz = TCXO,
    // 7.3728 MHz = even * 384 / 15625 (dual-edge M/N mode 2).
    CHECK(tb_dfs_level_hz((1u << 8) | 11, 0, 0) == 100000000ULL);
    CHECK(tb_dfs_level_hz((6u << 8) | 7, 0, 0) == 75000000ULL);
    CHECK(tb_dfs_level_hz(0, 0, 0) == 19200000ULL);
    CHECK(tb_dfs_level_hz((6u << 8) | (2u << 12), 384, (~(15625u - 384u)) & 0xffff) == 7372800ULL);
    // 9.6 MHz (the DT's rate) from TCXO / 2 with oversampling 1; 19.2 MHz from TCXO / 1.
    const uint64_t levels[8] = {19200000, 32000000, 48000000, 64000000, 75000000, 80000000, 96000000, 100000000};
    struct tb_clock_choice c = {0};
    CHECK(!tb_choose_clock(levels, 8, 1, TB_SPI_DEFAULT_HZ, &c) && c.actual_hz == 9600000 && c.level == 0 && c.div == 2);
    CHECK(!tb_choose_clock(levels, 8, 1, TB_SPI_MAX_HZ, &c) && c.actual_hz == 19200000 && c.div == 1);
    // The QUP wrapper's stream on pipa's SMMU: a fresh group (the first unused, 7) on the top bank (73), and a second plan finds it.
    pipa_smmu();
    struct smmu_io io = {&f, frd, fwr};
    struct smmu_plan p = smmu_plan_bypass(&io, TB_QUP_SMMU_SID, 0x1ffc20000ULL, 0x20000);
    CHECK(!p.error && p.slot == 7 && p.bank == 73 && p.pages == 128 && !p.reuse);
    CHECK(!smmu_configure_bypass(&io, &p, TB_QUP_SMMU_SID));
    CHECK(f.reg[0x800 / 4 + 7] == (0x80000000u | TB_QUP_SMMU_SID) && f.reg[0xc00 / 4 + 7] == 73);
    CHECK(f.reg[0x1000 / 4 + 73] == 0x10000 && f.reg[0x1800 / 4 + 73] == 1 && f.reg[(128 + 73) * 1024] == 0);
    // UEFI's UFS mappings are left alone.
    CHECK(f.reg[0x800 / 4 + 3] == 0x800000e0 && f.reg[0xc00 / 4 + 3] == 3 && f.reg[0x800 / 4 + 2] == 0x800004e0);
    p = smmu_plan_bypass(&io, TB_QUP_SMMU_SID, 0x1ffc20000ULL, 0x20000);
    CHECK(!p.error && p.reuse && p.slot == 7);
    // XNU's memory on pipa ends at 0x980000000 + 0x80000000: inside the 36-bit width; beyond it is refused.
    CHECK(smmu_plan_bypass(&io, TB_QUP_SMMU_SID, 1ULL << 36, 0x1000).error);
    // Panel-maker detection via GPIO 30 NORTH (0019/0020): LOW = CSOT 0x36, HIGH = Tianma 0x42.
    CHECK(TB_GPIO_PANEL_ID == 30u);
    CHECK(tb_panel_maker_from_gpio30(0u) == TB_PANEL_MAKER_CSOT);
    CHECK(tb_panel_maker_from_gpio30(1u) == TB_PANEL_MAKER_TIANMA);
    // Runtime FW selection falls back cleanly to Tianma when CSOT blob is absent.
    {
        static const uint8_t tm_fw[4] = {1, 2, 3, 4};
        static const uint8_t csot_fw[4] = {5, 6, 7, 8};
        const uint8_t *sel = NULL;
        uint32_t sz = 0;
        int is_csot = 0;
        CHECK(tb_select_fw_blob(TB_PANEL_MAKER_CSOT, tm_fw, sizeof tm_fw, NULL, 0, &sel, &sz, &is_csot) == 0 &&
              sel == tm_fw && sz == sizeof tm_fw && is_csot == 0);
        CHECK(tb_select_fw_blob(TB_PANEL_MAKER_CSOT, tm_fw, sizeof tm_fw, csot_fw, sizeof csot_fw, &sel, &sz, &is_csot) == 0 &&
              sel == csot_fw && sz == sizeof csot_fw && is_csot == 1);
        CHECK(tb_select_fw_blob(TB_PANEL_MAKER_TIANMA, tm_fw, sizeof tm_fw, csot_fw, sizeof csot_fw, &sel, &sz, &is_csot) == 0 &&
              sel == tm_fw && sz == sizeof tm_fw && is_csot == 0);
    }
    // Rate-limited IRQ recovery exponential backoff capped at TB_TLMM_IRQ_RECOVER_MAX_MS.
    CHECK(tb_irq_recover_delay_ms(0u) == 5000u);
    CHECK(tb_irq_recover_delay_ms(1u) == 10000u);
    CHECK(tb_irq_recover_delay_ms(2u) == 20000u);
    CHECK(tb_irq_recover_delay_ms(3u) == 40000u);
    CHECK(tb_irq_recover_delay_ms(4u) == TB_TLMM_IRQ_RECOVER_MAX_MS);
    CHECK(tb_irq_recover_delay_ms(10u) == TB_TLMM_IRQ_RECOVER_MAX_MS);
    // 10-finger Multi-Touch HID report builder & contact state table.
    {
        struct pipa_mt_state st;
        pipa_mt_state_init(&st);
        struct pipa_mt_frame fr;
        struct pipa_mt_hid_report rep;
        memset(&fr, 0, sizeof fr);
        fr.scan_time = 0x2345u;
        fr.count = PIPA_MT_MAX_CONTACTS;
        for (unsigned i = 0; i < PIPA_MT_MAX_CONTACTS; ++i) {
            fr.contacts[i].active = 1u;
            fr.contacts[i].id = (uint8_t)(i + 1u);
            fr.contacts[i].x = (uint16_t)(i * 1000u);
            fr.contacts[i].y = (uint16_t)(i * 500u + 100u);
        }
        CHECK(pipa_mt_build_hid_report(&st, &fr, &rep) == PIPA_MT_MAX_CONTACTS);
        CHECK(rep.report_id == PIPA_MT_REPORT_ID && rep.contact_count == PIPA_MT_MAX_CONTACTS);
        CHECK(rep.scan_time == 0x2345u);
        CHECK(rep.slots[0].flags == (PIPA_MT_TIP_SWITCH | PIPA_MT_IN_RANGE) && rep.slots[0].contact_id == 1u);
        CHECK(rep.slots[9].contact_id == 10u && rep.slots[9].x == 9000u && rep.slots[9].y == 4600u);

        // Lift finger 2, keep only finger 1 -> slot 0 active, slot 1 lifted at last coords.
        memset(&fr, 0, sizeof fr);
        fr.scan_time = 0x2346u;
        fr.count = 1u;
        fr.contacts[0].active = 1u;
        fr.contacts[0].id = 1u;
        fr.contacts[0].x = 50u;
        fr.contacts[0].y = 120u;
        CHECK(pipa_mt_build_hid_report(&st, &fr, &rep) == PIPA_MT_MAX_CONTACTS);
        CHECK(rep.slots[0].flags == (PIPA_MT_TIP_SWITCH | PIPA_MT_IN_RANGE) && rep.slots[0].contact_id == 1u);
        CHECK(rep.slots[1].flags == PIPA_MT_IN_RANGE && rep.slots[1].contact_id == 2u && rep.slots[1].x == 1000u && rep.slots[1].y == 600u);

        // 62-byte screen report builder round-trip.
        uint8_t buf62[1u + PIPA_MT_MAX_CONTACTS * 6u + 1u];
        int ids[2] = {3, 4}, xs[2] = {15240, 30480}, ys[2] = {10160, 20320};
        pipa_mt_state_init(&st);
        CHECK(pipa_mt_build_screen_report62(&st, 2u, ids, xs, ys, 30480, 20320, buf62) == 2u);
        CHECK(buf62[0] == PIPA_MT_REPORT_ID && buf62[61] == 2u);
        CHECK(buf62[1] == (PIPA_MT_TIP_SWITCH | PIPA_MT_IN_RANGE) && buf62[2] == 3u);
        uint16_t rx1 = (uint16_t)buf62[9] | ((uint16_t)buf62[10] << 8);
        CHECK(rx1 == PIPA_MT_HID_MAX_COORD);
    }
    // Dynamic CSOT vs Tianma panel/touch firmware selector (touch_select_panel_firmware).
    {
        static const uint8_t tm_fw[4] = {1, 2, 3, 4};
        static const uint8_t csot_fw[4] = {5, 6, 7, 8};
        uint8_t maker = 0;
        const uint8_t *sel = NULL;
        uint32_t sz = 0;
        int is_csot = 0;
        CHECK(touch_select_panel_firmware(0u, tm_fw, sizeof tm_fw, csot_fw, sizeof csot_fw, &maker, &sel, &sz, &is_csot) == 0);
        CHECK(maker == TB_PANEL_MAKER_CSOT && sel == csot_fw && is_csot == 1);
        CHECK(touch_select_panel_firmware(1u, tm_fw, sizeof tm_fw, csot_fw, sizeof csot_fw, &maker, &sel, &sz, &is_csot) == 0);
        CHECK(maker == TB_PANEL_MAKER_TIANMA && sel == tm_fw && is_csot == 0);
    }
    // CSOT right-half Slave-IC Y-inversion fix + landscape/portrait rotation transform.
    {
        int32_t ox = 0, oy = 0, omx = 0, omy = 0;
        CHECK(tb_sanitize_rotation(0u) == 0u);
        CHECK(tb_sanitize_rotation(90u) == 90u);
        CHECK(tb_sanitize_rotation(180u) == 180u);
        CHECK(tb_sanitize_rotation(270u) == 270u);
        CHECK(tb_sanitize_rotation(45u) == 0u);

        // Portrait (0 deg) with CSOT right-half fix: left half untouched, right half Y flipped.
        tb_normalize_point(3000, 2000, 18000, 28800, 1, 0u, &ox, &oy, &omx, &omy);
        CHECK(ox == 3000 && oy == 2000 && omx == 18000 && omy == 28800);
        tb_normalize_point(12000, 2000, 18000, 28800, 1, 0u, &ox, &oy, &omx, &omy);
        CHECK(ox == 12000 && oy == 26800 && omx == 18000 && omy == 28800);

        // Standard Xiaomi Pad 6 landscape (270 deg CW / 90 deg CCW):
        // Physical top-right (18000, 0) -> desktop top-left (0, 0)
        tb_normalize_point(18000, 0, 18000, 28800, 0, 270u, &ox, &oy, &omx, &omy);
        CHECK(ox == 0 && oy == 0 && omx == 28800 && omy == 18000);
        // Physical bottom-right (18000, 28800) -> desktop top-right (28800, 0)
        tb_normalize_point(18000, 28800, 18000, 28800, 0, 270u, &ox, &oy, &omx, &omy);
        CHECK(ox == 28800 && oy == 0 && omx == 28800 && omy == 18000);
        // Physical bottom-left (0, 28800) -> desktop bottom-right (28800, 18000)
        tb_normalize_point(0, 28800, 18000, 28800, 0, 270u, &ox, &oy, &omx, &omy);
        CHECK(ox == 28800 && oy == 18000 && omx == 28800 && omy == 18000);
        // Physical top-left (0, 0) -> desktop bottom-left (0, 18000)
        tb_normalize_point(0, 0, 18000, 28800, 0, 270u, &ox, &oy, &omx, &omy);
        CHECK(ox == 0 && oy == 18000 && omx == 28800 && omy == 18000);

        // Combined CSOT right-half fix + 270 deg landscape:
        // Touching desktop top-left (physically right-half top: raw x=15000, raw y=28800 inverted by CSOT slave IC)
        // un-inverts y -> 0, then 270 deg rotates -> (0, 3000) near desktop top-left!
        tb_normalize_point(15000, 28800, 18000, 28800, 1, 270u, &ox, &oy, &omx, &omy);
        CHECK(ox == 0 && oy == 3000 && omx == 28800 && omy == 18000);

        // Reverse landscape (90 deg CW): physical top-left (0, 0) -> desktop top-right (28800, 0)
        tb_normalize_point(0, 0, 18000, 28800, 0, 90u, &ox, &oy, &omx, &omy);
        CHECK(ox == 28800 && oy == 0 && omx == 28800 && omy == 18000);
    }
    puts("PASS: pipa touch board (TLMM tiles, clocks, SMMU pass-through, panel-ID FW select, 10F MT HID, IRQ recovery, CSOT+rot)");
    return 0;
}
