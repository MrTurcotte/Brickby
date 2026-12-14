#ifndef BRICK_GPU_POLICY_H
#define BRICK_GPU_POLICY_H

#include "diatom_port.h"

#define BB_GPU_RECOVERY_DELAY_US 500000ull

/* Only fast-forward fallbacks arm recovery. Consume one attempt after a
 * continuous quiet interval; a failed attempt stays on CPU until handover. */
typedef struct {
    bool pending, quiet;
    uint64_t since;
} bb_gpu_recovery;

static inline void bb_gpu_recovery_arm(bb_gpu_recovery *r)
{
    *r = (bb_gpu_recovery){ .pending = true };
}

static inline void bb_gpu_recovery_cancel(bb_gpu_recovery *r)
{
    *r = (bb_gpu_recovery){0};
}

static inline void bb_gpu_recovery_fast(bb_gpu_recovery *r)
{
    r->quiet = false;
}

static inline bool bb_gpu_recovery_ready(bb_gpu_recovery *r, bool fast, uint64_t now)
{
    if (!r->pending) return false;
    if (fast) { bb_gpu_recovery_fast(r); return false; }
    if (!r->quiet || now < r->since) {
        r->quiet = true;
        r->since = now;
        return false;
    }
    if (now - r->since < BB_GPU_RECOVERY_DELAY_US) return false;
    bb_gpu_recovery_cancel(r);
    return true;
}


/* NULL means GPU eligible. Non-NULL is a stable CPU selection reason.
 * Shader support takes priority over interpolation: PT/LCD have their own
 * sampling rules. No GPU clock or governor changes are made here. */
static inline const char *bb_gpu_cpu_reason(bool force_cpu, bool fast,
    bool software_shader, bool lcd, bool pt_selected, bool pt_supported,
    int w, int h, diatom_rect dst, diatom_filter filter,
    int panel_w, int panel_h, bool flip_ok, double core_fps)
{
    if (force_cpu) return "software override";
    if (fast) return "fast-forward active";
    /* On Brick, the measured 61.1679 Hz SGB cadence regresses even with
     * plain GPU bilinear. Prefer CPU narrowly for that nominal timing;
     * ordinary 59.7275 Hz GB/GBA and other rates keep the existing policy.
     * The underlying presentation wait has not yet been isolated. */
    if (core_fps >= 61.1579 && core_fps <= 61.1779)
        return "SGB-rate timing preferred on CPU";
    if (w <= 0 || h <= 0) return "invalid source dimensions";
    if (filter != DIATOM_FILTER_NEAREST && filter != DIATOM_FILTER_BILINEAR &&
        filter != DIATOM_FILTER_SHARP) return "unsupported interpolation";
    if (dst.x < 0 || dst.y < 0 || dst.w <= 0 || dst.h <= 0 ||
        dst.x > panel_w - dst.w || dst.y > panel_h - dst.h)
        return "destination outside panel";
    if (!flip_ok) return "framebuffer flip unavailable";
    if (pt_selected && !pt_supported) return "PT parameters unsupported (glare/sheen or invalid)";
    if (pt_selected && (w > 256 || h > 256)) return "PT source exceeds 256x256";
    if (software_shader && !lcd && !pt_selected) return "software shader active";
    if (!software_shader && !lcd && !pt_selected) {
        if (filter == DIATOM_FILTER_NEAREST) return "nearest preferred on CPU";
        if (filter == DIATOM_FILTER_SHARP && !(dst.w % w) && !(dst.h % h))
            return "integer sharp preferred on CPU";
    }
    return NULL;
}
#endif
