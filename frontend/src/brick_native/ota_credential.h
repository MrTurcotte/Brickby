/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_OTA_CREDENTIAL_H
#define BRICKBY_OTA_CREDENTIAL_H

#include <stdbool.h>

enum ota_credential_result {
    OTA_CREDENTIAL_CANCELLED, OTA_CREDENTIAL_INVALID,
    OTA_CREDENTIAL_UNAVAILABLE, OTA_CREDENTIAL_SUBMITTED
};

/* Synchronous, private-development entry. The empty edit buffer is writable
 * only during edit. Submit borrows the read descriptor only for its call. */
enum ota_credential_result ota_credential_prompt(bool (*edit)(char *,int,void *),
                                                 void (*submit)(int,void *),void *context);

#endif
