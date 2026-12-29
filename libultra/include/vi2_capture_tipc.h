// SPDX-License-Identifier: MIT
//
// Packing of the requests that ounce_capture.cpp sends to gsv:t and vi2, from OunceDVR
// (https://github.com/calbeeb/OunceDVR, stream-module/source/poc_tipc.h). Its license:
//
// MIT License
//
// Copyright (c) 2026 OunceDVR contributors
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define POC_GSV_T_SERVICE         "gsv:t"

#define POC_GSV3_POOL_SELECTOR    2u
#define POC_GSV_T_PARAM5_FULL     2u
#define POC_USER_PERM_FLAGS       0x8000000000000007ULL

#define POC_VI2_ROLE_TRA1         0x01u
#define POC_VI2_FOURCC_TRA1       0x313d3c617274ULL

#define POC_CUR_PROCESS_HANDLE    0xffff8001u
#define POC_TIPC_TYPE_CLOSE       0x000000000000000fULL

#define POC_USER_TMEM_SIZE        0x100000u
#define POC_ENC_TMEM_SIZE_720P    0x400000u
#define POC_ENC_OUT_BUF_SIZE      0x0c0000u

#define POC_ENC_FLAG_VALID        (1ULL << 1)
#define POC_ENC_FLAG_IDR          (1ULL << 2)
#define POC_ENC_FLAG_EOS          (1ULL << 3)
#define POC_ENC_FLAG_CSD          (1ULL << 4)
#define POC_ENC_RESULT_EMPTY      0x1cf06fu

typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint32_t surface_kind;
    uint16_t width_minus_1;
    uint16_t height_minus_1;
    uint32_t reserved_c;
    uint8_t  zero[0x30];
} PocSurfaceDesc;
_Static_assert(sizeof(PocSurfaceDesc) == 0x40, "PocSurfaceDesc size");

typedef struct __attribute__((packed)) {
    uint32_t syncpt_id_inv;
    uint8_t  fence_type;
    uint8_t  pad[3];
    uint64_t threshold;
} PocSyncFence;
_Static_assert(sizeof(PocSyncFence) == 0x10, "PocSyncFence size");

typedef struct __attribute__((packed)) {
    uint32_t     surface_id;
    uint8_t      target_buf_slot;
    uint8_t      pad0[3];
    uint64_t     target_id;
    PocSyncFence wait_fence;
    uint32_t     surface_id_2;
    uint8_t      target_buf_2;
    uint8_t      pad1[3];
    uint64_t     target_id_2;
    PocSyncFence wait_fence_2;
    uint16_t     src_x;
    uint16_t     src_y;
    uint16_t     src_w_minus_1;
    uint16_t     src_h_minus_1;
    uint16_t     dst_w_minus_1;
    uint16_t     dst_h_minus_1;
    uint32_t     flags_or_rot;
    uint8_t      reserved[0x40];
} PocVi2CaptureRequest;
_Static_assert(sizeof(PocVi2CaptureRequest) == 0x90, "PocVi2CaptureRequest size");

typedef struct __attribute__((packed)) {
    uint64_t field_00;
    uint64_t capture_cntpct;
    uint8_t  pad_10[0x5c];
    uint32_t capture_result;
    uint8_t  pad_70[0x30];
} PocVi2CaptureFrameInfo;
_Static_assert(sizeof(PocVi2CaptureFrameInfo) == 0xa0, "PocVi2CaptureFrameInfo size");

typedef struct __attribute__((packed)) {
    uint32_t width;
    uint32_t height;
    uint32_t target_bitrate;
    uint32_t bitrate_mode;
    int32_t  quality_qp;
    uint32_t profile;
    uint32_t level;
    uint32_t hw_preset_level;
    int32_t  intra_refresh;
    int32_t  intra_refresh_param;
    int32_t  b_frames;
    int32_t  idr_interval;
    int32_t  n_ref_frames;
    uint8_t  prop_flag_48;
    uint8_t  prop_flag_38;
    uint8_t  low_buffer;
    uint8_t  pad37;
    int32_t  max_bitrate;
    uint8_t  reserved[4];
} PocEncoderConfig;
_Static_assert(sizeof(PocEncoderConfig) == 0x40, "PocEncoderConfig size");

