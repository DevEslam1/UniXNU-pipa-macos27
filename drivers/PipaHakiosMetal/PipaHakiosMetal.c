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
    if (rc != 0) {
        hmb_gem_close_req_t cl;
        cl.handle = req.handle;
        cl.pad = 0u;
        (void)dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GEM_CLOSE, &cl, sizeof(cl));
        return rc;
    }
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
    if (rc != 0) {
        hmb_gem_close_req_t cl;
        cl.handle = req.handle;
        cl.pad = 0u;
        (void)dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_GEM_CLOSE, &cl, sizeof(cl));
        return rc;
    }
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
        dst_off > dst->size || bytes > dst->size - dst_off || src_off > src->size || bytes > src->size - src_off) {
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
        dst_off > dst->size || (uint64_t)dwords * 4ULL > dst->size - dst_off) {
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
    a650_gmem_pass_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.color_bo     = color_bo;
    desc.width        = width;
    desc.height       = height;
    desc.cpp          = cpp;
    desc.color_format = 0x36u;  // FMT6_8_8_8_8_UNORM
    desc.ts_iova      = ts_iova;
    desc.ts_seq       = ts_seq;
    return pipa_hm_cmd_render_pass_gmem_ex(cb, &desc, grid_out);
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

// ---- Step 5: Complete Adreno 650 (a6xx_gen3) Graphics Pipeline PM4 Encoders ----
// Every register offset and bitfield below is verified directly against Mesa/Linux `a6xx.xml`:
#define A6XX_GRAS_CL_VIEWPORT_0             0x8010u  // 6 floats: XOFF,XSCALE,YOFF,YSCALE,ZOFF,ZSCALE
#define A6XX_GRAS_CL_VIEWPORT_ZCLAMP_0      0x8070u  // 2 floats: MIN, MAX
#define A6XX_GRAS_SC_SCREEN_SCISSOR_0       0x80b0u  // TL, BR (a6xx_scissor_xy)
#define A6XX_GRAS_SC_VIEWPORT_SCISSOR_0     0x80d0u  // TL, BR (a6xx_scissor_xy)
#define A6XX_RB_MRT_CONTROL_0               0x8820u  // stride 8
#define A6XX_RB_MRT_BLEND_CONTROL_0         0x8821u  // stride 8
#define A6XX_RB_BLEND_CNTL                  0x8865u
#define A6XX_RB_DEPTH_CNTL                  0x8871u
#define A6XX_RB_VIEWPORT_ZCLAMP_MIN         0x88c0u
#define A6XX_RB_VIEWPORT_ZCLAMP_MAX         0x88c1u
#define A6XX_RB_RESOLVE_CNTL_0              0x88d0u
#define A6XX_RB_RESOLVE_CNTL_1              0x88d1u  // TL xy
#define A6XX_RB_RESOLVE_CNTL_2              0x88d2u  // BR xy
#define A6XX_RB_RESOLVE_CNTL_3              0x88d3u  // BINW (shr 5) | BINH (shr 4 << 8)
#define A6XX_RB_RESOLVE_WINDOW_OFFSET       0x88d4u
#define A6XX_RB_RESOLVE_GMEM_BUFFER_INFO    0x88d5u
#define A6XX_RB_RESOLVE_GMEM_BUFFER_BASE    0x88d6u
#define A6XX_RB_RESOLVE_SYS_BUFFER_INFO     0x88d7u
#define A6XX_RB_RESOLVE_SYS_BUFFER_BASE     0x88d8u  // 64-bit
#define A6XX_RB_RESOLVE_SYS_BUFFER_PITCH    0x88dau  // shr 6
#define A6XX_RB_RESOLVE_SYS_ARRAY_PITCH     0x88dbu  // shr 6
#define A6XX_RB_RESOLVE_SYS_FLAG_BASE       0x88dcu  // 64-bit
#define A6XX_RB_RESOLVE_SYS_FLAG_PITCH      0x88deu  // PITCH(0..10 shr 6) | ARRAY_PITCH(11..28 shr 7)
#define A6XX_RB_RESOLVE_CLEAR_COLOR_DW0     0x88dfu  // 4 dwords: 0x88df..0x88e2
#define A6XX_RB_RESOLVE_OPERATION           0x88e3u  // TYPE(0..1): 0=STORE, 1=STORE_CLEAR, 2=CLEAR, 3=LOAD
#define A6XX_PC_PRIMITIVE_CNTL_6            0x9b06u
#define A6XX_VFD_INDEX_OFFSET               0xa00eu
#define A6XX_VFD_INSTANCE_START_OFFSET      0xa00fu
#define A6XX_SP_VS_BASE                     0xa81cu  // 64-bit
#define A6XX_SP_VS_INSTR_SIZE               0xa824u
#define A6XX_SP_PS_BASE                     0xa983u  // 64-bit
#define A6XX_SP_PS_SAMPLER_BASE             0xa9e0u  // 64-bit
#define A6XX_SP_PS_TEXMEMOBJ_BASE           0xa9e4u  // 64-bit
#define A6XX_SP_PS_INSTR_SIZE               0xab05u

// adreno_rb_blend_factor & a3xx_rb_blend_opcode (adreno_common.xml):
#define A6XX_BLEND_FACTOR_ONE                 1u
#define A6XX_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA 7u
#define A6XX_BLEND_OP_ADD                     0u

// CP_DRAW_INDX_OFFSET word 0 fields (adreno_pm4.xml):
#define A6XX_DI_SRC_SEL_DMA                   0u
#define A6XX_DI_SRC_SEL_AUTO_INDEX            2u
#define A6XX_INDEX_SIZE_16_BIT                1u
#define A6XX_INDEX_SIZE_32_BIT                2u

static uint32_t f32_bits(float v) {
    uint32_t u = 0;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static int hm_emit_pkt4_seq(a650_pm4_buf_t *b, uint32_t reg, const uint32_t *vals, uint32_t n) {
    if (!b || !vals || n == 0u) return -22;
    if (n > b->cap || b->count + 1u > b->cap - n) { b->overflow = 1; return -12; }
    a650_pm4_push(b, a650_pm4_pkt4_hdr(reg, n));
    for (uint32_t i = 0; i < n; i++) a650_pm4_push(b, vals[i]);
    return b->overflow ? -12 : 0;
}

static int hm_emit_pkt7_seq(a650_pm4_buf_t *b, uint32_t opcode, const uint32_t *vals, uint32_t n) {
    if (!b || (n > 0u && !vals)) return -22;
    if (n > b->cap || b->count + 1u > b->cap - n) { b->overflow = 1; return -12; }
    a650_pm4_push(b, a650_pm4_pkt7_hdr(opcode, n));
    for (uint32_t i = 0; i < n; i++) a650_pm4_push(b, vals[i]);
    return b->overflow ? -12 : 0;
}

int pipa_hm_validate_shader_cache_v3_full(pipa_hm_device_t *dev, const void *hdr_buf,
                                          const void *payload, size_t payload_len) {
    if (!dev || !dev->ready || !hdr_buf) return -22;
    if (!payload || payload_len == 0u) {
        return pipa_hm_validate_shader_cache_v3(dev, hdr_buf, sizeof(hmb_shader_cache_v3_hdr_t));
    }
    if (payload_len > 4096u) {
        return pipa_hm_validate_shader_cache_v3(dev, hdr_buf, sizeof(hmb_shader_cache_v3_hdr_t));
    }
    uint8_t wire[sizeof(hmb_shader_cache_v3_hdr_t) + 4096u];
    memcpy(wire, hdr_buf, sizeof(hmb_shader_cache_v3_hdr_t));
    memcpy(wire + sizeof(hmb_shader_cache_v3_hdr_t), payload, payload_len);
    return dev->transport.call(dev->transport.ctx, PIPA_HM_SEL_SHADER_CACHE_V3,
                               wire, sizeof(hmb_shader_cache_v3_hdr_t) + payload_len);
}

// Mesa `a6xx.xml` A6XX_TEX_CONST_0..10 encoder (including UBWC 4.0 flag buffer in dwords[7..10]):
void a650_encode_tex_const_ex(a650_tex_desc_t *out, uint64_t base_iova,
                              const a650_surface_layout_t *layout, uint32_t fmt_id) {
    if (!out || !layout) return;
    memset(out, 0, sizeof(*out));
    uint32_t tile_mode = layout->ubwc ? 3u : 0u;  // TILE6_3 (UBWC) vs TILE6_LINEAR
    // Identity RGBA swizzle: X=0(R), Y=1(G), Z=2(B), W=3(A)
    uint32_t swiz = (0u << 4) | (1u << 7) | (2u << 10) | (3u << 13);
    out->dwords[0] = (tile_mode & 0x3u) | swiz | ((fmt_id & 0xFFu) << 22);
    // A6XX_TEX_CONST_1: WIDTH[14:0], HEIGHT[29:15]
    out->dwords[1] = (layout->width & 0x7FFFu) | ((layout->height & 0x7FFFu) << 15);
    // A6XX_TEX_CONST_2: PITCH[28:7] (bytes), TYPE[31:29] (1 = A6XX_TEX_2D)
    out->dwords[2] = ((layout->pitch & 0x3FFFFFu) << 7) | (1u << 29);
    // A6XX_TEX_CONST_3: ARRAY_PITCH[26:0] (shr 12), FLAG[28] (UBWC enable)
    uint64_t slice_bytes = (uint64_t)layout->aligned_height * (uint64_t)layout->pitch;
    out->dwords[3] = ((uint32_t)(slice_bytes >> 12) & 0x07FFFFFFu)
                   | (layout->ubwc ? (1u << 28) : 0u);
    // A6XX_TEX_CONST_4..5: pixel data BASE_LO / BASE_HI + DEPTH[29:17]=1
    uint64_t pixel_iova = base_iova + layout->pixel_offset;
    out->dwords[4] = (uint32_t)(pixel_iova & 0xFFFFFFFFULL);
    out->dwords[5] = ((uint32_t)((pixel_iova >> 32) & 0x1FFFFULL)) | (1u << 17);
    out->dwords[6] = 0u;
    if (layout->ubwc) {
        // A6XX_TEX_CONST_7..10: UBWC 4.0 flag buffer base & pitch
        out->dwords[7]  = (uint32_t)(base_iova & 0xFFFFFFFFULL);
        out->dwords[8]  = (uint32_t)((base_iova >> 32) & 0x1FFFFULL);
        out->dwords[9]  = (layout->ubwc_flag_size >> 4) & 0x1FFFFu;
        out->dwords[10] = (layout->ubwc_flag_pitch >> 6) & 0x7Fu;
    }
}

void a650_encode_tex_const(a650_tex_desc_t *out, uint64_t iova, uint32_t width, uint32_t height,
                           uint32_t pitch, uint32_t fmt_id, int ubwc) {
    if (!out) return;
    a650_surface_layout_t lay;
    memset(&lay, 0, sizeof(lay));
    if (ubwc) {
        if (a650_layout_ubwc_2d(width, height, 4u, &lay) != 0) {
            memset(out, 0, sizeof(*out));
            return;
        }
    } else {
        if (a650_layout_linear_2d(width, height, 4u, pitch, &lay) != 0) {
            memset(out, 0, sizeof(*out));
            return;
        }
    }
    a650_encode_tex_const_ex(out, iova, &lay, fmt_id);
}

void a650_encode_tex_samp(a650_samp_desc_t *out, int linear_filter, int clamp_to_edge) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    uint32_t wrap = clamp_to_edge ? 2u : 0u;  // A6XX_TEX_CLAMP_TO_EDGE
    uint32_t filt = linear_filter ? 1u : 0u;  // A6XX_TEX_LINEAR
    out->dwords[0] = (filt << 4) | (filt << 6) | (wrap << 8) | (wrap << 11) | (wrap << 14);
}

int pipa_hm_cmd_set_viewport(pipa_hm_cmdbuf_t *cb, float x, float y, float w, float h,
                             float znear, float zfar) {
    if (!cb || w <= 0.0f || h <= 0.0f) return -22;
    uint32_t vals[6] = {
        f32_bits(x + w * 0.5f), f32_bits(w * 0.5f),
        f32_bits(y + h * 0.5f), f32_bits(-h * 0.5f),
        f32_bits(znear),        f32_bits(zfar - znear),
    };
    int rc = hm_emit_pkt4_seq(&cb->pm4, A6XX_GRAS_CL_VIEWPORT_0, vals, 6u);
    if (rc != 0) return rc;
    uint32_t zc[2] = { f32_bits(znear), f32_bits(zfar) };
    rc = hm_emit_pkt4_seq(&cb->pm4, A6XX_GRAS_CL_VIEWPORT_ZCLAMP_0, zc, 2u);
    if (rc != 0) return rc;
    return hm_emit_pkt4_seq(&cb->pm4, A6XX_RB_VIEWPORT_ZCLAMP_MIN, zc, 2u);
}

int pipa_hm_cmd_set_scissor(pipa_hm_cmdbuf_t *cb, uint32_t min_x, uint32_t min_y,
                            uint32_t max_x, uint32_t max_y) {
    if (!cb || max_x < min_x || max_y < min_y) return -22;
    uint32_t vals[2] = {
        (min_x & 0xFFFFu) | ((min_y & 0xFFFFu) << 16),
        (max_x & 0xFFFFu) | ((max_y & 0xFFFFu) << 16),
    };
    int rc = hm_emit_pkt4_seq(&cb->pm4, A6XX_GRAS_SC_SCREEN_SCISSOR_0, vals, 2u);
    if (rc != 0) return rc;
    return hm_emit_pkt4_seq(&cb->pm4, A6XX_GRAS_SC_VIEWPORT_SCISSOR_0, vals, 2u);
}

int pipa_hm_cmd_set_blend_state(pipa_hm_cmdbuf_t *cb, uint32_t mrt_index, int enable_premul_alpha) {
    if (!cb || mrt_index >= 8u) return -22;
    if (cb->pm4.count + 6u > cb->pm4.cap) return -12;
    // Mesa a6xx.xml: RB_MRT[i].CONTROL (0x8820 + 8*i)
    //   COLOR_BLEND_EN(0) | ALPHA_BLEND_EN(1) | COMPONENT_ENABLE(7..10 = 0xF)
    uint32_t mrt_ctrl = (0xFu << 7) | (enable_premul_alpha ? 0x3u : 0x0u);
    // Mesa a6xx.xml: RB_MRT[i].BLEND_CONTROL (0x8821 + 8*i)
    //   Premultiplied Over: RGB/ALPHA src=ONE(1), op=ADD(0), dst=ONE_MINUS_SRC_ALPHA(7)
    uint32_t blend_ctrl = enable_premul_alpha
        ? ((A6XX_BLEND_FACTOR_ONE << 0) |
           (A6XX_BLEND_OP_ADD << 5) |
           (A6XX_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA << 8) |
           (A6XX_BLEND_FACTOR_ONE << 16) |
           (A6XX_BLEND_OP_ADD << 21) |
           (A6XX_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA << 24))
        : 0u;
    uint32_t pair[2] = { mrt_ctrl, blend_ctrl };
    int rc = hm_emit_pkt4_seq(&cb->pm4, A6XX_RB_MRT_CONTROL_0 + mrt_index * 8u, pair, 2u);
    if (rc != 0) return rc;
    // Mesa a6xx.xml: RB_BLEND_CNTL (0x8865)
    //   BLEND_READS_DEST[7:0] | INDEPENDENT_BLEND(8) | SAMPLE_MASK[31:16]=0xFFFF
    if (enable_premul_alpha) cb->blend_reads_dest_mask |= (uint8_t)(1u << mrt_index);
    else cb->blend_reads_dest_mask &= (uint8_t)~(1u << mrt_index);
    uint32_t rb_blend = (uint32_t)cb->blend_reads_dest_mask
                      | (1u << 8)
                      | (0xFFFFu << 16);
    if (mrt_index == 0u) {
        cb->blend_enable = enable_premul_alpha ? 1 : 0;
    }
    a650_pm4_emit_reg(&cb->pm4, A6XX_RB_BLEND_CNTL, rb_blend);
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_set_depth_stencil(pipa_hm_cmdbuf_t *cb, int depth_test, int depth_write) {
    if (!cb) return -22;
    if (cb->pm4.count + 2u > cb->pm4.cap) return -12;
    // Mesa a6xx.xml: RB_DEPTH_CNTL (0x8871)
    //   Z_TEST_ENABLE(0) | Z_WRITE_ENABLE(1) | ZFUNC(2..4 = 3 LESS_EQUAL) | Z_READ_ENABLE(6)
    uint32_t cntl = (depth_test ? ((1u << 0) | (3u << 2) | (1u << 6)) : 0u)
                  | (depth_write ? (1u << 1) : 0u);
    a650_pm4_emit_reg(&cb->pm4, A6XX_RB_DEPTH_CNTL, cntl);
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_draw_primitives(pipa_hm_cmdbuf_t *cb, uint32_t prim_type,
                                uint32_t vertex_start, uint32_t vertex_count,
                                uint32_t instance_count) {
    if (!cb || vertex_count == 0u || instance_count == 0u) return -22;
    if (cb->pm4.count + 10u > cb->pm4.cap) return -12;
    a650_pm4_emit_reg(&cb->pm4, A6XX_VFD_INDEX_OFFSET, vertex_start);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VFD_INSTANCE_START_OFFSET, 0u);
    a650_pm4_emit_reg(&cb->pm4, A6XX_PC_PRIMITIVE_CNTL_6, 0u);
    uint32_t payload[3] = {
        (prim_type & 0x3Fu) | (A6XX_DI_SRC_SEL_AUTO_INDEX << 6),
        instance_count,
        vertex_count,
    };
    return hm_emit_pkt7_seq(&cb->pm4, A650_CP_DRAW_INDX_OFFSET, payload, 3u);
}

int pipa_hm_cmd_draw_indexed_ex(pipa_hm_cmdbuf_t *cb, uint32_t prim_type, uint64_t index_iova,
                                uint32_t index_count, uint32_t instance_count,
                                int index_is_u32, uint32_t first_index, uint32_t vertex_offset) {
    if (!cb || index_iova == 0ULL || index_count == 0u || instance_count == 0u) return -22;
    if (cb->pm4.count + 16u > cb->pm4.cap) return -12;
    a650_pm4_emit_reg(&cb->pm4, A6XX_VFD_INDEX_OFFSET, vertex_offset);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VFD_INSTANCE_START_OFFSET, 0u);
    a650_pm4_emit_reg(&cb->pm4, A6XX_PC_PRIMITIVE_CNTL_6, 0u);
    uint32_t idx_sz = index_is_u32 ? A6XX_INDEX_SIZE_32_BIT : A6XX_INDEX_SIZE_16_BIT;
    uint32_t payload[7] = {
        (prim_type & 0x3Fu) | (A6XX_DI_SRC_SEL_DMA << 6) | (idx_sz << 10),
        instance_count,
        index_count,
        first_index,
        (uint32_t)(index_iova & 0xFFFFFFFFULL),
        (uint32_t)(index_iova >> 32),
        index_count,  // On A5xx+/A650, INDX_SIZE is MAX_INDICES (not byte count!)
    };
    return hm_emit_pkt7_seq(&cb->pm4, A650_CP_DRAW_INDX_OFFSET, payload, 7u);
}

int pipa_hm_cmd_draw_indexed(pipa_hm_cmdbuf_t *cb, uint32_t prim_type, uint64_t index_iova,
                             uint32_t index_count, uint32_t instance_count) {
    return pipa_hm_cmd_draw_indexed_ex(cb, prim_type, index_iova, index_count,
                                       instance_count, 1, 0u, 0u);
}

int pipa_hm_cmd_render_pass_gmem_ex(pipa_hm_cmdbuf_t *cb, const a650_gmem_pass_desc_t *desc,
                                    a650_gmem_grid_t *grid_out) {
    if (!cb || !desc || !desc->color_bo || desc->width == 0u || desc->height == 0u) return -22;
    a650_gmem_grid_t grid;
    int rc = a650_compute_tile_grid(desc->width, desc->height, desc->cpp, 0u, &grid);
    if (rc != 0) return rc;

    a650_surface_layout_t lay;
    if (desc->ubwc) {
        rc = a650_layout_ubwc_2d(desc->width, desc->height, desc->cpp, &lay);
    } else {
        rc = a650_layout_linear_2d(desc->width, desc->height, desc->cpp,
                                   desc->color_bo->row_bytes, &lay);
    }
    if (rc != 0) return rc;

    cb->gmem_mode = 1;
    hm_ensure_batch_init(cb);
    rc = pipa_hm_cmd_use_bo(cb, desc->color_bo, 1);
    if (rc != 0) return rc;

    // Optional SP_VS / SP_PS shader & descriptor base bindings:
    if (desc->vs_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_VS_BASE, desc->vs_iova);
        a650_pm4_emit_reg(&cb->pm4, A6XX_SP_VS_INSTR_SIZE, desc->vs_instrlen);
    }
    if (desc->fs_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_PS_BASE, desc->fs_iova);
        a650_pm4_emit_reg(&cb->pm4, A6XX_SP_PS_INSTR_SIZE, desc->fs_instrlen);
    }
    if (desc->fs_tex_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_PS_TEXMEMOBJ_BASE, desc->fs_tex_iova);
    }
    if (desc->fs_samp_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_PS_SAMPLER_BASE, desc->fs_samp_iova);
    }

    // Configure MRT0 for GMEM tile rendering:
    uint32_t tile_mode = desc->ubwc ? 3u : 0u;
    uint32_t mrt_buf_info = (desc->color_format & 0xFFu) | ((tile_mode & 3u) << 8);
    uint64_t pixel_iova = desc->color_bo->iova + lay.pixel_offset;
    uint32_t gmem_pitch = grid.tile_w * desc->cpp;
    uint32_t sys_array_pitch = lay.aligned_height * lay.pitch;

    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_CONTROL(0u), (0xFu << 7) | (cb->blend_enable ? 0x3u : 0x0u));
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_BUF_INFO(0u), mrt_buf_info);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_PITCH(0u), gmem_pitch >> 6);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_ARRAY_PITCH(0u), (grid.tile_h * gmem_pitch) >> 6);
    a650_pm4_emit_reg64(&cb->pm4, A650_REG_RB_MRT_BASE(0u), pixel_iova);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_BASE_GMEM(0u), 0u);
    if (desc->ubwc) {
        a650_pm4_emit_reg64(&cb->pm4, A650_REG_RB_MRT_FLAG_ADDR(0u), desc->color_bo->iova);
        uint32_t flag_pitch_reg = ((lay.ubwc_flag_pitch >> 6) & 0x7FFu)
                                | (((lay.ubwc_flag_size >> 7) & 0x3FFFFu) << 11);
        a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_FLAG_PITCH(0u), flag_pitch_reg);
    }

    // Real per-tile GMEM loop (96x16 aligned tiles) with clear -> draw -> RB_RESOLVE store:
    uint32_t sys_buf_info = (tile_mode & 3u)
                          | (desc->ubwc ? (1u << 2) : 0u)
                          | ((desc->color_format & 0xFFu) << 7);
    uint32_t blit_op = 0u;  // CP_BLIT OP_SCALE / resolve trigger

    for (uint32_t ty = 0u; ty < grid.tiles_y; ++ty) {
        uint32_t y0 = ty * grid.tile_h;
        uint32_t y1 = y0 + grid.tile_h - 1u;
        if (y1 >= desc->height) y1 = desc->height - 1u;
        for (uint32_t tx = 0u; tx < grid.tiles_x; ++tx) {
            uint32_t x0 = tx * grid.tile_w;
            uint32_t x1 = x0 + grid.tile_w - 1u;
            if (x1 >= desc->width) x1 = desc->width - 1u;

            uint32_t tl = (x0 & 0x3FFFu) | ((y0 & 0x3FFFu) << 16);
            uint32_t br = (x1 & 0x3FFFu) | ((y1 & 0x3FFFu) << 16);

            a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_RENDER_START);
            a650_pm4_emit_reg(&cb->pm4, A650_REG_GRAS_SC_WIN_SCISSOR_TL, tl);
            a650_pm4_emit_reg(&cb->pm4, A650_REG_GRAS_SC_WIN_SCISSOR_BR, br);
            a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_WINDOW_OFFSET, tl);

            if (desc->clear_color) {
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_CNTL_1, tl);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_CNTL_2, br);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_WINDOW_OFFSET, tl);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_GMEM_BUFFER_BASE, 0u);
                hm_emit_pkt4_seq(&cb->pm4, A6XX_RB_RESOLVE_CLEAR_COLOR_DW0, desc->clear_rgba, 4u);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_OPERATION, 2u /* BLIT_EVENT_CLEAR */ | (0xFu << 4));
                hm_emit_pkt7_seq(&cb->pm4, A650_CP_BLIT, &blit_op, 1u);
            }

            if (desc->ib2_iova != 0ULL && desc->ib2_dwords > 0u) {
                rc = pipa_hm_cmd_call_ib2(cb, desc->ib2_iova, desc->ib2_dwords);
                if (rc != 0) return rc;
            } else if (desc->tile_draw_fn) {
                rc = desc->tile_draw_fn(cb, tx, ty, desc->tile_draw_ctx);
                if (rc != 0) return rc;
            }

            a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_END_OF_DRAWS);
            if (!desc->skip_store_color) {
                a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_RESOLVE);

                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_CNTL_1, tl);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_CNTL_2, br);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_CNTL_3,
                                  ((grid.tile_w >> 5) & 0x3Fu) | (((grid.tile_h >> 4) & 0x7Fu) << 8));
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_WINDOW_OFFSET, tl);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_GMEM_BUFFER_INFO, 0u);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_GMEM_BUFFER_BASE, 0u);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_SYS_BUFFER_INFO, sys_buf_info);
                a650_pm4_emit_reg64(&cb->pm4, A6XX_RB_RESOLVE_SYS_BUFFER_BASE, pixel_iova);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_SYS_BUFFER_PITCH, lay.pitch >> 6);
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_SYS_ARRAY_PITCH, sys_array_pitch >> 6);
                if (desc->ubwc) {
                    a650_pm4_emit_reg64(&cb->pm4, A6XX_RB_RESOLVE_SYS_FLAG_BASE, desc->color_bo->iova);
                    uint32_t fp = ((lay.ubwc_flag_pitch >> 6) & 0x7FFu)
                                | (((lay.ubwc_flag_size >> 7) & 0x3FFFFu) << 11);
                    a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_SYS_FLAG_PITCH, fp);
                }
                a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RESOLVE_OPERATION, 0u /* BLIT_EVENT_STORE */ | (0xFu << 4));
                hm_emit_pkt7_seq(&cb->pm4, A650_CP_BLIT, &blit_op, 1u);
            }

            if (cb->pm4.overflow) return -12;
        }
    }

    if (desc->ts_iova != 0ULL) {
        a650_pm4_emit_event_ts(&cb->pm4, A650_EVT_PC_CCU_FLUSH_COLOR_TS, desc->ts_iova, desc->ts_seq);
        a650_pm4_emit_event_ts(&cb->pm4, A650_EVT_CACHE_FLUSH_TS, desc->ts_iova, desc->ts_seq + 1u);
    } else {
        a650_pm4_emit_event_1w(&cb->pm4, A650_EVT_CACHE_FLUSH);
    }
    a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_RENDER_END);

    if (grid_out) *grid_out = grid;
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_flush_a6xx_caches(pipa_hm_cmdbuf_t *cb, uint64_t ts_iova, uint32_t ts_seq) {
    if (!cb) return -22;
    if (cb->pm4.count + 11u > cb->pm4.cap) return -12;
    // Strictly A6xx cache invalidation/flush (no A7xx CP_THREAD_CONTROL / CACHE_FLUSH7, no bit 31).
    a650_pm4_emit_event_1w(&cb->pm4, A650_EVT_CACHE_INVALIDATE);
    a650_pm4_emit_event_1w(&cb->pm4, A650_EVT_PC_CCU_INV_DEPTH);
    a650_pm4_emit_event_1w(&cb->pm4, A650_EVT_PC_CCU_INV_COLOR);
    if (ts_iova != 0ULL) {
        a650_pm4_emit_event_ts(&cb->pm4, A650_EVT_CACHE_FLUSH_TS, ts_iova, ts_seq);
    } else {
        a650_pm4_emit_event_1w(&cb->pm4, A650_EVT_CACHE_FLUSH);
    }
    return cb->pm4.overflow ? -12 : 0;
}

