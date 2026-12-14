/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "updater.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef BRICK_OTA_EXECUTABLE
#define BRICK_OTA_EXECUTABLE "/usr/sbin/brickby-ota"
#endif

#ifndef BRICK_UPDATE_EXECUTABLE
#define BRICK_UPDATE_EXECUTABLE "/usr/sbin/brickby-update"
#endif

#define PACKAGE_CAP (UINT64_C(96) * 1024 * 1024)
#define SLOT_BYTES (UINT64_C(256) * 1024 * 1024)
enum { RECORD_CAP = 256, OUTPUT_CAP = 32 * 1024, PUMP_BYTES = 4096 };

enum native_error { NATIVE_NONE, NATIVE_REFUSED, NATIVE_CANCELLED, NATIVE_UNCERTAIN,
                    NATIVE_TRIAL_UNCERTAIN, NATIVE_UNKNOWN };

static struct updater_local local;
static struct {
    struct updater_view view;
    struct updater_local observed;
    enum updater_local_state guard;
    char expected_version[129];
    struct updater_release available;
    char tag[65], line[RECORD_CAP + 1];
    enum updater_operation operation;
    enum updater_state terminal;
    enum native_error native_error;
    const char *detail;
    pid_t pid;
    int fd, exit_code, expected_exit, native_exit;
    unsigned used, captured;
    bool reaped, eof, invalid, cancel_sent;
} op;

