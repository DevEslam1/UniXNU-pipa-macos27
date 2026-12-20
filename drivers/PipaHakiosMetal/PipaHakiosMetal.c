// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// Adreno 650 Direct Metal Runtime (`PipaHakiosMetal`) implementation.
// Ported from HakiOS `hakios-metal` (MIT) to Qualcomm Adreno 650 (a6xx_gen3, chip_id 0x06050002).
#include "PipaHakiosMetal.h"
#include "../../package/HakiosMetalBridgeBoard.h"

#include <string.h>

static int hm_query_param(pipa_hm_device_t *dev, uint32_t param, uint64_t *val_out) {
    hmb_param_req_t req;
    memset(&req, 0, sizeof(req));
    req.pipe = 1u;
    req.param = param;
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GET_PARAM, &req, sizeof(req));
    if (rc == 0) *val_out = req.value;
    return rc;
}

int pipa_hm_validate_pm4(const uint32_t *words, uint32_t count, pipa_hm_pm4_stats_t *stats_out) {
    if (!words || count == 0u || count > A650_PM4_MAX_IB_WORDS) return -22;
    pipa_hm_pm4_stats_t st;
    memset(&st, 0, sizeof(st));

    uint32_t i = 0u;
    while (i < count) {
        a650_pm4_decoded_t hdr = a650_pm4_decode(words[i]);
        if (hdr.kind == A650_PM4_BAD) {
            st.bad_header_offset = i;
            if (stats_out) *stats_out = st;
            return -22;
        }
        if (i + 1u + hdr.count > count) {
            st.bad_header_offset = i;
            if (stats_out) *stats_out = st;
            return -22;
        }
        st.packets_total++;
        if (hdr.kind == A650_PM4_TYPE4) {
            st.type4_packets++;
            for (uint32_t k = 0u; k < hdr.count; ++k) {
                uint32_t reg = hdr.reg + k;
                if (reg == A650_REG_SP_CS_CNTL_0_GEN4_ONLY || reg == A650_REG_SP_CS_CNTL_1_GEN4_ONLY) {
                    st.gen4_lpac_violations++;
                }
                if (reg == A650_REG_RB_CCU_CNTL) st.ccu_cntl_writes++;
                for (uint32_t m = 0u; m < A650_MAGIC_REG_COUNT; ++m) {
                    if (reg == a650_magic_regs[m].reg) st.magic_regs_written++;
                }
            }
        } else {
            st.type7_packets++;
            if (hdr.opcode == A650_CP_EXEC_CS) st.compute_dispatches++;
            else if (hdr.opcode == A650_CP_MEMCPY) st.memcpys++;
            else if (hdr.opcode == A650_CP_MEM_WRITE) st.mem_writes++;
            else if (hdr.opcode == A650_CP_EVENT_WRITE && hdr.count >= 1u) {
                if ((words[i + 1u] & (1u << 31)) != 0u) st.timestamp_bit_violations++;
                if (hdr.count == 4u) st.events_ts++;
            }
        }
        i += 1u + hdr.count;
    }

    if (stats_out) *stats_out = st;
    if (st.gen4_lpac_violations != 0u || st.timestamp_bit_violations != 0u) return -22;
    return 0;
}

