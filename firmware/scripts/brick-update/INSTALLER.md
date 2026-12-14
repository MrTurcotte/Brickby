# Brickby native installer

Plastron packages `/usr/sbin/brickby-update` in the Brick root only.
The command is root-only and local. `install PACKAGE` verifies and
stages a trial without rebooting, `inventory` reports slot status,
and `ack` reconciles an authoritative success before acknowledging it.
`restore-status` reports signed previous-version eligibility and `restore`
verifies and stages that previous version offline. No graphical or network
client is included.
The accepted AB-09e shared initramfs understands the resulting BBAB2
record. Its supervisor still owns trial execution, confirmation and recovery.

## Runtime trust and device checks

The native command accepts no public key, policy path, device path or slot
argument. The signed BBUP1 package uses hardware ID `brick-ab-v1`. Install
requires this exact LF-terminated file baked into the immutable active root
at `/usr/share/brickby/update-policy`, root-owned and with no write bits:

```text
BBTRUST2
key=<BBUP1 key identifier>
public=<64 lowercase hex digits of raw Ed25519 public key>
state=<approved BBUP1 shared-data cohort>
order=<exactly 10 decimal digits for the immutable running release floor>
```

No policy file or production key is shipped by this change. Installation
and restoration are disabled until a separately approved image provisions
BBTRUST2. BBTRUST1 was a development specification with no provisioned key
or policy. No signed manifest can select trust policy. See the release
ordering and bootstrap requirements below.

The operator starts in PID 1's mount namespace. The active root device
comes from the running root, checked against the supported mmcblk0 GPT
layout. The backend pins and revalidates partition device IDs and sysfs
inodes, partition numbers, names, expected offsets and fixed sizes. It
checks the root's read-only SquashFS mount, p4's ext4 state mount
(`rw,nosuid,nodev`), p5's exFAT mount, and state-directory identity.
Verification uses both PID 1 and caller mount tables and rejects an
occupied target, active or ambiguous swap state, or holders. The
inactive device is opened with kernel block-device exclusivity. It must
match the selected device and expose a writable 256 MiB extent. Paths are
never taken from package input. p1 is read only. p4 is used through its
mounted filesystem and p5 can supply the package.

A private mount namespace temporarily mounts the verified p1 FAT read-only
and hashes the five bounded BBBOOT1 files. The computed profile must match
the signed manifest. This checks the boot assets on disk. Kernel module ABI,
bootloader compatibility, and setting/save compatibility still need release
qualification. There is no live secure-boot attestation. Administrative
changes to boot media or raw slots are outside the installer lock contract.

## Locks and state transitions

1. A separate transient preparation lock prevents concurrent native package
   snapshots. Authentication and complete padded-image hash verification
   take place without the shutdown gate or state lock. The sealed compressed
   snapshot is bounded by 96 MiB and a best-effort MemAvailable check
   reserves 48 MiB for the running system. Actual RAM and allocator behaviour
   need ARM64 validation.
2. Take the boot-local shutdown gate, then nonblocking exclusive flock on
   the authoritative `ab08-integrated` directory. Keep both locks through
   publication. Read canonical stable state with no pending notice. Detect
   the current root and require it to equal known-good; compute the opposite
   target. Reconcile both receipts with the boot record under the state lock.
   Reject an unresolved publication before changing either slot or receipt.
   Reject generation exhaustion with enough room for attempt, result and
   acknowledgement.
3. Atomically replace that slot's inventory record with an invalidation.
   Require file sync, rename and directory sync before opening the target.
   Obtain the exclusive device claim and revalidate policy immediately
   before allowing writes. Cancellation before the first write preserves
   both partition byte streams. If it arrives after invalidation, the old
   receipt intentionally remains ineligible.
4. Replay the sealed snapshot. Handle positive short writes, retry EINTR
   while uncancelled, and refuse zero or failed writes. Require exactly
   268435456 bytes. Sync the block descriptor and flush its block cache
   using BLKFLSBUF, rewind, and independently hash the complete readback.
   Recheck the target and running system and confirm the locked transaction
   is unchanged. Cancellation or failure leaves the target ineligible.
5. Publish the exact authenticated manifest and signature durably, then
   publish the verified candidate receipt durably before publishing the
   same BBAB2 ready record as authoritative `trial-state`. The existing
   codec, file/rename/directory-sync code and transition logic are shared
   with rdinit. A pre-rename error, durable publication, and an uncertain
   post-rename outcome are distinct. An uncertain result is never reported
   as ready. If a BBAB2 ready record survives an uncertain stage, its
   payload had already passed full readback. Inspect state before retrying.
6. Release the target and locks. Installation never requests a reboot.
   A subsequent ordinary boot uses the accepted BBAB2 trial and watchdog.

## Durable inventory