typedef struct __attribute__((packed)) {
    uint32_t qp_min_i;
    uint32_t qp_max_i;
    uint32_t qp_min_p;
    uint32_t qp_max_p;
    uint32_t qp_min_b;
    uint32_t qp_max_b;
    uint32_t bitrate;
    uint8_t  force_idr;
    uint8_t  pad1d[3];
    uint32_t reserved20;
    uint32_t max_frame_bytes;
    uint8_t  reserved28[24];
} PocEncoderDynamicConfig;
_Static_assert(sizeof(PocEncoderDynamicConfig) == 0x40, "PocEncoderDynamicConfig size");

typedef struct __attribute__((packed)) {
    uint32_t base_surface_id;
    uint32_t buf_idx;
    uint64_t reserved08;
    uint64_t reserved10;
    uint64_t pts_ns;
    uint8_t  flags;
    uint8_t  reserved21[31];
} PocEncoderSubmitFrame;
_Static_assert(sizeof(PocEncoderSubmitFrame) == 0x40, "PocEncoderSubmitFrame size");

typedef struct {
    uint32_t result;
    uint64_t actual_bytes;
    uint64_t remaining_count;
    uint64_t flags;
    uint64_t pts_ns;
} PocEncoderOutputMeta;

static inline void poc_tls_put_u8(void* tls, size_t off, uint8_t v) {
    ((uint8_t*)tls)[off] = v;
}

static inline void poc_tls_put_u32(void* tls, size_t off, uint32_t v) {
    memcpy((uint8_t*)tls + off, &v, sizeof(v));
}

static inline void poc_tls_put_u64(void* tls, size_t off, uint64_t v) {
    memcpy((uint8_t*)tls + off, &v, sizeof(v));
}

static inline uint32_t poc_tls_get_u32(const void* tls, size_t off) {
    uint32_t v = 0;
    memcpy(&v, (const uint8_t*)tls + off, sizeof(v));
    return v;
}

static inline uint64_t poc_tls_get_u64(const void* tls, size_t off) {
    uint64_t v = 0;
    memcpy(&v, (const uint8_t*)tls + off, sizeof(v));
    return v;
}

static inline void poc_tls_put_buf_desc(void* tls, size_t off, uintptr_t addr, size_t size, uint32_t mode) {
    uint32_t w0 = (uint32_t)(size & 0xffffffffu);
    uint32_t w1 = (uint32_t)(addr & 0xffffffffu);
    uint32_t w2 = (mode & 0x3u)
                | (uint32_t)(((addr >> 36) & 0x3fu) << 2)
                | (uint32_t)(((size >> 32) & 0xfu) << 24)
                | (uint32_t)(((addr >> 32) & 0xfu) << 28);
    poc_tls_put_u32(tls, off + 0, w0);
    poc_tls_put_u32(tls, off + 4, w1);
    poc_tls_put_u32(tls, off + 8, w2);
}

static inline void poc_surface_desc_init_nv12(PocSurfaceDesc* d, uint16_t width, uint16_t height) {
    memset(d, 0, sizeof(*d));
    d->surface_kind   = 3u; // NV12 required by 0083::0x38b/0x33b -> vi2_container::0x102 (desc128[0]==2)
    d->width_minus_1  = (uint16_t)(width - 1u);
    d->height_minus_1 = (uint16_t)(height - 1u);
}

static inline void poc_surface_desc_init_nv12_enc_0081(PocSurfaceDesc* d, uint16_t width, uint16_t height) {
    memset(d, 0, sizeof(*d));
    d->surface_kind   = 4u; // NV12 2-plane pitch-linear in 0081::0x453/0x403 (0081:0x8c180)
    d->width_minus_1  = (uint16_t)(width - 1u);
    d->height_minus_1 = (uint16_t)(height - 1u);
}

static inline void poc_encoder_config_init(PocEncoderConfig* cfg, uint16_t width, uint16_t height,
                                           uint32_t bitrate_bps, int32_t idr_interval) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->width           = width;
    cfg->height          = height;
    cfg->target_bitrate  = bitrate_bps;
    cfg->bitrate_mode    = 0u;
    cfg->quality_qp      = 0;
    cfg->profile         = 4u;
    cfg->level           = (width > 1280u) ? 0x8000u : 0x2000u;
    cfg->hw_preset_level = 4u;
    cfg->idr_interval    = idr_interval;
    cfg->low_buffer      = 1u;
    cfg->max_bitrate     = 0;
}

