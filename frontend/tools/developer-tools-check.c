/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/developer_tools.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
int main(void)
{
    char dir[] = "/tmp/brickby-devtools-check-XXXXXX";
    char marker[256], service[256], state[256];
    assert(mkdtemp(dir));
    snprintf(marker, sizeof marker, "%s/boot", dir);
    snprintf(service, sizeof service, "%s/service", dir);
    snprintf(state, sizeof state, "%s/running", dir);
    FILE *f = fopen(service, "w");
    assert(f);
    fprintf(f, "#!/bin/sh\ncase \"$1\" in\nstatus) test -f '%s';;\nstart) touch '%s';;\nstop) rm -f '%s';;\nesac\n", state, state, state);
    assert(fclose(f) == 0 && chmod(service, 0700) == 0);
    assert(devtools_status(service) == DEVTOOLS_OFF);
    assert(devtools_boot_status(marker) == DEVTOOLS_OFF);
    assert(devtools_set_access(service, true));
    assert(devtools_boot_status(marker) == DEVTOOLS_OFF);
    assert(devtools_set_boot(marker, true));
    assert(devtools_set_access(service, false));
    assert(devtools_boot_status(marker) == DEVTOOLS_ON);
    assert(devtools_set_boot(marker, false));
    assert(devtools_status(service) == DEVTOOLS_OFF);
    assert(devtools_set_boot(marker, false));
    assert(mkdir(marker, 0700) == 0);
    assert(devtools_boot_status(marker) == DEVTOOLS_UNKNOWN);
    assert(!devtools_set_boot(marker, true));
    assert(rmdir(marker) == 0);
    assert(unlink(service) == 0);
    assert(devtools_status(service) == DEVTOOLS_UNKNOWN);
    assert(!devtools_set_access(service, true));
    assert(rmdir(dir) == 0);
    puts("developer tools: all passed");
}