static bool tag_valid(const char *s)
{
    if (!s) return false;
    size_t len = strnlen(s, 65);
    return len >= 13 && len <= 64 && s[0] == 'r' && s[11] == '-' &&
           strspn(s + 1, "0123456789") == 10 && strspn(s + 1, "0") < 10 &&
           strspn(s + 12, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == len - 12;
}

static bool digest_valid(const char *s)
{
    return strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64;
}

static bool number(const char *s, uint64_t *out)
{
    if (!*s || (s[0] == '0' && s[1])) return false;
    uint64_t value = 0;
    for (; *s; s++) {
        unsigned digit = (unsigned char)*s - '0';
        if (digit > 9 || value > (UINT64_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *out = value;
    return true;
}

static void terminal(enum updater_state state, int exit_code, const char *detail)
{
    op.terminal = state;
    op.expected_exit = exit_code;
    op.detail = detail;
}

static bool discovery_record(char **f, unsigned count)
{
    if (count == 2 && !strcmp(f[1], "checking") && op.view.phase == UPDATER_STARTING) {
        op.view.phase = UPDATER_CHECKING;
        return true;
    }
    if (op.view.phase != UPDATER_CHECKING) return false;
    if (count == 2 && !strcmp(f[1], "no-update")) {
        terminal(UPDATER_NO_UPDATE, 0, NULL);
        return true;
    }
    struct updater_release *r = &op.available;
    if (count != 7 || strcmp(f[1], "available") || !tag_valid(f[2]) ||
        !number(f[3], &r->release_id) || !r->release_id ||
        !number(f[4], &r->asset_id) || !r->asset_id ||
        !number(f[5], &r->size) || !r->size || r->size > PACKAGE_CAP || !digest_valid(f[6]))
        return false;
    strcpy(r->tag, f[2]);
    strcpy(r->sha256, f[6]);
    terminal(UPDATER_AVAILABLE, 0, NULL);
    return true;
}

static bool installer_outcome(const char *s)
{
    uint64_t code;
    if (op.view.phase < UPDATER_HANDOFF || op.native_exit >= 0 || !number(s, &code)) return false;
    if (!code) {
        if (op.view.phase != UPDATER_READY || op.native_error != NATIVE_NONE) return false;
        terminal(UPDATER_INSTALLED, 0, NULL);
    } else if (code == 17) {
        /* The coordinator can cancel between the handoff record and exec. */
        if (op.native_error != NATIVE_CANCELLED &&
            (op.native_error != NATIVE_NONE || op.view.phase != UPDATER_HANDOFF)) return false;
    } else if (code == 19) {
        if (op.native_error != NATIVE_TRIAL_UNCERTAIN) return false;
    } else if (code != 1 || (op.native_error != NATIVE_REFUSED &&
                              op.native_error != NATIVE_UNCERTAIN && op.native_error != NATIVE_UNKNOWN)) {
        return false;
    }
    op.native_exit = (int)code;
    return true;
}

static bool ota_error(const char *s)
{
    if (op.view.phase >= UPDATER_HANDOFF) {
        if (op.native_exit == 17 && !strcmp(s, "installer-cancelled"))
            terminal(UPDATER_CANCELLED, 17, "cancelled");
        else if (op.native_exit == 19 && !strcmp(s, "installer-publication-uncertain"))
            terminal(UPDATER_UNCERTAIN, 19, "publication-uncertain");
        else if (op.native_exit == 1 && !strcmp(s, "installer-refused-inspect-bbinstall1")) {
            if (op.native_error == NATIVE_REFUSED)
                terminal(UPDATER_FAILED, 18, "installer-refused");
            else
                terminal(UPDATER_UNCERTAIN, 18, op.native_error == NATIVE_UNKNOWN ?
                         "unknown-installer-error" : "publication-uncertain");
        }
        else return false;
        return true;
    }

    enum { DISCOVERY = 1, INSTALL = 2, BOTH = 3 };
    static const struct { const char *name; int code; unsigned modes; } reasons[] = {
        {"selected-asset-missing", 10, DISCOVERY}, {"no-selected-asset", 10, INSTALL},
        {"metadata-or-transport-integrity", 11, BOTH},
        {"usage-discover-or-inspect-or-install-canonical-tag", 11, BOTH},
        {"delivery-busy", 12, BOTH}, {"installer-not-ready", 12, INSTALL},
        {"network", 13, BOTH}, {"rate-limited", 13, BOTH},
        {"worker-failed", 13, BOTH}, {"connector-failed", 13, BOTH},
        {"worker-timeout", 13, DISCOVERY}, {"connector-timeout", 13, DISCOVERY},
        {"worker-result", 13, DISCOVERY}, {"protocol-output", 13, DISCOVERY},
        {"release-floor-unavailable", 14, DISCOVERY}, {"owner-required", 14, BOTH},
        {"protected-stdin-required", 14, BOTH}, {"worker-isolation", 14, BOTH},
        {"authorization-or-inaccessible", 14, BOTH}, {"connector-isolation", 14, BOTH},
        {"tls-or-clock", 15, BOTH}, {"runtime-directory", 16, BOTH},
        {"discovery-ipc", 16, DISCOVERY}, {"download-storage", 16, INSTALL},
        {"storage", 16, INSTALL}, {"insufficient-memory", 16, INSTALL}, {"cancelled", 17, BOTH}
    };
    unsigned mode = op.operation == UPDATER_DISCOVER ? DISCOVERY : INSTALL;
    if (op.view.phase == UPDATER_DOWNLOADED) return false;
    if (mode == DISCOVERY && op.view.phase == UPDATER_STARTING &&
        strcmp(s, "usage-discover-or-inspect-or-install-canonical-tag") &&
        strcmp(s, "owner-required") && strcmp(s, "protected-stdin-required") &&
        strcmp(s, "runtime-directory") && strcmp(s, "delivery-busy") &&
        strcmp(s, "protocol-output")) return false;
    if (op.native_error != NATIVE_NONE && strcmp(s, "installer-not-ready")) return false;
    if (!strcmp(s, "installer-not-ready") && op.view.phase != UPDATER_STARTING) return false;
    for (size_t i = 0; i < sizeof reasons / sizeof reasons[0]; i++) {
        if (!(mode & reasons[i].modes) || strcmp(s, reasons[i].name)) continue;
        terminal(reasons[i].code == 17 ? UPDATER_CANCELLED : UPDATER_FAILED,
                 reasons[i].code, reasons[i].name);
        return true;
    }
    return false;
}

static bool install_record(char **f, unsigned count)
{
    uint64_t bytes, total;
    enum updater_phase phase = op.view.phase;
    if (count == 3 && !strcmp(f[1], "discovering") && phase == UPDATER_STARTING &&
        op.native_error == NATIVE_NONE && !strcmp(f[2], op.tag)) {
        op.view.phase = UPDATER_RESOLVING;
        return true;
    }
    if (count == 5 && !strcmp(f[1], "discovered") && phase == UPDATER_RESOLVING &&
        !strcmp(f[2], op.tag) && number(f[3], &bytes) && bytes && number(f[4], &total) &&
        total && total <= PACKAGE_CAP) {
        op.view.phase = UPDATER_DOWNLOADING;
        op.view.total = total;
        return true;
    }
    if (count == 4 && phase == UPDATER_DOWNLOADING && number(f[2], &bytes)) {
        if (!strcmp(f[1], "downloading") && number(f[3], &total) &&
            bytes > op.view.bytes && bytes <= total && total == op.view.total) {
            op.view.bytes = bytes;
            return true;
        }
        if (!strcmp(f[1], "downloaded") && bytes == op.view.total && digest_valid(f[3])) {
            op.view.phase = UPDATER_DOWNLOADED;
            op.view.bytes = bytes;
            return true;
        }
    }
    if (count == 2 && !strcmp(f[1], "handoff") && phase == UPDATER_DOWNLOADED) {
        op.view.phase = UPDATER_HANDOFF;
        op.view.bytes = op.view.total = 0;
        return true;
    }
    return count == 3 && !strcmp(f[1], "installer-exit") && installer_outcome(f[2]);
}

/* Ordinary install-fd errors from Plastron's native.c, package.c and install.c.
 * Each reason must be known before it can establish an ordinary failure. */
static bool known_refusal(const char *reason)
{
    static const char *const reasons[] = {
        /* Native process, trust and slot setup. */
        "runtime-identity", "shutdown-gate", "crypto-initialization", "state-directory",
        "preparation-busy", "package-open", "immutable-trust", "boot-profile", "staging-memory-budget",
        /* Package snapshot, envelope, compatibility, digest and replay. */
        "source-type", "source-size", "source-read", "staging-unavailable", "staging-write",
        "staging-seals", "staging-allocation", "compressed-digest", "policy-invalid",
        "gzip-header", "gzip-init", "manifest-format", "manifest-fields", "manifest-archive",
        "unknown-key", "incompatible-hardware", "incompatible-boot", "incompatible-state",
        "signature-invalid", "expected-release", "expected-package-digest", "sealed-mismatch",
        "root-size", "root-truncated", "root-format", "root-digest", "image-digest",
        "digest-error", "archive-end", "sink-error", "verified-snapshot-required",
        /* Transaction, confirmed history, slot I/O and definitive publication refusals. */
        "shutdown-or-busy", "transaction-busy", "transaction-state", "transaction-stage",
        "transaction-changed", "release-order", "signed-metadata-missing", "signed-metadata-read",
        "signed-metadata-format", "signed-metadata-identity", "target-open", "target-authorization",
        "target-write", "target-flush", "write-length", "readback", "readback-digest",
        "invalidation-unpublished", "metadata-unpublished", "candidate-unpublished", "trial-unpublished"
    };
    for (size_t i = 0; i < sizeof reasons / sizeof reasons[0]; i++)
        if (!strcmp(reason, reasons[i])) return true;
    return false;
}

static bool native_record(char **f, unsigned count)
{
    if (count != 3 || op.operation != UPDATER_INSTALL ||
        op.native_error != NATIVE_NONE || op.native_exit >= 0) return false;
    enum updater_phase phase = op.view.phase;
    if (!strcmp(f[1], "error")) {
        size_t len = strlen(f[2]);
        if (!len || len > 64 || strspn(f[2], "abcdefghijklmnopqrstuvwxyz0123456789-") != len ||
            (phase != UPDATER_STARTING && (phase < UPDATER_HANDOFF || phase == UPDATER_READY)))
            return false;
        if (!strcmp(f[2], "cancelled")) op.native_error = NATIVE_CANCELLED;
        else if (!strcmp(f[2], "trial-uncertain")) op.native_error = NATIVE_TRIAL_UNCERTAIN;
        else if (len > 10 && !strcmp(f[2] + len - 10, "-uncertain")) op.native_error = NATIVE_UNCERTAIN;
        else if (phase == UPDATER_STARTING || known_refusal(f[2])) op.native_error = NATIVE_REFUSED;
        else op.native_error = NATIVE_UNKNOWN;
        return true;
    }

    static const struct { const char *name; enum updater_phase next; uint64_t first; } progress[] = {
        {"authenticating", UPDATER_AUTHENTICATING, 0}, {"verified", UPDATER_VERIFIED, 0},
        {"invalidating", UPDATER_INVALIDATING, 0}, {"writing", UPDATER_WRITING, 0},
        {"flushing", UPDATER_FLUSHING, SLOT_BYTES}, {"readback", UPDATER_READBACK, 0},
        {"staging", UPDATER_STAGING, SLOT_BYTES}, {"ready", UPDATER_READY, SLOT_BYTES}
    };
    uint64_t bytes;
    if (!number(f[2], &bytes) || bytes > SLOT_BYTES) return false;
    for (size_t i = 0; i < sizeof progress / sizeof progress[0]; i++) {
        if (strcmp(f[1], progress[i].name)) continue;
        enum updater_phase next = progress[i].next;
        if (next == phase) {
            if ((next != UPDATER_WRITING && next != UPDATER_READBACK) || bytes <= op.view.bytes)
                return false;
        } else if (phase + 1 != next || bytes != progress[i].first) return false;
        op.view.phase = next;
        op.view.bytes = bytes;
        op.view.total = next >= UPDATER_WRITING ? SLOT_BYTES : 0;
        return true;
    }
    return false;
}

static bool local_error(const char *s)
{
    if (!strcmp(s, "cancelled"))
        terminal(UPDATER_CANCELLED, 17, "cancelled");
    else if (op.operation == UPDATER_RESTORE &&
             (!strcmp(s,"trial-uncertain") || !strcmp(s,"candidate-uncertain")))
        terminal(UPDATER_UNCERTAIN, !strcmp(s,"trial-uncertain") ? 19 : 1, "publication-uncertain");
    else if (op.operation == UPDATER_ACK &&
             (!strcmp(s,"ack-uncertain") || !strcmp(s,"promotion-uncertain") ||
              !strcmp(s,"inventory-sync")))
        terminal(UPDATER_UNCERTAIN, !strcmp(s,"inventory-sync") ? 1 : 19, "publication-uncertain");
    else if (!strcmp(s,"restore-not-confirmed") && op.operation == UPDATER_RESTORE_STATUS) {
        if (op.view.phase != UPDATER_STARTING) return false;
        terminal(UPDATER_FAILED, 1, "restore-not-confirmed");
    } else if (known_refusal(s) || !strcmp(s,"transaction-sync") || !strcmp(s,"transaction-uncertain") ||
             !strcmp(s,"restore-open") || !strcmp(s,"restore-not-confirmed") ||
             !strcmp(s,"confirmed-open") || !strcmp(s,"inventory-encode") ||
             !strcmp(s,"promotion-unpublished") || !strcmp(s,"ack-unpublished"))
        terminal(UPDATER_FAILED, 1, "native-refused");
    else return false;
    return true;
}

static bool local_readback(uint64_t bytes)
{
    if (op.view.phase == UPDATER_READBACK) {
        if (bytes <= op.view.bytes || bytes > SLOT_BYTES) return false;
    } else {
        if (bytes || (op.operation == UPDATER_ACK ?
            op.view.phase != UPDATER_ACKNOWLEDGING || op.guard != UPDATER_LOCAL_SUCCESS_PENDING :
            op.view.phase != UPDATER_RESTORE_AUTHENTICATING || !op.observed.previous_version[0]))
            return false;
    }
    op.view.phase = UPDATER_READBACK;
    op.view.bytes = bytes;
    op.view.total = SLOT_BYTES;
    return true;
}

static bool local_record(char **f, unsigned count)
{
    if (count != 3 || strcmp(f[0],"BBINSTALL1")) return false;
    if (!strcmp(f[1],"error")) return local_error(f[2]);
    if (op.operation == UPDATER_RECONCILE) {
        static const char *const states[] = {
            [UPDATER_LOCAL_STABLE]="state-stable", [UPDATER_LOCAL_STAGED]="state-staged",
            [UPDATER_LOCAL_TRIAL]="state-trial", [UPDATER_LOCAL_SUCCESS_PENDING]="state-success-pending",
            [UPDATER_LOCAL_INCOMPLETE_PENDING]="state-incomplete-pending",
            [UPDATER_LOCAL_UNCERTAIN]="state-uncertain"
        };
        uint64_t generation;
        if (!number(f[2],&generation) || !generation || generation>999999999) return false;
        for (unsigned i=UPDATER_LOCAL_STABLE; i<=UPDATER_LOCAL_UNCERTAIN; i++) {
            if (strcmp(f[1],states[i])) continue;
            op.observed.state=i;
            op.observed.generation=(unsigned)generation;
            terminal(UPDATER_LOCAL_STATUS,0,NULL);
            return true;
        }
        return false;
    }

    if (!strcmp(f[1],"previous-version")) {
        static const char alnum[]="0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
        size_t len=strlen(f[2]);
        if (op.view.phase != UPDATER_RESTORE_AUTHENTICATING || op.observed.previous_version[0] ||
            !len || len>128 || !strchr(alnum,f[2][0]) ||
            strspn(f[2],"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.+_-")!=len ||
            (op.operation == UPDATER_RESTORE && strcmp(f[2],op.expected_version))) return false;
        strcpy(op.observed.previous_version,f[2]);
        return true;
    }
    uint64_t bytes;
    if (!number(f[2],&bytes)) return false;
    if (op.operation == UPDATER_ACK) {
        if (!strcmp(f[1],"acknowledging") && !bytes && op.view.phase==UPDATER_STARTING) {
            op.view.phase=UPDATER_ACKNOWLEDGING;
            return true;
        }
        if (!strcmp(f[1],"readback")) return local_readback(bytes);
        if (!strcmp(f[1],"acknowledged") && !bytes &&
            (op.guard==UPDATER_LOCAL_SUCCESS_PENDING ?
             op.view.phase==UPDATER_READBACK && op.view.bytes==SLOT_BYTES :
             op.view.phase==UPDATER_ACKNOWLEDGING)) {
            terminal(UPDATER_ACKNOWLEDGED,0,NULL);
            return true;
        }
        return false;
    }
    if (!strcmp(f[1],"restore-authenticating") && !bytes && op.view.phase==UPDATER_STARTING) {
        op.view.phase=UPDATER_RESTORE_AUTHENTICATING;
        return true;
    }
    if (op.operation==UPDATER_RESTORE_STATUS) {
        if (strcmp(f[1],"restore-eligible") || bytes || !op.observed.previous_version[0]) return false;
        terminal(UPDATER_RESTORE_ELIGIBLE,0,NULL);
        return true;
    }
    if (!strcmp(f[1],"readback")) return local_readback(bytes);
    if (!strcmp(f[1],"staging") && bytes==SLOT_BYTES &&
        op.view.phase==UPDATER_READBACK && op.view.bytes==SLOT_BYTES) {
        op.view.phase=UPDATER_STAGING;
        return true;
    }
    if (!strcmp(f[1],"ready") && bytes==SLOT_BYTES && op.view.phase==UPDATER_STAGING) {
        op.view.phase=UPDATER_READY;
        terminal(UPDATER_INSTALLED,0,NULL);
        return true;
    }
    return false;
}

static bool parse_record(void)
{
    char *fields[7] = {op.line};
    unsigned count = 1;
    for (unsigned i = 0; i < op.used; i++) {
        if (op.line[i] != '\t') continue;
        if (count == sizeof fields / sizeof fields[0]) return false;
        op.line[i] = 0;
        fields[count++] = op.line + i + 1;
    }
    if (op.terminal != UPDATER_IDLE || count < 2) return false;
    if (op.operation >= UPDATER_RECONCILE) return local_record(fields,count);
    if (!strcmp(fields[0], "BBINSTALL1")) return native_record(fields, count);
    if (strcmp(fields[0], "BBOTA1")) return false;
    if (count == 3 && !strcmp(fields[1], "error")) return ota_error(fields[2]);
    return op.operation == UPDATER_DISCOVER ? discovery_record(fields, count) : install_record(fields, count);
}

static void consume(const char *data, size_t size)
{
    if (op.invalid) return;
    if (size > OUTPUT_CAP - op.captured) {
        op.invalid = true;
        explicit_bzero(op.line, sizeof op.line);
        return;
    }
    op.captured += (unsigned)size;
    for (size_t i = 0; i < size; i++) {
        unsigned char c = (unsigned char)data[i];
        if (c == '\n') {
            op.line[op.used] = 0;
            op.invalid = !parse_record();
            explicit_bzero(op.line, sizeof op.line);
            op.used = 0;
        } else if (op.used == RECORD_CAP || (c != '\t' && (c < 32 || c > 126))) {
            op.invalid = true;
        } else op.line[op.used++] = (char)c;
        if (op.invalid) {
            explicit_bzero(op.line, sizeof op.line);
            return;
        }
    }
}

/* The shelf can be multithreaded. In the fork child, close descriptors using
 * the Linux directory syscall and avoid stdio, allocation and libc locks. */
struct linux_dirent {
    uint64_t ino;
    int64_t offset;
    unsigned short length;
    unsigned char type;
    char name[];
};

static bool close_extra(void)
{
    int dir = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) return false;
    _Alignas(struct linux_dirent) char entries[1024];
    for (;;) {
        long count = syscall(SYS_getdents64, dir, entries, sizeof entries);
        if (!count) return close(dir) == 0;
        if (count < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        for (long offset = 0; offset < count;) {
            const struct linux_dirent *entry = (const void *)(entries + offset);
            unsigned fd = 0;
            const char *digit = entry->name;
            while (*digit >= '0' && *digit <= '9' && fd <= (unsigned)(INT_MAX - 9) / 10)
                fd = fd * 10 + (unsigned)(*digit++ - '0');
            if (!*digit && fd >= 3 && fd != (unsigned)dir) close((int)fd);
            offset += entry->length;
        }
    }
}

static void launch(int output, int input, char *const argv[])
{
    if (input >= 0) {
        if (dup2(input, STDIN_FILENO) < 0) _exit(127);
    } else close(STDIN_FILENO);
    if (dup2(output, STDOUT_FILENO) < 0) _exit(127);
    int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (null < 0 || dup2(null, STDERR_FILENO) < 0 || fcntl(STDERR_FILENO, F_SETFD, 0) < 0)
        _exit(127);
    if (null != STDERR_FILENO) close(null);
    sigset_t signals;
    if (!close_extra() || sigemptyset(&signals) < 0 || sigaddset(&signals, SIGTERM) < 0 ||
        sigprocmask(SIG_UNBLOCK, &signals, NULL) < 0) _exit(127);
    char *const env[] = {NULL};
    execve(argv[0], argv, env);
    _exit(127);
}

static bool protected_input(int fd)
{
    if (fd == -1) return true;
    if (fd < 3) return false;
    struct stat st;
    int flags = fcntl(fd, F_GETFL);
    int descriptor_flags = fcntl(fd, F_GETFD);
    return flags >= 0 && (flags & (O_ACCMODE | O_PATH)) == O_RDONLY &&
           descriptor_flags >= 0 && (descriptor_flags & FD_CLOEXEC) &&
           fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode);
}

enum updater_start_result updater_start(enum updater_operation operation, const char *tag,
                                        int credential_fd, bool restricted)
{
    if (op.view.state == UPDATER_RUNNING) return UPDATER_BUSY;
    if (restricted) return UPDATER_RESTRICTED;
    static const char *const commands[] = {
        [UPDATER_DISCOVER]="discover", [UPDATER_INSTALL]="install", [UPDATER_RECONCILE]="transaction-status",
        [UPDATER_RESTORE_STATUS]="restore-status", [UPDATER_RESTORE]="restore", [UPDATER_ACK]="ack"
    };
    if ((unsigned)operation >= sizeof commands/sizeof commands[0] ||
        (operation==UPDATER_INSTALL ? !tag_valid(tag) : tag!=NULL))
        return UPDATER_ARGUMENT;
#if BRICK_NATIVE_OTA_PUBLIC
    if (credential_fd!=-1) return UPDATER_ARGUMENT;
#endif
    if (operation>=UPDATER_RECONCILE ? credential_fd!=-1 : !protected_input(credential_fd))
        return UPDATER_ARGUMENT;
    if ((operation==UPDATER_RESTORE_STATUS || operation==UPDATER_RESTORE) &&
        (local.state!=UPDATER_LOCAL_STABLE || (operation==UPDATER_RESTORE && !local.previous_version[0])))
        return UPDATER_ARGUMENT;
    if (operation==UPDATER_ACK && local.state!=UPDATER_LOCAL_SUCCESS_PENDING &&
        local.state!=UPDATER_LOCAL_INCOMPLETE_PENDING) return UPDATER_ARGUMENT;

    struct updater_local prior=local;
    if (operation==UPDATER_RECONCILE || operation==UPDATER_RESTORE_STATUS || operation==UPDATER_RESTORE ||
        operation==UPDATER_ACK || operation==UPDATER_INSTALL) local=(struct updater_local){0};

    int stream[2];
    if (pipe2(stream, O_CLOEXEC) < 0) return UPDATER_SPAWN_FAILED;
    for (unsigned i = 0; i < 2; i++) if (stream[i] < 3) {
        int copy = fcntl(stream[i], F_DUPFD_CLOEXEC, 3);
        if (copy < 0) goto error;
        close(stream[i]);
        stream[i] = copy;
    }
    if (fcntl(stream[0], F_SETFL, O_NONBLOCK) < 0) goto error;

    char canonical[65];
    if (tag) strcpy(canonical, tag);
    char generation[12];
    snprintf(generation,sizeof generation,"%u",prior.generation);
    char *const args[] = {operation>=UPDATER_RECONCILE ? BRICK_UPDATE_EXECUTABLE : BRICK_OTA_EXECUTABLE,
                          (char *)commands[operation],
                          operation>=UPDATER_RESTORE_STATUS ? generation : tag ? canonical : NULL, NULL};
    pid_t pid = fork();
    if (!pid) launch(stream[1], credential_fd, args);
    if (pid < 0) goto error;
    close(stream[1]);
    memset(&op, 0, sizeof op);
    if (tag) strcpy(op.tag, canonical);
    op.guard = prior.state;
    if (operation==UPDATER_RESTORE_STATUS) {
        op.observed.state = prior.state;
        op.observed.generation = prior.generation;
    }
    if (operation==UPDATER_RESTORE) strcpy(op.expected_version,prior.previous_version);
    op.operation = operation;
    op.pid = pid;
    op.fd = stream[0];
    op.native_exit = -1;
    op.view.state = UPDATER_RUNNING;
    return UPDATER_STARTED;
error:
    close(stream[0]);
    close(stream[1]);
    return UPDATER_SPAWN_FAILED;
}

bool updater_cancel(void)
{
    if (op.view.state != UPDATER_RUNNING || op.reaped || op.terminal != UPDATER_IDLE) return false;
    op.view.cancel_pending = true;
    return true;
}

void updater_poll(void)
{
    if (op.view.state != UPDATER_RUNNING) return;
    if (!op.reaped) {
        int status;
        pid_t waited = waitpid(op.pid, &status, WNOHANG);
        if (waited == op.pid || (waited < 0 && errno != EINTR)) {
            op.reaped = true;
            op.exit_code = waited == op.pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        }
    }

    for (unsigned used = 0; !op.eof && used < PUMP_BYTES;) {
        char chunk[1024];
        size_t want = PUMP_BYTES - used < sizeof chunk ? PUMP_BYTES - used : sizeof chunk;
        ssize_t n = read(op.fd, chunk, want);
        if (n > 0) {
            consume(chunk, (size_t)n);
            explicit_bzero(chunk, sizeof chunk);
            used += (unsigned)n;
            continue;
        }
        if (n < 0 && errno == EINTR) break;
        if (n < 0 && errno == EAGAIN && !op.reaped) break;
        if (n != 0) op.invalid = true;
        close(op.fd);
        op.eof = true;
    }

    /* The first progress record comes after the coordinator arms SIGTERM.
     * An early request is queued until then to avoid interrupting exec. */
    if (op.view.cancel_pending && !op.cancel_sent && !op.reaped &&
        op.view.phase != UPDATER_STARTING && op.terminal == UPDATER_IDLE) {
        kill(op.pid, SIGTERM);
        op.cancel_sent = true;
    }
    if (!op.reaped || !op.eof) return;

    if (!op.invalid && !op.used && op.terminal != UPDATER_IDLE && op.exit_code == op.expected_exit) {
        op.view.state = op.terminal;
        op.view.detail = op.detail;
        if (op.terminal == UPDATER_AVAILABLE) op.view.release = op.available;
        if (op.terminal == UPDATER_LOCAL_STATUS || op.terminal == UPDATER_RESTORE_ELIGIBLE ||
            (op.operation == UPDATER_RESTORE_STATUS && op.detail &&
             !strcmp(op.detail,"restore-not-confirmed")))
            local=op.observed;
    } else {
        /* Lost records can hide a handoff or a durable installer outcome. */
        op.view.state = op.operation == UPDATER_INSTALL || op.operation == UPDATER_RESTORE ||
                        op.operation == UPDATER_ACK ? UPDATER_UNCERTAIN : UPDATER_FAILED;
        op.view.detail = "protocol";
    }
    explicit_bzero(op.line, sizeof op.line);
    explicit_bzero(&op.available, sizeof op.available);
    op.view.cancel_pending = false;
}

void updater_stop_reconcile(void)
{
    if (op.view.state != UPDATER_RUNNING || op.operation != UPDATER_RECONCILE) return;
    if (!op.reaped) {
        kill(op.pid, SIGKILL);
        while (waitpid(op.pid, NULL, 0) < 0 && errno == EINTR) {}
    }
    if (!op.eof) close(op.fd);
    memset(&op, 0, sizeof op);
}

const struct updater_view *updater_status(void) { return &op.view; }
const struct updater_local *updater_local_status(void) { return &local; }