int pipa_hm_device_open(pipa_hm_device_t *dev, const pipa_hm_transport_t *transport) {
    if (!dev || !transport || !transport->call) return -22;
    memset(dev, 0, sizeof(*dev));
    dev->transport = *transport;

    uint64_t v = 0ULL;
    int rc = hm_query_param(dev, HMB_PARAM_CHIP_ID, &v);
    if (rc != 0) return rc;
    if ((uint32_t)v != A650_CHIP_ID) return -19;  // ENODEV: require verified Adreno 650
    dev->chip_id = (uint32_t)v;

    if ((rc = hm_query_param(dev, HMB_PARAM_GPU_ID, &v)) != 0) return rc;
    dev->gpu_id = (uint32_t)v;
    if ((rc = hm_query_param(dev, HMB_PARAM_GMEM_SIZE, &v)) != 0) return rc;
    dev->gmem_size = (uint32_t)v;
    if ((rc = hm_query_param(dev, HMB_PARAM_MAX_FREQ, &v)) != 0) return rc;
    dev->max_freq_hz = (uint32_t)v;
    if ((rc = hm_query_param(dev, HMB_PARAM_HIGHEST_BANK_BIT, &v)) != 0) return rc;
    dev->highest_bank_bit = (uint32_t)v;
    if ((rc = hm_query_param(dev, HMB_PARAM_UBWC_SWIZZLE, &v)) != 0) return rc;
    dev->ubwc_swizzle = (uint32_t)v;
    if ((rc = hm_query_param(dev, HMB_PARAM_MACROTILE_MODE, &v)) != 0) return rc;
    dev->macrotile_mode = (uint32_t)v;
    if (hm_query_param(dev, HMB_PARAM_FAULTS, &v) == 0) dev->baseline_faults = v;

    hmb_submitqueue_req_t q;
    memset(&q, 0, sizeof(q));
    rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_SUBMITQUEUE_NEW, &q, sizeof(q));
    if (rc != 0) return rc;
    dev->queue_id = q.id;
    dev->ready = 1u;
    return 0;
}

void pipa_hm_device_close(pipa_hm_device_t *dev) {
    if (!dev || !dev->ready) return;
    if (dev->queue_id != 0u) {
        uint32_t qid = dev->queue_id;
        (void)dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_SUBMITQUEUE_CLOSE, &qid, sizeof(qid));
        dev->queue_id = 0u;
    }
    dev->ready = 0u;
}

static int hm_fetch_iova(pipa_hm_device_t *dev, uint32_t handle, uint64_t *iova_out) {
    hmb_gem_info_req_t info;
    memset(&info, 0, sizeof(info));
    info.handle = handle;
    info.info = HMB_INFO_GET_IOVA;
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GEM_INFO, &info, sizeof(info));
    if (rc == 0) *iova_out = info.value;
    return rc;
}

int pipa_hm_bo_alloc(pipa_hm_device_t *dev, uint64_t size, uint32_t flags, pipa_hm_bo_t *out) {
    if (!dev || !dev->ready || !out || size == 0ULL) return -22;
    memset(out, 0, sizeof(*out));
    hmb_gem_new_req_t req;
    req.size = size;
    req.flags = flags;
    req.handle = 0u;
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GEM_NEW, &req, sizeof(req));
    if (rc != 0) return rc;
    uint64_t iova = 0ULL;
    rc = hm_fetch_iova(dev, req.handle, &iova);
    if (rc != 0) {
        hmb_gem_close_req_t cl = { req.handle, 0u };
        (void)dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GEM_CLOSE, &cl, sizeof(cl));
        return rc;
    }
    out->handle = req.handle;
    out->flags  = flags;
    out->size   = (size + HMB_PAGE_SIZE - 1ULL) & ~(HMB_PAGE_SIZE - 1ULL);
    out->iova   = iova;
    return 0;
}

int pipa_hm_bo_import_iosurface(pipa_hm_device_t *dev, uint32_t surface_id, pipa_hm_bo_t *out) {
    if (!dev || !dev->ready || !out || surface_id == 0u) return -22;
    memset(out, 0, sizeof(*out));
    hmb_surface_req_t req;
    memset(&req, 0, sizeof(req));
    req.surface = surface_id;
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_IOSURFACE_IMPORT, &req, sizeof(req));
    if (rc != 0) return rc;
    uint64_t iova = 0ULL;
    rc = hm_fetch_iova(dev, req.handle, &iova);
    if (rc != 0) return rc;
    out->handle       = req.handle;
    out->size         = req.size;
    out->iova         = iova;
    out->width        = req.width;
    out->height       = req.height;
    out->row_bytes    = req.row_bytes;
    out->pixel_format = req.pixel_format;
    out->is_iosurface = 1u;
    return 0;
}