static inline void poc_encoder_dynamic_init(PocEncoderDynamicConfig* dyn, uint32_t bitrate_bps,
                                            bool force_idr, uint32_t fps) {
    memset(dyn, 0, sizeof(*dyn));
    dyn->qp_min_i        = 18u;
    dyn->qp_max_i        = 51u;
    dyn->qp_min_p        = 18u;
    dyn->qp_max_p        = 51u;
    dyn->qp_min_b        = 18u;
    dyn->qp_max_b        = 51u;
    dyn->bitrate         = bitrate_bps;
    dyn->force_idr       = force_idr ? 1u : 0u;
    dyn->max_frame_bytes = (fps > 0u) ? ((bitrate_bps * 2u) / fps) : ((bitrate_bps * 2u) / 60u);
}

static inline void poc_pack_cmd0(void* tls, uint16_t cmd_id) {
    poc_tls_put_u64(tls, 0x00, (uint64_t)cmd_id);
}

static inline void poc_pack_cmd_u32(void* tls, uint16_t cmd_id, uint32_t val) {
    poc_tls_put_u64(tls, 0x00, (1ULL << 32) | (uint64_t)cmd_id);
    poc_tls_put_u32(tls, 0x08, val);
}

static inline void poc_pack_cmd_u64(void* tls, uint16_t cmd_id, uint64_t val) {
    poc_tls_put_u64(tls, 0x00, (2ULL << 32) | (uint64_t)cmd_id);
    poc_tls_put_u64(tls, 0x08, val);
}

static inline uint32_t poc_parse_result(const void* tls) {
    return poc_tls_get_u32(tls, 0x08);
}

static inline uint32_t poc_parse_u32_reply(const void* tls, uint32_t* out_val) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_val) *out_val = (res == 0u) ? poc_tls_get_u32(tls, 0x0c) : 0u;
    return res;
}

static inline uint32_t poc_parse_handle_reply(const void* tls, uint32_t* out_handle) {
    uint64_t w0 = poc_tls_get_u64(tls, 0x00);
    if ((w0 & 0x8000000000000000ULL) == 0) {
        if (out_handle) *out_handle = 0;
        uint32_t res = poc_tls_get_u32(tls, 0x08);
        return res ? res : 0xffffffffu;
    }
    uint32_t h = poc_tls_get_u32(tls, 0x0c);
    uint32_t res = poc_tls_get_u32(tls, 0x10);
    if (out_handle) *out_handle = h;
    if (res == 0u && h == 0u) return 0xffffffffu;
    return res;
}

static inline void poc_pack_gsv_t_open(void* tls, uint32_t pool_selector, uint32_t param5) {
    poc_tls_put_u64(tls, 0x00, 0x8000000300000011ULL);
    poc_tls_put_u32(tls, 0x08, 1u);
    poc_tls_put_u64(tls, 0x0c, 0ULL);
    poc_tls_put_u32(tls, 0x14, pool_selector);
    poc_tls_put_u32(tls, 0x18, param5);
    poc_tls_put_u32(tls, 0x1c, 0u);
}

static inline uint32_t poc_parse_gsv_t_open(const void* tls, uint32_t* out_handle, uint64_t* out_cookie) {
    uint64_t w0 = poc_tls_get_u64(tls, 0x00);
    if ((w0 & 0x8000000000000000ULL) == 0) {
        if (out_handle) *out_handle = 0;
        if (out_cookie) *out_cookie = 0;
        uint32_t res = poc_tls_get_u32(tls, 0x08);
        return res ? res : 0xffffffffu;
    }
    uint32_t h = poc_tls_get_u32(tls, 0x0c);
    uint32_t res = poc_tls_get_u32(tls, 0x10);
    if (out_handle) *out_handle = h;
    if (out_cookie) *out_cookie = poc_tls_get_u64(tls, 0x14);
    if (res == 0u && h == 0u) return 0xffffffffu;
    return res;
}

static inline void poc_pack_user_init(void* tls, uint32_t self_proc, uint32_t tmem_handle,
                                      uint64_t session_cookie, uint64_t tmem_size) {
    memset(tls, 0, 0x48);
    poc_tls_put_u64(tls, 0x00, 0x8000000d00000012ULL);
    poc_tls_put_u32(tls, 0x08, 4u);
    poc_tls_put_u32(tls, 0x0c, self_proc);
    poc_tls_put_u32(tls, 0x10, tmem_handle);
    poc_tls_put_u64(tls, 0x14, session_cookie);
    poc_tls_put_u8 (tls, 0x1c, 2u);
    poc_tls_put_u64(tls, 0x20, POC_USER_PERM_FLAGS);
    poc_tls_put_u64(tls, 0x40, tmem_size);
}

