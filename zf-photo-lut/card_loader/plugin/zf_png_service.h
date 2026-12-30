/* SPDX-License-Identifier: GPL-3.0-only */
/* Z52-Aligned LiveView HUD [PC] -> [PC] LUT PNG Icon Replacement Service (Nikon Zf C3.01).
 * Pure-RO (.data = 0, .bss = 0); all atomic call slots live in WBWA 0x0A02817800. */
#ifndef ZF_PNG_SERVICE_H
#define ZF_PNG_SERVICE_H

#include <stdint.h>
#include "zf_isp_mipu_addrs.h"

#define ZF_PNG_SERVICE_MAGIC     0x5A46504Eu /* "ZFPN" */
#define ZF_PNG_SERVICE_VERSION   1u
#define ZF_PNG_MAX_ACTIVE_CALLS  8u

#define ZF_PNG_VARIANT_SOLID     0u
#define ZF_PNG_VARIANT_OUTLINE   1u

typedef struct {
    uint32_t in_use;     /* atomic 0=free, 1=locked, 2=ready */
    int32_t  icon_id;
    uint32_t variant;    /* ZF_PNG_VARIANT_SOLID / OUTLINE */
    uint32_t _pad0;
    uint64_t call_token; /* (uint64_t)(uintptr_t)regs */
    uint64_t idx_va;     /* regs[0] (int32_t *idx_ptr) */
    uint64_t out_va;     /* regs[1] (asset descriptor out) */
} ZfPngCallSlot;

_Static_assert(sizeof(ZfPngCallSlot) == 40u, "ZfPngCallSlot must be 40 bytes");

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t before_calls;
    uint32_t after_calls;
    uint32_t matched_calls;
    uint32_t paired_after;
    uint32_t replaced_calls;
    uint32_t passthru_after;
    uint32_t overflow_skips;
    uint32_t invalid_before;
    uint32_t active_count;
    uint32_t max_depth_seen;
    uint32_t _reserved[4];
    ZfPngCallSlot slots[ZF_PNG_MAX_ACTIVE_CALLS];
} ZfPngServiceState;

_Static_assert(sizeof(ZfPngServiceState) == 384u, "ZfPngServiceState must be 384 bytes");
_Static_assert(sizeof(ZfPngServiceState) <= ZF_PNG_SERVICE_RAM_SIZE, "ZfPngServiceState exceeds WBWA slot");

static inline volatile ZfPngServiceState *zf_png_service_state(void)
{
    return (volatile ZfPngServiceState *)(uintptr_t)ZF_PNG_SERVICE_RAM_VA;
}

void zf_png_service_init(void);
void zf_png_service_before(uint64_t *regs);
void zf_png_service_after(uint64_t *regs);

#endif /* ZF_PNG_SERVICE_H */