// ---- Step 6: LRZ, VSC HW Binning, and GMEM-vs-Sysmem Heuristic (verified a6xx.xml) ----
#define A6XX_VSC_BIN_SIZE                       0x0c02u
#define A6XX_VSC_SIZE_BASE                      0x0c03u
#define A6XX_VSC_PIPE_CONFIG_REG(i)             (0x0c10u + (i))
#define A6XX_VSC_PIPE_DATA_PRIM_BASE            0x0c30u
#define A6XX_VSC_PIPE_DATA_PRIM_STRIDE          0x0c32u
#define A6XX_VSC_PIPE_DATA_PRIM_LENGTH          0x0c33u
#define A6XX_VSC_PIPE_DATA_DRAW_BASE            0x0c34u
#define A6XX_VSC_PIPE_DATA_DRAW_STRIDE          0x0c36u
#define A6XX_VSC_PIPE_DATA_DRAW_LENGTH          0x0c37u

#define A6XX_GRAS_LRZ_CNTL                      0x8100u
#define A6XX_GRAS_LRZ_BUFFER_BASE               0x8103u
#define A6XX_GRAS_LRZ_BUFFER_PITCH              0x8105u
#define A6XX_GRAS_LRZ_FAST_CLEAR_BUFFER_BASE    0x8106u
#define A6XX_RB_RENDER_CNTL                     0x8801u
#define A6XX_RB_LRZ_CNTL                        0x8898u

