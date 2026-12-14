/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "developer_tools.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

bool devtools_available(void) { return access(DEVTOOLS_SERVICE, X_OK) == 0; }

/* Fixed argv, no shell interpolation. Only invoked on opening/refreshing the
 * Developer Tools page or by an explicit action, not during gameplay. */
static int service_command(const char *service, const char *action)
{
    pid_t pid = fork();
    int status;
    if (pid < 0) return -1;
    if (pid == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            (void)dup2(fd, STDIN_FILENO);
            (void)dup2(fd, STDOUT_FILENO);
            (void)dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) close(fd);
        }
        execl(service, service, action, (char *)NULL);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool devtools_prepare(const char *service) { return service_command(service, "prepare") == 0; }

devtools_state devtools_status(const char *service)
{
    int rc = service_command(service, "status");
    return rc == 0 ? DEVTOOLS_ON : rc == 1 ? DEVTOOLS_OFF : DEVTOOLS_UNKNOWN;
}

bool devtools_set_access(const char *service, bool enabled)
{
    return service_command(service, enabled ? "start" : "stop") == 0 &&
           devtools_status(service) == (enabled ? DEVTOOLS_ON : DEVTOOLS_OFF);
}

devtools_state devtools_boot_status(const char *marker)
{
    struct stat st;
    if (lstat(marker, &st) == 0) return S_ISREG(st.st_mode) ? DEVTOOLS_ON : DEVTOOLS_UNKNOWN;
    return errno == ENOENT ? DEVTOOLS_OFF : DEVTOOLS_UNKNOWN;
}

bool devtools_set_boot(const char *marker, bool enabled)
{
    devtools_state old = devtools_boot_status(marker);
    if (old == DEVTOOLS_UNKNOWN) return false;
    if (old == (enabled ? DEVTOOLS_ON : DEVTOOLS_OFF)) return true;
    if (enabled) {
        int fd = open(marker, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) return false;
        int rc = fsync(fd), closed = close(fd);
        if (rc || closed) { (void)unlink(marker); return false; }
    } else if (unlink(marker) != 0) return false;
    /* This is a rare explicit user action, not a periodic disk write. */
    sync();
    return devtools_boot_status(marker) == (enabled ? DEVTOOLS_ON : DEVTOOLS_OFF);
}

bool devtools_ip(char *out, size_t size)
{
    struct ifaddrs *list, *p;
    char fallback[INET_ADDRSTRLEN] = "";
    if (!size) return false;
    out[0] = '\0';
    if (getifaddrs(&list) != 0) return false;
    for (p = list; p; p = p->ifa_next) {
        char addr[INET_ADDRSTRLEN];
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET ||
            !(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
        struct sockaddr_in *in = (struct sockaddr_in *)p->ifa_addr;
        if (in->sin_addr.s_addr == INADDR_ANY ||
            !inet_ntop(AF_INET, &in->sin_addr, addr, sizeof addr)) continue;
        if (!strcmp(p->ifa_name, "wlan0")) {
            snprintf(out, size, "%s", addr);
            break;
        }
        if (!fallback[0]) snprintf(fallback, sizeof fallback, "%s", addr);
    }
    freeifaddrs(list);
    if (!out[0] && fallback[0]) snprintf(out, size, "%s", fallback);
    return out[0] != '\0';
}
