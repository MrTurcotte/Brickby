/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal foundation. Include after the trial record codec in rootswitch.c. */
#ifndef BRICK_TRIAL_HEALTH_H
#define BRICK_TRIAL_HEALTH_H

#define HEALTH_FRAME_LIMIT 256
#define HEALTH_WINDOW_NS UINT64_C(90000000000)

struct health_challenge {
    struct state attempted;
    char boot[37];
    char nonce[65];
    uint64_t issued_ns, deadline_ns;
    /* Assigned and retained by the watchdog owner for one authenticated
     * connection. It is never accepted from the wire. */
    uint64_t frontend_instance;
    int used;
};

static inline int valid_boot_id(const char *boot)
{
    if (strlen(boot) != 36) return 0;
    for (size_t i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (boot[i] != '-') return 0;
        } else if (!strchr("0123456789abcdef",boot[i])) return 0;
    }
    return 1;
}

static inline int health_begin(struct health_challenge *challenge,
    const struct state *attempted, const char *boot, const char *nonce,
    uint64_t armed_ns, uint64_t now_ns, uint64_t frontend_instance)
{
    if (challenge->frontend_instance || !frontend_instance ||
        !valid(attempted) || !eq(attempted->phase,"attempted") ||
        !has_identity(attempted) || !valid_boot_id(boot) ||
        !valid_hex(nonce,64) || strspn(nonce,"0") == 64 ||
        armed_ns > UINT64_MAX-HEALTH_WINDOW_NS || now_ns < armed_ns ||
        now_ns >= armed_ns+HEALTH_WINDOW_NS) return 0;
    challenge->attempted = *attempted;
    memcpy(challenge->boot,boot,sizeof challenge->boot);
    memcpy(challenge->nonce,nonce,sizeof challenge->nonce);
    challenge->issued_ns = now_ns;
    challenge->deadline_ns = armed_ns+HEALTH_WINDOW_NS;
    challenge->frontend_instance = frontend_instance;
    return 1;
}

/* Both directions have fixed field order and exactly one final LF. */
static inline int health_frame(const struct health_challenge *challenge,
    int response, char *out, size_t capacity)
{
    if (!challenge->frontend_instance || challenge->used) return -1;
    const struct state *s = &challenge->attempted;
    int length = snprintf(out,capacity,"BBH1%c\t%s\t%09u\t%c\t%c\t%s\t%s\t%s\n",
        response?'R':'C',challenge->boot,s->gen,s->trial,s->good,s->id,
        s->expected.payload,challenge->nonce);
    return length > 0 && length < HEALTH_FRAME_LIMIT && (size_t)length < capacity ? length : -1;
}

/* Validate a single framed response against owner state and consume it.
 * Connection and boot identity come from the owner, never from the frame. */
static inline int health_accept(struct health_challenge *challenge,
    const struct state *current, const char *boot, uint64_t now_ns,
    uint64_t frontend_instance, const char *frame, size_t length)
{
    char expected[HEALTH_FRAME_LIMIT], original[LIMIT], observed[LIMIT];
    if (!challenge->frontend_instance || challenge->used ||
        frontend_instance != challenge->frontend_instance ||
        now_ns < challenge->issued_ns || now_ns >= challenge->deadline_ns ||
        !eq(challenge->boot,boot) || !length || length >= HEALTH_FRAME_LIMIT)
        return 0;
    int saved = encode(&challenge->attempted,original,sizeof original);
    int live = encode(current,observed,sizeof observed);
    if (saved <= 0 || saved != live || memcmp(original,observed,(size_t)saved))
        return 0;
    int size = health_frame(challenge,1,expected,sizeof expected);
    if (size <= 0 || length != (size_t)size || memcmp(frame,expected,length))
        return 0;
    challenge->used = 1;
    return 1;
}

#endif
