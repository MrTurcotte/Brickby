/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include "diatom.h"

void diatom_port_log(diatom_log_level level, const char *msg)
{
    (void)level; (void)msg;
}

static void run_line(int fd, const char *line, bool enabled, bool palette)
{
    diatom_msg m;
    size_t len = strlen(line);
    assert(write(fd, line, len) == (ssize_t)len);
    assert(diatom_proto_poll(&m, 1000, false) == DIATOM_MSG_RUN);
    assert(m.status_hotkey == enabled);
    assert(m.palette_hotkeys == palette);
}

int main(void)
{
    char dir[] = "/tmp/brickby-status-proto-XXXXXX";
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    diatom_msg m;
    assert(mkdtemp(dir));
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/socket", dir);
    assert(diatom_proto_listen(addr.sun_path));
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);
    assert(connect(fd, (struct sockaddr *)&addr, sizeof addr) == 0);
    assert(diatom_proto_poll(&m, 1000, false) == DIATOM_MSG_NONE);
    assert(diatom_proto_connected());
    run_line(fd, "RUN\tstatus_hotkey=1\tpalette_hotkeys=1\n", true, true);
    run_line(fd, "RUN\tpalette_hotkeys=1\n", false, true);
    run_line(fd, "RUN\tstatus_hotkey=0\n", false, false);
    run_line(fd, "RUN\tstatus_hotkey=1\n", true, false);
    run_line(fd, "RUN\tstatus_hotkey=bogus\n", false, false);
    close(fd);
    diatom_proto_close();
    assert(rmdir(dir) == 0);
    puts("status protocol: all passed");
    return 0;
}