// CP_SET_MARKER render modes (a6xx.xml a6xx_render_mode):
#define A650_RM6_DIRECT_RENDER                  0x1u
#define A650_RM6_BIN_VISIBILITY                 0x2u

int a650_lrz_calc_layout(uint32_t width, uint32_t height, uint32_t *pitch_out, uint32_t *size_out) {
    if (width == 0u || height == 0u || !pitch_out || !size_out) return -22;
    // Adreno 650 LRZ: 8x8 pixel tiles, 2 bytes per LRZ block, 64-byte aligned pitch, 256-byte size align.
    uint32_t lrz_w = (width + 7u) / 8u;
    uint32_t lrz_h = (height + 7u) / 8u;
    uint32_t pitch = ((lrz_w * 2u) + 63u) & ~63u;
    uint32_t size  = ((pitch * lrz_h) + 255u) & ~255u;
    *pitch_out = pitch;
    *size_out  = size;
    return 0;
}

int pipa_hm_cmd_set_lrz(pipa_hm_cmdbuf_t *cb, const a650_lrz_desc_t *lrz) {
    if (!cb) return -22;
    hm_ensure_batch_init(cb);
    if (!lrz || !lrz->enable || lrz->lrz_iova == 0ULL) {
        a650_pm4_emit_reg(&cb->pm4, A6XX_GRAS_LRZ_CNTL, 0u);
        a650_pm4_emit_reg(&cb->pm4, A6XX_RB_LRZ_CNTL, 0u);
        return cb->pm4.overflow ? -12 : 0;
    }
    if ((lrz->lrz_iova & 0xFFULL) != 0ULL || (lrz->pitch_bytes & 63u) != 0u || lrz->pitch_bytes == 0u) {
        return -22;  // a6xx.xml: GRAS_LRZ_BUFFER_BASE align="256", PITCH shr="6"
    }
    if (lrz->fc_enable && (lrz->fc_iova == 0ULL || (lrz->fc_iova & 0x3FULL) != 0ULL)) {
        return -22;  // a6xx.xml: GRAS_LRZ_FAST_CLEAR_BUFFER_BASE align="64"
    }

    uint32_t cntl = 1u;  // ENABLE (pos 0)
    if (lrz->lrz_write)            cntl |= (1u << 1);
    if (lrz->greater)              cntl |= (1u << 2);
    if (lrz->fc_enable)            cntl |= (1u << 3);
    if (lrz->z_write_enable)       cntl |= (1u << 4);
    cntl |= (lrz->greater ? 2u : 1u) << 6;  // DIR (bits 7:6): 1=LESS, 2=GREATER
    if (lrz->dir_write)            cntl |= (1u << 8);
    if (lrz->disable_on_wrong_dir) cntl |= (1u << 9);

    a650_pm4_emit_reg(&cb->pm4, A6XX_GRAS_LRZ_CNTL, cntl);
    a650_pm4_emit_reg64(&cb->pm4, A6XX_GRAS_LRZ_BUFFER_BASE, lrz->lrz_iova);
    a650_pm4_emit_reg(&cb->pm4, A6XX_GRAS_LRZ_BUFFER_PITCH, (lrz->pitch_bytes >> 6) & 0xFFu);
    if (lrz->fc_enable) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_GRAS_LRZ_FAST_CLEAR_BUFFER_BASE, lrz->fc_iova);
    }
    a650_pm4_emit_reg(&cb->pm4, A6XX_RB_LRZ_CNTL, 1u);
    return cb->pm4.overflow ? -12 : 0;
}

