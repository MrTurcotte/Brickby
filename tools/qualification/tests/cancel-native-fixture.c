/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native-like child for the actual remote cancellation shell, never device I/O. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t terms;

static void note_term(int number)
{
    (void)number;
    terms++;
}

static void progress(const char *phase, unsigned bytes)
{
    printf("BBINSTALL1\t%s\t%u\n", phase, bytes);
    fflush(stdout);
}

static void delay(unsigned millis)
{
    struct timespec wait = {0, millis * 1000000L};
    nanosleep(&wait, NULL);
}

static void invalidation(const char *kind)
{
    int dir = open(".", O_RDONLY | O_DIRECTORY);
    assert(dir >= 0);
    const char *marker = strcmp(kind, "wrong-marker") ? "BBINV1 invalid\n" : "invalid\n";
    int fd = open("inventory.tmp", O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, marker, strlen(marker)) == (ssize_t)strlen(marker));
    assert(fsync(fd) == 0 && close(fd) == 0);
    assert(rename("inventory.tmp", "inventory-A") == 0 && fsync(dir) == 0 && close(dir) == 0);
}

int main(int argc, char **argv)
{
    assert(argc >= 2);
    if (!strcmp(argv[1], "release-floor")) {
        progress("release-floor", 2);
        return 0;
    }
    if (!strcmp(argv[1], "install-status")) return 0;
    assert(argc == 6 && !strcmp(argv[1], "install-fd"));
    char byte;
    int flags = fcntl(3, F_GETFL);
    assert(flags >= 0 && (flags & O_ACCMODE) == O_RDONLY && read(3, &byte, 1) == 1 && byte == 'f');

    const char *scenario = getenv("SCENARIO");
    struct sigaction term = {.sa_handler = note_term};
    sigemptyset(&term.sa_mask);
    assert(!sigaction(SIGTERM, &term, NULL));
    FILE *pid = fopen("child-pid", "w");
    assert(pid && fprintf(pid, "%ld\n", (long)getpid()) > 0 && !fclose(pid));

    progress("authenticating", 0);
    progress("verified", 0);
    progress("writing", 0);
    /* The identity mock marks completion of the first real proc stat read.
     * A bounded wait also covers tests with an executable identity refusal. */
    for (unsigned i = 0; i < 30 && access("first-stat", F_OK); i++) delay(5);
    if (strcmp(scenario, "missing-marker") && strcmp(scenario, "symlink-marker"))
        invalidation(scenario);
    if (!strcmp(scenario, "state-changed")) {
        FILE *state = fopen("state", "w");
        assert(state && fputs("changed\n", state) >= 0 && !fclose(state));
    }
    if (!strcmp(scenario, "only-full-progress")) {
        progress("writing", 268435456);
    } else {
        progress("writing", 16777216);
        progress("writing", 33554432);
    }
    for (unsigned i = 0; i < 60 && !terms; i++) delay(5);
    delay(25);
    FILE *trace = fopen("terms", "w");
    assert(trace && fprintf(trace, "%d\n", (int)terms) > 0 && !fclose(trace));
    if (terms) {
        puts("BBINSTALL1\terror\tcancelled");
        return 17;
    }
    progress("ready", 268435456);
    return 0;
}
