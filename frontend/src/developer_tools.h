/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_DEVELOPER_TOOLS_H
#define BRICKBY_DEVELOPER_TOOLS_H
#include <stdbool.h>
#include <stddef.h>

#include "brickby-paths.h"

#define DEVTOOLS_SERVICE "/etc/init.d/brickby-ssh"
#define DEVTOOLS_BOOT_MARKER BRICKBY_APP_DIR "/ssh.enabled"

typedef enum { DEVTOOLS_UNKNOWN = -1, DEVTOOLS_OFF = 0, DEVTOOLS_ON = 1 } devtools_state;
bool devtools_available(void);
bool devtools_prepare(const char *service);
devtools_state devtools_status(const char *service);
bool devtools_set_access(const char *service, bool enabled);
devtools_state devtools_boot_status(const char *marker);
bool devtools_set_boot(const char *marker, bool enabled);
bool devtools_ip(char *out, size_t size);
#endif