int pipa_hm_cmd_emit_vsc_binning(pipa_hm_cmdbuf_t *cb, const a650_gmem_grid_t *grid,
                                 const a650_vsc_binning_desc_t *vsc) {
    if (!cb || !grid || !vsc) return -22;
    if (vsc->pipe_count == 0u || vsc->pipe_count > 32u) return -22;
    if (vsc->size_base_iova == 0ULL || vsc->prim_base_iova == 0ULL || vsc->draw_base_iova == 0ULL) return -22;
    if (vsc->prim_stride <= 64u || vsc->draw_stride <= 64u) return -22;

    hm_ensure_batch_init(cb);
    a650_pm4_emit_marker(&cb->pm4, A650_RM6_BIN_VISIBILITY);

    // CP_SET_VISIBILITY_OVERRIDE(0): enable HW visibility stream evaluation.
    uint32_t vis_override = 0u;
    hm_emit_pkt7_seq(&cb->pm4, A650_CP_SET_VISIBILITY_OVERRIDE, &vis_override, 1u);

    // VSC_BIN_SIZE: BINW = tile_w >> 5 (bits 7:0), BINH = tile_h >> 4 (bits 16:8).
    uint32_t vsc_bin_size = ((grid->tile_w >> 5) & 0xFFu) | (((grid->tile_h >> 4) & 0x1FFu) << 8);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VSC_BIN_SIZE, vsc_bin_size);
    a650_pm4_emit_reg64(&cb->pm4, A6XX_VSC_SIZE_BASE, vsc->size_base_iova);

    // Partition tile grid rows across active VSC pipes (up to 32 pipes).
    uint32_t rows_per_pipe = (grid->tiles_y + vsc->pipe_count - 1u) / vsc->pipe_count;
    if (rows_per_pipe == 0u) rows_per_pipe = 1u;
    for (uint32_t p = 0u; p < vsc->pipe_count; ++p) {
        uint32_t y0 = p * rows_per_pipe;
        uint32_t h  = 0u;
        if (y0 < grid->tiles_y) {
            h = grid->tiles_y - y0;
            if (h > rows_per_pipe) h = rows_per_pipe;
        }
        uint32_t w = (h > 0u) ? grid->tiles_x : 0u;
        if (w > 63u) w = 63u;
        if (h > 63u) h = 63u;
        uint32_t cfg = (0u & 0x3FFu)
                     | ((y0 & 0x3FFu) << 10)
                     | ((w  & 0x3Fu)  << 20)
                     | ((h  & 0x3Fu)  << 26);
        a650_pm4_emit_reg(&cb->pm4, A6XX_VSC_PIPE_CONFIG_REG(p), cfg);
    }

    // Per a6xx.xml: LIMIT is set to STRIDE - 64 to leave overflow headroom.
    a650_pm4_emit_reg64(&cb->pm4, A6XX_VSC_PIPE_DATA_PRIM_BASE, vsc->prim_base_iova);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VSC_PIPE_DATA_PRIM_STRIDE, vsc->prim_stride);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VSC_PIPE_DATA_PRIM_LENGTH, vsc->prim_stride - 64u);

    a650_pm4_emit_reg64(&cb->pm4, A6XX_VSC_PIPE_DATA_DRAW_BASE, vsc->draw_base_iova);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VSC_PIPE_DATA_DRAW_STRIDE, vsc->draw_stride);
    a650_pm4_emit_reg(&cb->pm4, A6XX_VSC_PIPE_DATA_DRAW_LENGTH, vsc->draw_stride - 64u);

    return cb->pm4.overflow ? -12 : 0;
}

