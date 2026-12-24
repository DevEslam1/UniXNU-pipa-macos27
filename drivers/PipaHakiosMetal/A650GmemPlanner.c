// SPDX-License-Identifier: MIT
// Adreno 650 (a6xx_gen3, 1152 KiB GMEM, 3 CCUs, 96x16 tiles) GMEM/VSC/Dirty-Rect/LRZ planner.
#include "A650GmemPlanner.h"
#include <string.h>

static inline uint32_t align_up(uint32_t v, uint32_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

int a650_gmem_plan_pass(const a650_gmem_pass_desc_t *desc, a650_gmem_plan_t *plan_out) {
    if (!desc || !plan_out || desc->fb_width == 0u || desc->fb_height == 0u) return -22;
    if (desc->color_cpp != 4u && desc->color_cpp != 8u) return -22;
    uint32_t samples = (desc->msaa_samples == 4u) ? 4u : 1u;

    memset(plan_out, 0, sizeof(*plan_out));

    /* Trivial 0-draw or 1-draw non-MSAA full-clear blit -> Sysmem is faster (zero bin overhead). */
    if (desc->draw_count == 0u || (desc->draw_count == 1u && samples == 1u && desc->depth_cpp == 0u)) {
        plan_out->use_gmem = 0u;
        return 0;
    }

    const uint32_t bytes_per_px = (desc->color_cpp + desc->depth_cpp) * samples;
    /* Reserve 64 KiB CCU cache headroom inside 1152 KiB GMEM (effective 1088 KiB). */
    const uint32_t gmem_budget = A650_GMEM_TOTAL_BYTES - 0x10000u;

    /* Start with full framebuffer aligned to 96x16 and shrink until it fits GMEM budget. */
    uint32_t bw = align_up(desc->fb_width, A650_TILE_ALIGN_W);
    uint32_t bh = align_up(desc->fb_height, A650_TILE_ALIGN_H);
    while (bw > A650_TILE_MAX_W || bh > A650_TILE_MAX_H ||
           (uint64_t)bw * (uint64_t)bh * (uint64_t)bytes_per_px > gmem_budget) {
        if (bw > A650_TILE_ALIGN_W && bw >= bh) {
            bw = align_up(bw / 2u, A650_TILE_ALIGN_W);
        } else if (bh > A650_TILE_ALIGN_H) {
            bh = align_up(bh / 2u, A650_TILE_ALIGN_H);
        } else {
            break;
        }
    }

    uint32_t color_bytes = align_up(bw * bh * desc->color_cpp * samples, A650_GMEM_COLOR_OFFSET_ALIGN);
    uint32_t depth_bytes = desc->depth_cpp
                               ? align_up(bw * bh * desc->depth_cpp * samples, A650_GMEM_COLOR_OFFSET_ALIGN)
                               : 0u;
    if (color_bytes + depth_bytes > gmem_budget) {
        plan_out->use_gmem = 0u;
        return 0;
    }

    plan_out->use_gmem = 1u;
    plan_out->bin_w = bw;
    plan_out->bin_h = bh;
    plan_out->nbins_x = (desc->fb_width + bw - 1u) / bw;
    plan_out->nbins_y = (desc->fb_height + bh - 1u) / bh;
    plan_out->color_gmem_base = 0u;
    plan_out->depth_gmem_base = desc->depth_cpp ? color_bytes : 0u;
    plan_out->gmem_used_bytes = color_bytes + depth_bytes;

    /* Dirty-rect tile clipping: only bin/resolve tiles touched by dirty_rect! */
    uint32_t fx = 0u, fy = 0u;
    uint32_t lx = plan_out->nbins_x - 1u;
    uint32_t ly = plan_out->nbins_y - 1u;
    if (desc->has_dirty_rect && desc->dirty_rect.w > 0u && desc->dirty_rect.h > 0u) {
        uint32_t x0 = desc->dirty_rect.x;
        uint32_t y0 = desc->dirty_rect.y;
        uint32_t x1 = x0 + desc->dirty_rect.w - 1u;
        uint32_t y1 = y0 + desc->dirty_rect.h - 1u;
        if (x1 >= desc->fb_width) x1 = desc->fb_width - 1u;
        if (y1 >= desc->fb_height) y1 = desc->fb_height - 1u;
        if (x0 <= x1 && y0 <= y1) {
            fx = x0 / bw;
            fy = y0 / bh;
            lx = x1 / bw;
            ly = y1 / bh;
            plan_out->partial_resolve = (fx > 0u || fy > 0u || lx < plan_out->nbins_x - 1u || ly < plan_out->nbins_y - 1u) ? 1u : 0u;
        }
    }
    plan_out->first_bin_x = fx;
    plan_out->last_bin_x = lx;
    plan_out->first_bin_y = fy;
    plan_out->last_bin_y = ly;
    plan_out->active_tile_count = (lx - fx + 1u) * (ly - fy + 1u);

    /* Enable VSC when >= 2 active tiles and >= 4 draws; enable LRZ when depth buffer present. */
    plan_out->use_vsc = (plan_out->active_tile_count >= 2u && desc->draw_count >= 4u) ? 1u : 0u;
    plan_out->vsc_buffer_bytes = plan_out->use_vsc ? (A650_VSC_PIPES_MAX * 4096u) : 0u;
    plan_out->use_lrz = (desc->allow_lrz && desc->depth_cpp > 0u && desc->draw_count >= 2u) ? 1u : 0u;
    return 0;
}