int pipa_hm_bo_import_userptr(pipa_hm_device_t *dev, uint64_t user_addr, uint64_t size,
                              uint32_t flags, pipa_hm_bo_t *out) {
    if (!dev || !dev->ready || !out) return -22;
    memset(out, 0, sizeof(*out));
    hmb_userptr_req_t req = { user_addr, size, 0u, flags };
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_USERPTR_IMPORT, &req, sizeof(req));
    if (rc != 0) return rc;
    uint64_t iova = 0ULL;
    rc = hm_fetch_iova(dev, req.handle, &iova);
    if (rc != 0) return rc;
    out->handle     = req.handle;
    out->flags      = flags;
    out->size       = size;
    out->iova       = iova;
    out->is_userptr = 1u;
    return 0;
}

int pipa_hm_bo_close(pipa_hm_device_t *dev, pipa_hm_bo_t *bo) {
    if (!dev || !bo || bo->handle == 0u) return -22;
    hmb_gem_close_req_t cl = { bo->handle, 0u };
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GEM_CLOSE, &cl, sizeof(cl));
    if (rc == 0) memset(bo, 0, sizeof(*bo));
    return rc;
}

void pipa_hm_cmd_begin(pipa_hm_cmdbuf_t *cb, pipa_hm_device_t *dev, int gmem_mode) {
    memset(cb, 0, sizeof(*cb));
    cb->dev = dev;
    cb->gmem_mode = gmem_mode ? 1 : 0;
    a650_pm4_init(&cb->pm4, cb->words, PIPA_HM_MAX_CMD_WORDS);
}

static void hm_ensure_batch_init(pipa_hm_cmdbuf_t *cb) {
    if (!cb->batch_started) {
        a650_pm4_emit_batch_init(&cb->pm4, cb->gmem_mode);
        cb->batch_started = 1;
    }
}

int pipa_hm_cmd_use_bo(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *bo, int write) {
    if (!cb || !bo || bo->handle == 0u) return -22;
    uint32_t flag = write ? HMB_SUBMIT_BO_WRITE : HMB_SUBMIT_BO_READ;
    for (uint32_t i = 0u; i < cb->bo_count; ++i) {
        if (cb->bo_handles[i] == bo->handle) {
            cb->bo_flags[i] |= flag;
            return 0;
        }
    }
    if (cb->bo_count >= PIPA_HM_MAX_CMD_BOS) return -12;
    cb->bo_handles[cb->bo_count] = bo->handle;
    cb->bo_flags[cb->bo_count]   = flag;
    cb->bo_count++;
    return 0;
}