static inline void poc_pack_0081_user_init(void* tls, uint32_t tmem_handle,
                                           uint64_t session_cookie, uint64_t tmem_size) {
    memset(tls, 0, 0x40);
    poc_tls_put_u64(tls, 0x00, 0x8000000c00000014ULL);
    poc_tls_put_u32(tls, 0x08, 2u);
    poc_tls_put_u32(tls, 0x0c, tmem_handle);
    poc_tls_put_u64(tls, 0x10, session_cookie);
    poc_tls_put_u64(tls, 0x18, POC_USER_PERM_FLAGS);
    poc_tls_put_u64(tls, 0x38, tmem_size);
}

static inline void poc_pack_user_bind_proc(void* tls, uint32_t self_proc) {
    poc_tls_put_u64(tls, 0x00, 0x800000000000001bULL);
    poc_tls_put_u32(tls, 0x08, 2u);
    poc_tls_put_u32(tls, 0x0c, self_proc);
}

static inline void poc_pack_quick_read_syncpt(void* tls, uint32_t syncpt_id_inv) {
    poc_tls_put_u64(tls, 0x00, 0x0000000100000077ULL);
    poc_tls_put_u32(tls, 0x08, syncpt_id_inv);
}

static inline uint32_t poc_parse_quick_read_syncpt(const void* tls, uint64_t* out_val) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_val) *out_val = poc_tls_get_u64(tls, 0x0c);
    return res;
}

static inline void poc_pack_quick_wait_fence(void* tls, uint32_t waiter_slot, const PocSyncFence* fence) {
    memset(tls, 0, 0x1c);
    poc_tls_put_u64(tls, 0x00, 0x00000005000000d9ULL);
    poc_tls_put_u32(tls, 0x08, waiter_slot);
    poc_tls_put_u32(tls, 0x0c, fence->syncpt_id_inv);
    poc_tls_put_u64(tls, 0x10, fence->threshold);
    poc_tls_put_u8 (tls, 0x18, fence->fence_type);
}

static inline void poc_pack_0083_query_nv12_size(void* tls, const PocSurfaceDesc* desc, uint32_t buf_count) {
    poc_tls_put_u64(tls, 0x00, 0x000000110000038bULL);
    memcpy((uint8_t*)tls + 0x08, desc, sizeof(*desc));
    poc_tls_put_u32(tls, 0x48, buf_count);
}

static inline void poc_pack_0081_query_enc_size(void* tls, const PocSurfaceDesc* desc, uint32_t buf_count) {
    poc_tls_put_u64(tls, 0x00, 0x0000001100000453ULL);
    memcpy((uint8_t*)tls + 0x08, desc, sizeof(*desc));
    poc_tls_put_u32(tls, 0x48, buf_count);
}

static inline uint32_t poc_parse_query_surface_size(const void* tls, uint64_t* out_size, uint64_t* out_align) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_size)  *out_size  = poc_tls_get_u64(tls, 0x0c);
    if (out_align) *out_align = poc_tls_get_u64(tls, 0x14);
    return res;
}

static inline void poc_pack_alloc_mempool(void* tls, uint8_t mem_type, uint64_t tmem_size) {
    memset(tls, 0, 0x14);
    poc_tls_put_u64(tls, 0x00, 0x000000030000007fULL);
    poc_tls_put_u8 (tls, 0x08, mem_type);
    poc_tls_put_u64(tls, 0x0c, tmem_size);
}

static inline void poc_pack_map_mempool_tmem(void* tls, uint32_t tmem_handle, uint32_t mempool_id,
                                             uint64_t tmem_size, uint64_t offset) {
    poc_tls_put_u64(tls, 0x00, 0x8000000500000081ULL);
    poc_tls_put_u32(tls, 0x08, 2u);
    poc_tls_put_u32(tls, 0x0c, tmem_handle);
    poc_tls_put_u32(tls, 0x10, mempool_id);
    poc_tls_put_u64(tls, 0x14, tmem_size);
    poc_tls_put_u64(tls, 0x1c, offset);
}

