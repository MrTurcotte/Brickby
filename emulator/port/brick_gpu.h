#ifndef BRICK_GPU_H
#define BRICK_GPU_H
#include "diatom_port.h"
/* Experimental SDL/GLES presenter. All calls belong to the port's main thread. */
bool bb_gpu_open(int panel_w, int panel_h);
bool bb_gpu_active(void);
/* Experimental LCD3x: NULL disables. CPU-side parameter range validation. */
bool bb_gpu_lcd_supported(const float *params, int nparams);
bool bb_gpu_lcd(const float *params);
/* PT preview: glare/sheen and source sizes >256 remain on CPU. */
bool bb_gpu_pt_supported(const float *params, int nparams);
bool bb_gpu_pt(const float *params);
bool bb_gpu_present(const void *src, int w, int h, size_t pitch,
                    diatom_pixfmt fmt, diatom_rect dst, diatom_filter filter);
/* Full-panel straight-alpha BGRA bezel; NULL hides it. */
bool bb_gpu_bezel(const uint8_t *bgra, uint64_t generation);
/* Straight-alpha BGRA notice in panel coordinates; caller supplies a new
 * generation on each replacement. NULL hides it. Pixels are not retained. */
bool bb_gpu_notice(const uint8_t *bgra, diatom_rect rect, uint64_t generation);
/* Native volume/brightness bar and blinking low-battery disc. */
bool bb_gpu_indicators(bool gain, int level, int max, int kind, bool dot);
bool bb_gpu_capture(const char *path);
/* Close only video; retain last tightly packed source for the CPU handover. */
void bb_gpu_close(void);
bool bb_gpu_last(const void **src, int *w, int *h, size_t *pitch,
                 diatom_pixfmt *fmt, diatom_rect *dst, diatom_filter *filter);
void bb_gpu_free(void);
#endif
