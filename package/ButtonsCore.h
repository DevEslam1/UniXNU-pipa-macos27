// SPDX-License-Identifier: BSD-2-Clause-Patent
// pipa's three keys and the pure decoding around them, for Buttons.c; host-tested by ButtonsTests.c. Sources: the tablet's
// device tree (uefi-pipa Resources/DTBs/pipa.dts) and Linux's pm8941-pwrkey.c / pinctrl-spmi-gpio.c.
//   power       PM8150 (SID 0) PON at 0x800, pon-type 0 "kpdpwr" (KEY_POWER): PON_RT_STS 0x810 bit 0, set while pressed
//   volume down the same PON, pon-type 1 "resin" (KEY_VOLUMEDOWN): PON_RT_STS bit 1, set while pressed
//   volume up   gpio_keys vol_up = PM8150 GPIO6 (pinctrl@c000, peripheral 0xc5), active low with a pull-up (key_vol_up_default):
//               its RT_STS 0xc510 bit 0 is the input level, 0 while pressed
// The mask is NativeHidInput's report 2 (Consumer): bit 1 Power, bit 2 Volume Increment, bit 3 Volume Decrement.
#ifndef PIPA_BUTTONS_CORE_H
#define PIPA_BUTTONS_CORE_H
#include <stdint.h>

#define BTN_PON_PPID 0x008u
#define BTN_GPIO6_PPID 0x0c5u
#define BTN_RT_STS 0x10u
#define BTN_PON_KPDPWR (1u << 0)
#define BTN_PON_RESIN (1u << 1)
#define BTN_GPIO_IN (1u << 0)
// PMIC GPIO configuration registers (pinctrl-spmi-gpio.c), logged once to show whether the firmware left GPIO6 an input.
#define BTN_GPIO_TYPE 0x04u                // 0x10 = GPIO
#define BTN_GPIO_SUBTYPE 0x05u
#define BTN_GPIO_MODE_CTL 0x40u            // bits 6:4 (LV/MV) mode, 0 = digital input
#define BTN_GPIO_DIG_PULL 0x42u            // 0 = 30 uA pull-up
#define BTN_GPIO_EN_CTL 0x46u              // bit 7 enable

#define BTN_POWER (1u << 1)
#define BTN_VOLUME_UP (1u << 2)
#define BTN_VOLUME_DOWN (1u << 3)

static inline uint32_t buttons_mask(uint8_t pon_rt_sts, uint8_t gpio6_rt_sts) {
    return ((pon_rt_sts & BTN_PON_KPDPWR) ? BTN_POWER : 0) | ((pon_rt_sts & BTN_PON_RESIN) ? BTN_VOLUME_DOWN : 0) |
           ((gpio6_rt_sts & BTN_GPIO_IN) ? 0 : BTN_VOLUME_UP);
}

// A new mask counts once it has been read the same `samples` times in a row (the DT's debounce: 15 ms for volume up; the PON
// debounces its own keys in hardware). Returns 1 when the stable mask changed.
struct buttons_debounce {uint32_t stable, candidate; unsigned seen;};
static inline int buttons_debounce_step(struct buttons_debounce *d, uint32_t mask, unsigned samples) {
    if (mask != d->candidate) {d->candidate = mask; d->seen = 1;}
    else if (d->seen < samples) ++d->seen;
    if (d->seen >= samples && d->candidate != d->stable) {d->stable = d->candidate; return 1;}
    return 0;
}

// Default ON (0 bytes in kernel_args) with explicit `pipa-buttons=0` kill-switch; `pipa-buttons=1` remains compatible.
static inline int buttons_default_enabled(int has_explicit, unsigned explicit_val) {
    return has_explicit ? (explicit_val != 0u) : 1;
}

// Adaptive button SPMI polling cadence:
//   - 10 ms while any key is held/debouncing (or synthetic power-at active)
//   - 40 ms when released and stable (polling mode: 100 Hz -> 25 Hz)
//   - 250 ms when released, stable, and SPMI IRQ wake hook is attached (4 Hz safety backstop)
#define BTN_POLL_ACTIVE_MS   10u
#define BTN_POLL_IDLE_MS     40u
#define BTN_POLL_IRQ_IDLE_MS 250u

static inline unsigned buttons_poll_interval_ms_ex(const struct buttons_debounce *d,
                                                   unsigned power_at_pending,
                                                   unsigned irq_attached) {
    if (power_at_pending || !d) return BTN_POLL_ACTIVE_MS;
    if (d->stable != 0u || d->candidate != d->stable) return BTN_POLL_ACTIVE_MS;
    return irq_attached ? BTN_POLL_IRQ_IDLE_MS : BTN_POLL_IDLE_MS;
}

static inline unsigned buttons_poll_interval_ms(const struct buttons_debounce *d, unsigned power_at_pending) {
    return buttons_poll_interval_ms_ex(d, power_at_pending, 0u);
}

// Event classification for press, release, long-press, and Power+VolDown combo.
#define BTN_LONG_PRESS_MS 700u

enum btn_event_kind {
    BTN_EVT_NONE = 0,
    BTN_EVT_PRESS = 1,
    BTN_EVT_RELEASE = 2,
    BTN_EVT_LONG_PRESS = 3,
    BTN_EVT_COMBO_RESET = 4,
};

struct btn_classifier {
    uint32_t last_mask;
    uint32_t press_ms;
    uint8_t  long_fired;
    uint8_t  wake_pending;
};

static inline enum btn_event_kind buttons_classify_event(struct btn_classifier *c,
                                                         uint32_t new_mask,
                                                         uint32_t dt_ms) {
    if (!c) return BTN_EVT_NONE;
    if (new_mask != c->last_mask) {
        uint32_t prev = c->last_mask;
        c->last_mask = new_mask;
        c->press_ms = 0u;
        c->long_fired = 0u;
        if (new_mask == 0u) {
            c->wake_pending = 0u;
            return BTN_EVT_RELEASE;
        }
        if ((new_mask & BTN_POWER) != 0u) {
            c->wake_pending = 1u;
        }
        if ((new_mask & (BTN_POWER | BTN_VOLUME_DOWN)) == (BTN_POWER | BTN_VOLUME_DOWN)) {
            return BTN_EVT_COMBO_RESET;
        }
        return (new_mask & ~prev) ? BTN_EVT_PRESS : BTN_EVT_RELEASE;
    }
    if (new_mask != 0u) {
        if (c->press_ms < 0xFFFFFFFFu - dt_ms) c->press_ms += dt_ms;
        if (!c->long_fired && c->press_ms >= BTN_LONG_PRESS_MS) {
            c->long_fired = 1u;
            if ((new_mask & (BTN_POWER | BTN_VOLUME_DOWN)) == (BTN_POWER | BTN_VOLUME_DOWN)) {
                return BTN_EVT_COMBO_RESET;
            }
            return BTN_EVT_LONG_PRESS;
        }
    }
    return BTN_EVT_NONE;
}

#endif