Keep `inventory-A`, `inventory-B`, `signed-A` and `signed-B` in the
authoritative p4 lock directory. Each inventory record is either the exact
`BBINV1 invalid\n` marker or canonical BBAB2. Receipt filenames bind target
slot; phases in inventory are tags and have no boot authority.

- The authoritative transaction selects known-good even when no receipt
  exists. Existing cards need no record migration to keep booting.
- A BBAB2 ready receipt describes an unconfirmed candidate. A cut before
  ready publication leaves a verified but unstaged candidate, ineligible
  for restoration. A matching authoritative incomplete result identifies
  a failed trial until acknowledgement. The stale receipt subsequently
  classifies as invalid or unknown.
- A BBAB2 attempted receipt is a **confirmed inventory marker**. Only the
  updater's acknowledgement writes it, for a matching successful generation,
  slot and update ID after independently hashing the current active extent
  against the receipt. It syncs the directory before clearing the success
  notice through the shared transaction publisher. Retrying after an
  uncertain promotion repeats validation and establishes durability. If
  the trusted maintenance CLI previously cleared the notice, an unpromoted
  receipt stays ineligible.
- A confirmed receipt for the inactive slot is previous-version metadata.
  Restore verifies the signed envelope, live compatibility and complete
  slot digest before staging. Candidates, failed trials and unrecorded
  factory roots are ineligible. Legacy receipts without an envelope are
  ineligible until signed enrollment or a subsequent authenticated trial.
- Each root-owned `signed-<slot>` file is exactly `BBMETA1\n`, the
  slot byte and LF, 64 raw signature bytes, then the original manifest
  (1–4096 bytes). The bounded regular-file size frames the manifest.
  BBUP1 authenticates the unchanged manifest. The outer slot byte and
  filename bind the receipt to its slot and the signature binds its
  release ID, version, PAYLOAD-ID, and partition digest. All four must
  match the independently confirmed inventory before use.
- The installer commits invalidation before any partition write, and
  commits signed metadata before the new ready receipt. A cut around
  the metadata write cannot turn an invalid inventory record into a
  confirmed one. Stale envelope data can remain after invalidation.
  Interrupted temp files are ignored and replaced on the next write.
  Each slot uses at most 4,170 envelope bytes + 362 inventory bytes,
  or 9,064 logical bytes across both slots, excluding filesystem and
  atomic-replacement overhead.

## Restore Previous Version

`restore-status` takes the gate and transaction lock, requires stable
known-good with no pending notice, and checks inactive-slot authorization,
confirmed receipt and the signed manifest under the current boot,
hardware, shared-state and key policy. The `restore-eligible` result is
metadata eligibility. It does not read the whole slot. Exit 1 with
`error<TAB>restore-not-confirmed` before any progress records means the
transaction is stable and the inactive slot has no qualifying confirmed
receipt. If the transaction or its receipt evidence cannot be validated,
the native command reports an error requiring fresh reconciliation.

`restore` repeats those checks and opens the inactive slot exclusively,
read-only, with direct I/O. It independently hashes all 256 MiB, rechecks
the retained handle, live partitions and unchanged transaction, then
durably republishes the previous receipt as a ready candidate before
publishing BBAB2 under the same lock. There is no root partition write,
cache flush, package snapshot or reboot. If publication is interrupted
before authoritative ready, the candidate remains ineligible. A receipt
ahead of the boot record yields `state-uncertain` even when the boot
generation still matches a previously observed one. The install and
restore entry points and acknowledgement refuse this mismatch with
`transaction-uncertain`. These commands do not repair or discard an
interrupted publication. If the matching boot record is visible,
`transaction-status` syncs the directory under lock and reports the
reconciled state. A pending successful outcome with an already promoted,
authenticated receipt may still be explicitly acknowledged.
A failed trial recovers the current known-good and leaves the failed
candidate ineligible. Each successful trial and acknowledgement
reestablishes the new known-good receipt, so either direction can later
be requested. Native direct-I/O behavior requires target qualification.

## Release order and first enrollment

For native `install`, reserve signed release IDs in the form
`r0000000123-label`. The positive ten-digit sequence is public, monotonic
and independent of display VERSION. Signers allocate one advancing
sequence per release. The normal path requires a strictly greater
sequence than the immutable active root's `order`. If an authenticated
current-slot receipt specifies a higher value, it raises that floor.
The normal install path rejects equal, lower and malformed sequences before
invalidation. Offline restore deliberately ignores the ordering comparison
after proving previous confirmation and current compatibility. Once
restored, normal ordering uses the newly running release's floor. This is
downgrade prevention relative to the running version, rather than a
historical anti-rollback counter. Release qualification must compare
the candidate's embedded immutable order to its signed sequence and
verify the compatibility cohort in both directions.

