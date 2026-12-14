# AB-09e.3 frontend readiness foundation

The readiness state and resident health exchange have no production caller.
The ordinary startup and resident loops keep their current timing. This
change neither opens a supervisor channel nor confirms a trial.

## Startup integration points

The later authenticated trial branch belongs immediately after
`plat_input_settle()` in `src/main.c`, before auto-resume, locked recovery and
`activity_muse_run()`. Collect the real `plat_video_init()` result and a
non-null renderer. Check all base menu font roles with
`ui_trial_fonts_ready()`. Pixel typefaces fall back to those roles. On Brick,
`brick_trial_input_ready()` requires the opened gamepad and power-key nodes.
The gamepad supplies volume events. The separate sunxi volume node declares
volume but does not send it. The headphone jack and SDL optional input
devices are outside this requirement. The probe checks opened nodes, not
physical key actuation.

On a normal trial, use the existing `render()` path, including its Welcome
view for an empty collection. For a locked or uncertain Activity Lock state,
use a restricted view with no shelf, settings, library or unlock shortcut.
The existing restricted drawing in `activity_recovery()` and
`activity_muse_menu()` shows where to factor a one-shot safe draw. These
modal loops are not suitable to wait for before proving startup readiness.
The future caller must choose the restricted view before drawing, keep the
lock in force, and continue to handle shutdown. The validator rejects a
reported shelf present for a restricted trial.

Report presentation only after calling `plat_present()` and it returns from
`SDL_RenderPresent()`. The splash's current signal and first-frame log
precede the call. Follow with a separate completed event/input iteration on
the frontend thread, respecting the same Activity Lock restrictions.
Only then can the readiness state be complete. Keep normal game resume
and standalone Muse handoff deferred until that point. No ROM, BIOS, media,
network, SSH, or button press enters the gate. The current tests exercise
reported outcomes and ordering. They do not run the Brick's real startup,
display, input or restricted rendering paths.

## Resident exchange and event ownership

Read `health_ping=1` as an exact READY field. An existing connection without
that capability remains usable by the ordinary application. During a trial
use the owner's fresh nonce, the already connected descriptor and the
owner's absolute CLOCK_MONOTONIC deadline. Nonblocking writes and reads keep
partial or unrelated input from renewing the deadline. Only a byte-exact pong
on the same connection generation succeeds. Obtain Linux SO_PEERCRED from
that descriptor. Before reporting evidence, recheck the connection and
invalidate the proof if it was replaced or hung up.

The exchange removes only its matched pong. The same receive buffer and
reader keep other lines in order for the existing event handling. If the
buffer fills before the match, readiness fails and buffered bytes stay in
place. A partial request write closes the tainted stream so it cannot prefix
a normal command. Its proof fails.

Before enabling the trial branch, dispatch queued events using their
existing meanings before automatic handoff. In particular, the current
`plat_resident_send()` historically drains stale messages before RUN and
`diatom_wait()` interprets lifecycle messages in an active game context.
Do not route trial-preserved lifecycle messages through a blind startup
drain. Either reuse the context-appropriate handlers or fail the trial
without interpreting an unexpected lifecycle transition as readiness.
This change keeps production dispatch unchanged.

## Proposed owner transport

The watchdog authenticates the frontend on a trial-only local channel and
supplies the absolute deadline on that same authenticated channel. The
existing BBH1C and BBH1R bytes stay unchanged. For later review, negotiate a
separate, versioned peer-evidence message on the same channel, correlated
to the challenge nonce. The frontend can report the observed Diatom PID,
UID and GID after the roundtrip. Connection generation is a frontend
freshness check. The watchdog must independently check the reported peer's
live process, executable and root against the expected Diatom in the
active slot, along with the authenticated frontend and transaction.
The observation is evidence for that check. It is not confirmation
authority or a substitute for watchdog-side validation. The auxiliary
message format and negotiation remain to be approved. No PID field is
added to BBH1.

## Host check

Run from the frontend checkout on Linux with SDL2 and SDL2_ttf development
headers and libraries.

```sh
test_dir=$(mktemp -d /tmp/brickby-trial-check.XXXXXXXX)
cc -std=gnu11 -O2 -Wall -Wextra -Werror -D_GNU_SOURCE \
   -ffunction-sections -fdata-sections -Isrc \
   $(pkg-config --cflags sdl2 SDL2_ttf) tools/trial-readiness-check.c src/ui.c \
   -Wl,--gc-sections $(pkg-config --libs sdl2 SDL2_ttf) -lm -o "$test_dir/check"
"$test_dir/check"
```
