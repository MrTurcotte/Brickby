/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef BRICKBY_ACTIVITY_LOCK_H
#define BRICKBY_ACTIVITY_LOCK_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ACTIVITY_LOCK_FILE "activity.lock"
#define AL_MIN 4
#define AL_MAX 16
#define AL_TAG_MAX 64
#define AL_TARGET_MAX 1024
/* Stable serialized IDs, independent of platform input enum numbering. */
typedef enum { AL_LEFT, AL_RIGHT, AL_UP, AL_DOWN, AL_A, AL_B, AL_X, AL_Y,
    AL_L1, AL_R1, AL_START, AL_SELECT, AL_L2, AL_R2, AL_F1, AL_F2, AL_BUTTONS } al_button;
typedef struct { uint8_t keys[AL_MAX]; size_t len; bool ready, overflow; } al_input;
/* Begin disarmed: a button held on entry is never part of the sequence. */
void al_input_reset(al_input *in);
/* Supply the complete physical button mask, once per poll. Unsupported buttons
 * may be passed in high bits: they disarm capture until all are released. */
bool al_input_feed(al_input *in, uint32_t down);
bool al_sequence_valid(const al_input *in);
bool al_sequence_equal(const al_input *a, const al_input *b);

typedef enum { AL_GAME = 1, AL_MUSE = 2 } al_kind;
typedef struct {
    al_kind kind;
    bool ssh_runtime, ssh_boot; /* legacy snapshots; clear for new locks */
    char tag[AL_TAG_MAX]; /* game system tag; empty for Muse */
    char target[AL_TARGET_MAX]; /* exact library file or persisted queue identity */
    uint8_t salt[16], digest[32];
    uint64_t muse_ms; /* saved position; zero for games */
    bool muse_wait; /* paused/stopped: wait for local resume on boot */
    char background_track[AL_TARGET_MAX]; /* optional active Muse track for a game lock */
    uint64_t background_ms;
} al_record;
typedef enum { AL_ABSENT, AL_VALID, AL_INVALID, AL_IO } al_result;
/* This is an appliance lock, not protection against someone with SD access.
 * A salted digest avoids storing the button sequence in plaintext. */
bool al_create(al_record *out, al_kind kind, const char *tag, const char *target,
               bool ssh_runtime, bool ssh_boot, const al_input *first, const al_input *second);
bool al_matches(const al_record *r, const al_input *in);
/* Change the saved Muse position without changing unlock credentials. */
bool al_muse_position(al_record *r, const char *track, uint64_t ms, bool wait);
/* Update or clear optional background playback without changing the game or code. */
bool al_game_background(al_record *r, const char *track, uint64_t ms);
al_result al_read(const char *path, al_record *out);
bool al_write(const char *path, const al_record *r);
bool al_clear(const char *path);
#endif