int pipa_hm_cmd_blit_copy(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *dst, uint64_t dst_off,
                          const pipa_hm_bo_t *src, uint64_t src_off, uint32_t bytes) {
    if (!cb || !dst || !src || bytes == 0u || (bytes & 3u) != 0u ||
        (dst_off & 3ULL) != 0ULL || (src_off & 3ULL) != 0ULL ||
        dst_off + bytes > dst->size || src_off + bytes > src->size) {
        return -22;
    }
    hm_ensure_batch_init(cb);
    int rc = pipa_hm_cmd_use_bo(cb, src, 0);
    if (rc == 0) rc = pipa_hm_cmd_use_bo(cb, dst, 1);
    if (rc != 0) return rc;
    a650_pm4_emit_memcpy(&cb->pm4, dst->iova + dst_off, src->iova + src_off, bytes / 4u);
    a650_pm4_emit_wait_mem_writes(&cb->pm4);
    a650_pm4_emit_wfi(&cb->pm4);
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_blit_fill_u32(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *dst, uint64_t dst_off,
                              uint32_t value, uint32_t dwords) {
    if (!cb || !dst || dwords == 0u || dwords > 256u || (dst_off & 3ULL) != 0ULL ||
        dst_off + (uint64_t)dwords * 4ULL > dst->size) {
        return -22;
    }
    hm_ensure_batch_init(cb);
    int rc = pipa_hm_cmd_use_bo(cb, dst, 1);
    if (rc != 0) return rc;
    uint32_t vals[256];
    for (uint32_t i = 0u; i < dwords; ++i) vals[i] = value;
    a650_pm4_emit_mem_write(&cb->pm4, dst->iova + dst_off, vals, dwords);
    a650_pm4_emit_wait_mem_writes(&cb->pm4);
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_dispatch_compute(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *shader_bo,
                                 const a650_cs_dispatch_t *desc) {
    if (!cb || !shader_bo || !desc) return -22;
    hm_ensure_batch_init(cb);
    int rc = pipa_hm_cmd_use_bo(cb, shader_bo, 0);
    if (rc != 0) return rc;
    return a650_pm4_emit_compute_dispatch(&cb->pm4, desc);
}

int pipa_hm_cmd_render_pass_gmem(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *color_bo,
                                 uint32_t width, uint32_t height, uint32_t cpp,
                                 uint64_t ts_iova, uint32_t ts_seq, a650_gmem_grid_t *grid_out) {
    if (!cb || !color_bo) return -22;
    a650_gmem_grid_t grid;
    int rc = a650_compute_tile_grid(width, height, cpp, 0u, &grid);
    if (rc != 0) return rc;

    cb->gmem_mode = 1;
    hm_ensure_batch_init(cb);
    rc = pipa_hm_cmd_use_bo(cb, color_bo, 1);
    if (rc != 0) return rc;

    // GMEM pass begin -> MRT0 GMEM base 0 -> render tiles -> resolve/flush color CCU + UCHE:
    a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_RENDER_START);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_WINDOW_OFFSET, 0u);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_GRAS_SC_WIN_SCISSOR_TL, 0u);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_GRAS_SC_WIN_SCISSOR_BR,
                      ((height - 1u) << 16) | (width - 1u));
    a650_pm4_emit_reg64(&cb->pm4, A650_REG_RB_MRT_BASE(0u), color_bo->iova);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_BASE_GMEM(0u), 0u);
    a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_RESOLVE);
    a650_pm4_emit_event_ts(&cb->pm4, A650_EVT_PC_CCU_FLUSH_COLOR_TS, ts_iova, ts_seq);
    a650_pm4_emit_event_ts(&cb->pm4, A650_EVT_CACHE_FLUSH_TS, ts_iova, ts_seq + 1u);
    a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_RENDER_END);

    if (grid_out) *grid_out = grid;
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_commit(pipa_hm_cmdbuf_t *cb, const pipa_hm_bo_t *ib_bo, uint32_t *fence_out) {
    if (!cb || !cb->dev || !cb->dev->ready || !ib_bo || cb->pm4.overflow || cb->pm4.count == 0u) {
        return -22;
    }
    if ((uint64_t)cb->pm4.count * 4ULL > ib_bo->size) return -12;

    // Self-validate PM4 before handing to kernel ring (catches gen4/LPAC or parity bugs early):
    int rc = pipa_hm_validate_pm4(cb->words, cb->pm4.count, NULL);
    if (rc != 0) return rc;

    hmb_submit_bo_t bos[PIPA_HM_MAX_CMD_BOS + 1u];
    uint32_t nr_bos = 0u;
    // Place IB buffer at submit_idx 0:
    bos[nr_bos].handle   = ib_bo->handle;
    bos[nr_bos].flags    = HMB_SUBMIT_BO_READ;
    bos[nr_bos].presumed = ib_bo->iova;
    nr_bos++;
    for (uint32_t i = 0u; i < cb->bo_count; ++i) {
        if (cb->bo_handles[i] == ib_bo->handle) {
            bos[0].flags |= cb->bo_flags[i];
            continue;
        }
        bos[nr_bos].handle   = cb->bo_handles[i];
        bos[nr_bos].flags    = cb->bo_flags[i];
        bos[nr_bos].presumed = 0ULL;
        nr_bos++;
    }

    hmb_submit_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type          = HMB_SUBMIT_CMD_BUF;
    cmd.submit_idx    = 0u;
    cmd.submit_offset = 0u;
    cmd.size          = cb->pm4.count * 4u;

    hmb_gem_submit_req_t sub;
    memset(&sub, 0, sizeof(sub));
    sub.nr_bos  = nr_bos;
    sub.nr_cmds = 1u;
    sub.bos     = (uint64_t)(uintptr_t)bos;
    sub.cmds    = (uint64_t)(uintptr_t)&cmd;
    sub.queueid = cb->dev->queue_id;

    rc = cb->dev->transport.call(cb->dev->transport.ctx, PIPA_HM_SEL_GEM_SUBMIT, &sub, sizeof(sub));
    if (rc != 0) return rc;
    cb->fence = sub.fence;
    if (fence_out) *fence_out = sub.fence;
    return 0;
}