static inline void poc_pack_0083_alloc_nv12_surface(void* tls, const PocSurfaceDesc* desc,
                                                    uint32_t buf_count, uint32_t mempool_id) {
    poc_tls_put_u64(tls, 0x00, 0x000000120000033bULL);
    memcpy((uint8_t*)tls + 0x08, desc, sizeof(*desc));
    poc_tls_put_u32(tls, 0x48, buf_count);
    poc_tls_put_u32(tls, 0x4c, mempool_id);
}

static inline void poc_pack_0081_alloc_enc_surface(void* tls, const PocSurfaceDesc* desc,
                                                   uint32_t buf_count, uint32_t mempool_id) {
    poc_tls_put_u64(tls, 0x00, 0x0000001200000403ULL);
    memcpy((uint8_t*)tls + 0x08, desc, sizeof(*desc));
    poc_tls_put_u32(tls, 0x48, buf_count);
    poc_tls_put_u32(tls, 0x4c, mempool_id);
}

static inline void poc_pack_0083_open_vi2_cap(void* tls, uint32_t role) {
    poc_tls_put_u64(tls, 0x00, 0x0000000100000332ULL);
    poc_tls_put_u32(tls, 0x08, role);
}

static inline void poc_pack_0083_reg_enc_surface(void* tls, uint32_t base_surface_id, uint32_t buf_count) {
    poc_tls_put_u64(tls, 0x00, 0x000000020000040dULL);
    poc_tls_put_u32(tls, 0x08, base_surface_id);
    poc_tls_put_u32(tls, 0x0c, buf_count);
}

static inline void poc_pack_vi2_reg_target(void* tls, uint64_t target_id,
                                           uint64_t buf_count, uint32_t release_slot) {
    poc_tls_put_u64(tls, 0x00, 0x0000000500000089ULL);
    poc_tls_put_u64(tls, 0x08, target_id);
    poc_tls_put_u64(tls, 0x10, buf_count);
    poc_tls_put_u32(tls, 0x18, release_slot);
}

static inline void poc_pack_vi2_reg_stream(void* tls, uint64_t stream_fourcc, uint32_t release_slot) {
    poc_tls_put_u64(tls, 0x00, 0x0000000300000077ULL);
    poc_tls_put_u64(tls, 0x08, stream_fourcc);
    poc_tls_put_u32(tls, 0x10, release_slot);
}

static inline void poc_pack_vi2_queue_capture(void* tls, uint64_t stream_fourcc,
                                              const PocVi2CaptureRequest* req) {
    poc_tls_put_u64(tls, 0x00, 0x0000002600000084ULL);
    poc_tls_put_u64(tls, 0x08, stream_fourcc);
    memcpy((uint8_t*)tls + 0x10, req, sizeof(*req));
}

static inline uint32_t poc_parse_fence_reply(const void* tls, PocSyncFence* out_fence) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_fence) memcpy(out_fence, (const uint8_t*)tls + 0x0c, sizeof(*out_fence));
    return res;
}

static inline void poc_pack_vi2_get_frame_info(void* tls, uint64_t target_id, uint8_t buf_slot) {
    memset(tls, 0, 0x14);
    poc_tls_put_u64(tls, 0x00, 0x0000000300000093ULL);
    poc_tls_put_u64(tls, 0x08, target_id);
    poc_tls_put_u8 (tls, 0x10, buf_slot);
}

static inline uint32_t poc_parse_vi2_frame_info(const void* tls, PocVi2CaptureFrameInfo* out_info) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_info) memcpy(out_info, (const uint8_t*)tls + 0x0c, sizeof(*out_info));
    return res;
}

static inline void poc_pack_vi2_drain_release(void* tls, void* bitmap_buf, size_t bitmap_size) {
    poc_tls_put_u64(tls, 0x00, 0x0000000001000025ULL);
    poc_tls_put_buf_desc(tls, 0x08, (uintptr_t)bitmap_buf, bitmap_size, 0u);
}

static inline void poc_pack_enc_attach_tmem(void* tls, uint32_t tmem_handle, uint64_t tmem_size, uint32_t flags) {
    poc_tls_put_u64(tls, 0x00, 0x8000000300000074ULL);
    poc_tls_put_u32(tls, 0x08, 2u);
    poc_tls_put_u32(tls, 0x0c, tmem_handle);
    poc_tls_put_u64(tls, 0x10, tmem_size);
    poc_tls_put_u32(tls, 0x18, flags);
}