a650_render_mode_t a650_choose_render_mode(uint32_t draw_count, int has_depth_stencil,
                                           int enable_blend, int clear_color, int enable_lrz) {
    // Bypass GMEM (direct sysmem) for single-draw 2D blit/post-process passes with no clear,
    // no blending, and no depth/LRZ, avoiding unnecessary GMEM tile load/store traffic.
    if (draw_count <= 1u && !has_depth_stencil && !enable_blend && !clear_color && !enable_lrz) {
        return A650_RENDER_SYSMEM;
    }
    return A650_RENDER_GMEM;
}

int pipa_hm_cmd_render_pass_sysmem(pipa_hm_cmdbuf_t *cb, const a650_gmem_pass_desc_t *desc) {
    if (!cb || !desc || !desc->color_bo || desc->width == 0u || desc->height == 0u) return -22;

    a650_surface_layout_t lay;
    int rc = desc->ubwc
        ? a650_layout_ubwc_2d(desc->width, desc->height, desc->cpp, &lay)
        : a650_layout_linear_2d(desc->width, desc->height, desc->cpp, desc->color_bo->row_bytes, &lay);
    if (rc != 0) return rc;

    cb->gmem_mode = 0;
    hm_ensure_batch_init(cb);
    rc = pipa_hm_cmd_use_bo(cb, desc->color_bo, 1);
    if (rc != 0) return rc;

    a650_pm4_emit_marker(&cb->pm4, A650_RM6_DIRECT_RENDER);
    uint32_t vis_override = 1u;  // Direct sysmem ignores VSC visibility stream
    hm_emit_pkt7_seq(&cb->pm4, A650_CP_SET_VISIBILITY_OVERRIDE, &vis_override, 1u);

    if (desc->vs_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_VS_BASE, desc->vs_iova);
        a650_pm4_emit_reg(&cb->pm4, A6XX_SP_VS_INSTR_SIZE, desc->vs_instrlen);
    }
    if (desc->fs_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_PS_BASE, desc->fs_iova);
        a650_pm4_emit_reg(&cb->pm4, A6XX_SP_PS_INSTR_SIZE, desc->fs_instrlen);
    }
    if (desc->fs_tex_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_PS_TEXMEMOBJ_BASE, desc->fs_tex_iova);
    }
    if (desc->fs_samp_iova != 0ULL) {
        a650_pm4_emit_reg64(&cb->pm4, A6XX_SP_PS_SAMPLER_BASE, desc->fs_samp_iova);
    }

    uint32_t tile_mode = desc->ubwc ? 3u : 0u;
    uint32_t mrt_buf_info = (desc->color_format & 0xFFu) | ((tile_mode & 3u) << 8);
    uint64_t pixel_iova = desc->color_bo->iova + lay.pixel_offset;
    uint32_t sys_array_pitch = lay.aligned_height * lay.pitch;

    a650_pm4_emit_reg(&cb->pm4, A6XX_RB_RENDER_CNTL, desc->ubwc ? (1u << 16) : 0u);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_CONTROL(0u), (0xFu << 7) | (cb->blend_enable ? 0x3u : 0x0u));
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_BUF_INFO(0u), mrt_buf_info);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_PITCH(0u), lay.pitch >> 6);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_ARRAY_PITCH(0u), sys_array_pitch >> 6);
    a650_pm4_emit_reg64(&cb->pm4, A650_REG_RB_MRT_BASE(0u), pixel_iova);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_BASE_GMEM(0u), 0u);
    if (desc->ubwc) {
        a650_pm4_emit_reg64(&cb->pm4, A650_REG_RB_MRT_FLAG_ADDR(0u), desc->color_bo->iova);
        uint32_t fp = ((lay.ubwc_flag_pitch >> 6) & 0x7FFu)
                    | (((lay.ubwc_flag_size >> 7) & 0x3FFFFu) << 11);
        a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_MRT_FLAG_PITCH(0u), fp);
    }

    uint32_t tl = 0u;
    uint32_t br = ((desc->width - 1u) & 0x3FFFu) | (((desc->height - 1u) & 0x3FFFu) << 16);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_GRAS_SC_WIN_SCISSOR_TL, tl);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_GRAS_SC_WIN_SCISSOR_BR, br);
    a650_pm4_emit_reg(&cb->pm4, A650_REG_RB_WINDOW_OFFSET, tl);

    if (desc->ib2_iova != 0ULL && desc->ib2_dwords > 0u) {
        rc = pipa_hm_cmd_call_ib2(cb, desc->ib2_iova, desc->ib2_dwords);
        if (rc != 0) return rc;
    } else if (desc->tile_draw_fn) {
        rc = desc->tile_draw_fn(cb, 0u, 0u, desc->tile_draw_ctx);
        if (rc != 0) return rc;
    }

    return pipa_hm_cmd_flush_a6xx_caches(cb, desc->ts_iova, desc->ts_seq);
}