int pipa_hm_wait_fence(pipa_hm_device_t *dev, uint32_t fence, uint64_t timeout_ns) {
    if (!dev || !dev->ready || fence == 0u) return -22;
    hmb_wait_fence_req_t req;
    memset(&req, 0, sizeof(req));
    req.fence = fence;
    req.timeout.seconds = (int64_t)(timeout_ns / 1000000000ULL);
    req.timeout.nanoseconds = (int64_t)(timeout_ns % 1000000000ULL);
    req.queueid = dev->queue_id;
    return dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_WAIT_FENCE, &req, sizeof(req));
}

int pipa_hm_present_iosurface(pipa_hm_device_t *dev, const pipa_hm_bo_t *surface_bo) {
    if (!dev || !dev->ready || !surface_bo || !surface_bo->is_iosurface) return -22;
    hmb_present_req_t req;
    memset(&req, 0, sizeof(req));
    req.handle = surface_bo->handle;
    req.width  = surface_bo->width;
    req.height = surface_bo->height;
    req.stride = surface_bo->row_bytes;
    return dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_PRESENT_SCANOUT, &req, sizeof(req));
}

int pipa_hm_validate_shader_cache_v3(pipa_hm_device_t *dev, const void *hdr_buf, size_t hdr_len) {
    if (!dev || !dev->ready || !hdr_buf || hdr_len < sizeof(hmb_shader_cache_v3_hdr_t)) return -22;
    hmb_shader_cache_v3_hdr_t hdr;
    memcpy(&hdr, hdr_buf, sizeof(hdr));
    return dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_SHADER_CACHE_V3, &hdr, sizeof(hdr));
}

int pipa_hm_plan_gmem_tiles(pipa_hm_device_t *dev, uint32_t fb_w, uint32_t fb_h, uint32_t cpp,
                            uint32_t *tile_w_out, uint32_t *tile_h_out,
                            uint32_t *tiles_x_out, uint32_t *tiles_y_out,
                            uint32_t *gmem_bytes_out) {
    if (!dev || !dev->ready || fb_w == 0u || fb_h == 0u || cpp == 0u) return -22;
    uint8_t buf[12u + sizeof(hmb_a650_gmem_plan_t)];
    memset(buf, 0, sizeof(buf));
    uint32_t in[3] = { fb_w, fb_h, cpp };
    memcpy(buf, in, sizeof(in));
    int rc = dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GMEM_PLAN, buf, sizeof(buf));
    if (rc != 0) return rc;
    hmb_a650_gmem_plan_t plan;
    memcpy(&plan, buf + 12u, sizeof(plan));
    if (tile_w_out) *tile_w_out = plan.tile_w;
    if (tile_h_out) *tile_h_out = plan.tile_h;
    if (tiles_x_out) *tiles_x_out = plan.tiles_x;
    if (tiles_y_out) *tiles_y_out = plan.tiles_y;
    if (gmem_bytes_out) *gmem_bytes_out = plan.gmem_bytes_used;
    return 0;
}
