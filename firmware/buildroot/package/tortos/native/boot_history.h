#ifndef BRICKBY_BOOT_HISTORY_H
#define BRICKBY_BOOT_HISTORY_H
#include <stdint.h>
int64_t boot_elapsed_ms(void);
void boot_history_submit(int64_t input_ms, int64_t shelf_ms);
#endif