int pipa_hm_cmd_render_pass_auto(pipa_hm_cmdbuf_t *cb, const a650_gmem_pass_desc_t *desc,
                                 uint32_t draw_count, int has_depth_stencil, int enable_blend,
                                 const a650_lrz_desc_t *lrz, const a650_vsc_binning_desc_t *vsc,
                                 a650_gmem_grid_t *grid_out, a650_render_mode_t *mode_out) {
    if (!cb || !desc) return -22;
    int lrz_active = (lrz && lrz->enable && lrz->lrz_iova != 0ULL) ? 1 : 0;
    a650_render_mode_t mode = a650_choose_render_mode(
        draw_count, has_depth_stencil, enable_blend, desc->clear_color ? 1 : 0, lrz_active);
    if (mode_out) *mode_out = mode;

    if (mode == A650_RENDER_SYSMEM) {
        if (grid_out) memset(grid_out, 0, sizeof(*grid_out));
        return pipa_hm_cmd_render_pass_sysmem(cb, desc);
    }

    if (lrz) {
        int rc = pipa_hm_cmd_set_lrz(cb, lrz);
        if (rc != 0) return rc;
    }
    if (vsc) {
        a650_gmem_grid_t g;
        int rc = a650_compute_tile_grid(desc->width, desc->height, desc->cpp, 0u, &g);
        if (rc != 0) return rc;
        rc = pipa_hm_cmd_emit_vsc_binning(cb, &g, vsc);
        if (rc != 0) return rc;
    }
    return pipa_hm_cmd_render_pass_gmem_ex(cb, desc, grid_out);
}