A first factory or development root has no signed restoration eligibility
by default. For future factory enrollment, sign the exact final padded
root, independently read back the known-good partition and compare its
full digest and embedded VERSION/PAYLOAD-ID. Verify the manifest with the
same immutable policy and check the qualified boot profile and state
cohort. Factory tooling may then seed the signed envelope and confirmed
inventory marker for the factory known-good as part of initial p4
creation, before exposing the first ready image. Record that marker's
origin as factory enrollment in qualification evidence. It confers no
authority to select a boot slot. Existing development cards can instead
qualify the desired signed version by installing it through a normal
authenticated trial and acknowledging success on that slot. Preserve the
original card and use a separately approved bootstrap on a spare.
Factory receipt generation and in-place enrollment are future tooling;
no enrollment command or unsigned acceptance is exposed here.

## Shutdown and progress

Brick BusyBox init creates an armed marker in a private tmpfs directory
before starting the launcher. This adds one synchronous process invocation
to normal startup. Measure the actual ARM64 startup cost in subsequent
hardware qualification. Its first shutdown action waits on the
same gate, retries interrupted lock acquisition and unlinks the preallocated
marker. A hard latch error stops the hook from returning to BusyBox init,
which would otherwise continue shutdown even after a nonzero exit. If the
hook acquired the lock before the error, it retains it while waiting. The
absence of the marker
refuses new critical operations. The rest of the existing shutdown
actions, including vibration, remain in order. An unarmed or unavailable
gate prevents updates. Package preparation does not delay init shutdown.
Forced shutdown, abrupt power loss and kernel I/O that fails to return
are outside cooperative deferral. The inventory and BBAB publication
ordering preserve known-good in those cases.

The command writes versioned LF-delimited records to stdout.
`BBINSTALL1<TAB>PHASE<TAB>BYTE_COUNT<LF>` reports bounded milestones
and writing/readback progress at 16 MiB boundaries. Inventory reports
`slot-A-STATUS` and `slot-B-STATUS` during stable operation and from the
known-good root after staging. Restore reports `restore-authenticating`,
`BBINSTALL1<TAB>previous-version<TAB>VERSION<LF>`, then either
`restore-eligible` for status, or readback progress, staging and `ready`
for an actual restore. `BBINSTALL1<TAB>error<TAB>REASON<LF>` and
a nonzero exit report failure. Progress is advisory. The descriptor is
set nonblocking so an unread consumer cannot stall the installer gate.
Use process exit status and requery state to resolve lost notifications.
SIGINT and SIGTERM request cancellation. Cancellation is checked after
prepare and between I/O operations, before candidate and trial publication.
A kernel I/O already in flight cannot be guaranteed to return promptly.

## Host reproducer

Use the patched decoder from AB-09e in `decoder`. Run in Plastron.

```bash
scratch=$(mktemp -d)
decoder="$PWD/out/ab09e4-checkpoint-20261204/squashfs-tools-4.6.1/unsquashfs"
include=buildroot/package/brick-rootswitch/src
cc -std=c11 -O2 -Wall -Wextra -Werror -I"$include" \
  scripts/brick-update/{package,install,native}.c -lcrypto -lz -o "$scratch/brickby-update"
cc -std=c11 -O2 -Wall -Wextra -Werror -I"$include" \
  scripts/brick-update/{package,install,test-install}.c \
  -Wl,--wrap=renameat,--wrap=fsync,--wrap=flock -lcrypto -lz -o "$scratch/install-test"
cc -std=c11 -O2 -Wall -Wextra -Werror -I"$include" \
  scripts/brick-update/{package,install,test-native}.c -lcrypto -lz -o "$scratch/native-test"
cc -std=c11 -O2 -Wall -Wextra -Werror -I"$include" \
  scripts/brick-update/{package,install,test-restore}.c \
  -Wl,--wrap=renameat -lcrypto -lz -o "$scratch/restore-test"
"$scratch/native-test"
PYTHONDONTWRITEBYTECODE=1 python3 scripts/brick-update/test-restore.py \
  "$scratch/restore-test" "$decoder"
PYTHONDONTWRITEBYTECODE=1 python3 scripts/brick-update/test-installer.py \
  "$scratch/install-test" "$decoder"
```

Repeat the fixture compilations with `-O1 -g -fsanitize=address,undefined
-fno-sanitize-recover=undefined -no-pie` in place of `-O2`, then run
both fixtures again. Use `ASAN_OPTIONS=detect_leaks=0` in this sandbox.
Process exits in the host fixture test visibility and ordering. They do
not model SD-controller cache persistence or ext4 recovery after a power cut.

Target acceptance still needs a pinned Buildroot package build, actual
runtime path and shutdown-order confirmation, live boot-profile comparison,
OpenSSL and sealing tests, memory-pressure measurement, and qualification
of block exclusivity, flush/readback, recovery and user data on a spare card.
Retain accepted AB-09e boot artifacts for initial bootstrap qualification.
The current root verifier checks the new init/shutdown hook order and
requires an executable ARM64 installer. Use the corresponding historical
verifier to audit previously accepted roots with their original inittab.
The old root does not provide shutdown coordination during bootstrap.