static inline void poc_pack_enc_configure(void* tls, const void* mime_str, size_t mime_len,
                                          const PocEncoderConfig* cfg) {
    poc_tls_put_u64(tls, 0x00, 0x0000001000100075ULL);
    poc_tls_put_buf_desc(tls, 0x08, (uintptr_t)mime_str, mime_len, 0u);
    memcpy((uint8_t*)tls + 0x14, cfg, sizeof(*cfg));
}

static inline uint32_t poc_parse_enc_max_output(const void* tls, uint64_t* out_max_size) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_max_size) *out_max_size = poc_tls_get_u64(tls, 0x0c);
    return res;
}

static inline void poc_pack_enc_dynamic_cfg(void* tls, const PocEncoderDynamicConfig* dyn) {
    poc_tls_put_u64(tls, 0x00, 0x000000100000007fULL);
    memcpy((uint8_t*)tls + 0x08, dyn, sizeof(*dyn));
}

static inline void poc_pack_enc_submit_frame(void* tls, const PocEncoderSubmitFrame* sub) {
    poc_tls_put_u64(tls, 0x00, 0x000000100000007cULL);
    memcpy((uint8_t*)tls + 0x08, sub, sizeof(*sub));
}

static inline void poc_pack_enc_read_output(void* tls, void* out_buf, size_t out_buf_size) {
    poc_tls_put_u64(tls, 0x00, 0x000000000100007eULL);
    poc_tls_put_buf_desc(tls, 0x08, (uintptr_t)out_buf, out_buf_size, 0u);
}

static inline uint32_t poc_parse_enc_read_output(const void* tls, PocEncoderOutputMeta* out_meta) {
    uint32_t res = poc_tls_get_u32(tls, 0x08);
    if (out_meta) {
        out_meta->result          = res;
        out_meta->actual_bytes    = poc_tls_get_u64(tls, 0x0c);
        out_meta->remaining_count = poc_tls_get_u64(tls, 0x14);
        out_meta->flags           = poc_tls_get_u64(tls, 0x1c);
        out_meta->pts_ns          = poc_tls_get_u64(tls, 0x24);
    }
    return res;
}

static inline bool poc_h264_starts_with_sps(const uint8_t* data, size_t len) {
    if (len >= 5 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) {
        return (data[4] & 0x1fu) == 7u;
    }
    if (len >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 1) {
        return (data[3] & 0x1fu) == 7u;
    }
    return false;
}

static inline bool poc_h264_ends_with_aud(const uint8_t* data, size_t len) {
    static const uint8_t kAud[6] = { 0x00, 0x00, 0x00, 0x01, 0x09, 0x30 };
    return (len >= sizeof(kAud)) && (memcmp(data + len - sizeof(kAud), kAud, sizeof(kAud)) == 0);
}

static inline bool poc_h264_cache_csd(const uint8_t* raw_nal, size_t raw_len,
                                      uint8_t* csd_buf, size_t csd_cap, size_t* csd_len) {
    if (!raw_nal || raw_len == 0 || raw_len > csd_cap || !csd_buf || !csd_len) {
        return false;
    }
    memcpy(csd_buf, raw_nal, raw_len);
    *csd_len = raw_len;
    return true;
}

static inline size_t poc_h264_format_access_unit(uint8_t* dst, size_t dst_cap,
                                                 const uint8_t* raw_nal, size_t raw_len,
                                                 uint64_t enc_flags,
                                                 const uint8_t* csd_buf, size_t csd_len,
                                                 bool force_prepend_csd) {
    static const uint8_t kAud[6] = { 0x00, 0x00, 0x00, 0x01, 0x09, 0x30 };
    if (!dst || !raw_nal || raw_len == 0) return 0;

    bool is_idr   = (enc_flags & POC_ENC_FLAG_IDR) != 0;
    bool need_csd = (is_idr || force_prepend_csd) && csd_buf && csd_len > 0 &&
                    !poc_h264_starts_with_sps(raw_nal, raw_len);
    bool need_aud = !poc_h264_ends_with_aud(raw_nal, raw_len);

    size_t total = raw_len + (need_csd ? csd_len : 0) + (need_aud ? sizeof(kAud) : 0);
    if (total > dst_cap) return 0;

    size_t pos = 0;
    if (need_csd) {
        memcpy(dst + pos, csd_buf, csd_len);
        pos += csd_len;
    }
    memcpy(dst + pos, raw_nal, raw_len);
    pos += raw_len;
    if (need_aud) {
        memcpy(dst + pos, kAud, sizeof(kAud));
        pos += sizeof(kAud);
    }
    return pos;
}