// ---- Step 7: IB2 Reuse, Dirty-Bit State Cache, and WFI-Free Color Flush ----
void a650_state_cache_reset(a650_state_cache_t *sc) {
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
}

int pipa_hm_cmd_set_viewport_cached(pipa_hm_cmdbuf_t *cb, a650_state_cache_t *sc,
                                    float x, float y, float w, float h, float znear, float zfar) {
    if (sc && (sc->valid_mask & 1u) &&
        sc->vp[0] == x && sc->vp[1] == y && sc->vp[2] == w &&
        sc->vp[3] == h && sc->vp[4] == znear && sc->vp[5] == zfar) {
        sc->skipped_writes++;
        return 0;
    }
    int rc = pipa_hm_cmd_set_viewport(cb, x, y, w, h, znear, zfar);
    if (rc == 0 && sc) {
        sc->vp[0] = x; sc->vp[1] = y; sc->vp[2] = w;
        sc->vp[3] = h; sc->vp[4] = znear; sc->vp[5] = zfar;
        sc->valid_mask |= 1u;
        sc->emitted_writes++;
    }
    return rc;
}

int pipa_hm_cmd_set_scissor_cached(pipa_hm_cmdbuf_t *cb, a650_state_cache_t *sc,
                                   uint32_t min_x, uint32_t min_y, uint32_t max_x, uint32_t max_y) {
    if (sc && (sc->valid_mask & 2u) &&
        sc->scissor[0] == min_x && sc->scissor[1] == min_y &&
        sc->scissor[2] == max_x && sc->scissor[3] == max_y) {
        sc->skipped_writes++;
        return 0;
    }
    int rc = pipa_hm_cmd_set_scissor(cb, min_x, min_y, max_x, max_y);
    if (rc == 0 && sc) {
        sc->scissor[0] = min_x; sc->scissor[1] = min_y;
        sc->scissor[2] = max_x; sc->scissor[3] = max_y;
        sc->valid_mask |= 2u;
        sc->emitted_writes++;
    }
    return rc;
}

int pipa_hm_cmd_set_blend_cached(pipa_hm_cmdbuf_t *cb, a650_state_cache_t *sc,
                                 uint32_t mrt_index, int enable_premul_alpha) {
    int norm = enable_premul_alpha ? 1 : 0;
    if (sc && mrt_index == 0u && (sc->valid_mask & 4u) && sc->blend0_premul == norm) {
        sc->skipped_writes++;
        return 0;
    }
    int rc = pipa_hm_cmd_set_blend_state(cb, mrt_index, norm);
    if (rc == 0 && sc && mrt_index == 0u) {
        sc->blend0_premul = norm;
        sc->valid_mask |= 4u;
        sc->emitted_writes++;
    }
    return rc;
}

int pipa_hm_cmd_set_depth_cached(pipa_hm_cmdbuf_t *cb, a650_state_cache_t *sc,
                                 int depth_test, int depth_write) {
    int dt = depth_test ? 1 : 0, dw = depth_write ? 1 : 0;
    if (sc && (sc->valid_mask & 8u) && sc->depth_test == dt && sc->depth_write == dw) {
        sc->skipped_writes++;
        return 0;
    }
    int rc = pipa_hm_cmd_set_depth_stencil(cb, dt, dw);
    if (rc == 0 && sc) {
        sc->depth_test = dt;
        sc->depth_write = dw;
        sc->valid_mask |= 8u;
        sc->emitted_writes++;
    }
    return rc;
}

int pipa_hm_cmd_call_ib2(pipa_hm_cmdbuf_t *cb, uint64_t ib2_iova, uint32_t ib2_dwords) {
    if (!cb || ib2_iova == 0ULL || ib2_dwords == 0u || ib2_dwords > A650_PM4_MAX_IB_WORDS) {
        return -22;
    }
    if ((ib2_iova & 3ULL) != 0ULL) return -22;  // 4-byte aligned PM4 stream required
    uint32_t payload[3] = {
        (uint32_t)(ib2_iova & 0xFFFFFFFFULL),
        (uint32_t)(ib2_iova >> 32),
        ib2_dwords & A650_PM4_MAX_IB_WORDS,
    };
    return hm_emit_pkt7_seq(&cb->pm4, A650_CP_INDIRECT_BUFFER, payload, 3u);
}

int pipa_hm_cmd_flush_color_only(pipa_hm_cmdbuf_t *cb, uint64_t ts_iova, uint32_t ts_seq) {
    // On A650, 1-word CACHE_FLUSH (0x06) does not flush CCU color caches to DRAM; require a valid ts_iova.
    if (!cb || ts_iova == 0ULL) return -22;
    // WFI-free fine-grained color CCU flush (avoids full pipeline stall between independent passes).
    if (cb->pm4.count + 5u > cb->pm4.cap) return -12;
    a650_pm4_emit_event_ts(&cb->pm4, A650_EVT_PC_CCU_FLUSH_COLOR_TS, ts_iova, ts_seq);
    return cb->pm4.overflow ? -12 : 0;
}
