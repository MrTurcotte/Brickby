# AB-09e.4 — Automatic trial health acceptance

Owner execution only. Use the spare Brick card running the AB-09e.4 export with its matching shared initramfs. Leave the AB-09c.15 card and all other media untouched. Ensure
stable power and working, independently verified root shell access across
reboots before staging. A trusted SSH alias or a local console works. The
controlled watchdog test causes a reset during a mounted session.

## Artifacts and local evidence

- Accepted image SHA-256
  `@IMAGE_SHA@`.
  Generation `@GENERATION@`, manifest SHA-256
  `@MANIFEST_SHA@`.
- `slot-b.partition` is the complete 268435456-byte p3 write payload. SHA-256
  `@B_SHA@`.
  `slot-b.partition.gz` is the transfer copy. The unpadded SquashFS is
  `slot-b-root.squashfs`, @B_ROOT_BYTES@ bytes, SHA-256
  `@B_ROOT_SHA@`.
- Slot A remains at `@A_VERSION@`, and Slot B reports `@B_VERSION@` from the
  active root's `VERSION` and in the startup log. The About screen's
  compiled version stays the same. Payload IDs are `@A_PAYLOAD@` (A)
  and `@B_PAYLOAD@` (B). See the generated `payload-validation.txt` for the
  structured comparison and whether this is a healthy or fault bundle.
- Original padded Slot A and Slot B SHA-256
  `@A_SHA@`.
  Shared boot partition SHA-256
  `@BOOT_SHA@`.
- `state-tool` is the ARM64 rdinit extracted from the accepted image's
  initramfs, used only via its `--state` interface. SHA-256
  `@TOOL_SHA@`.
  The generator checks the tool against the export initramfs.
  The following steps require owner execution.

## 0. Prepare the test access method

Boot the corrected image on a separately authorized spare card. From the
desktop verify that `BRICKBY/Brickby/ssh/keys/` exists without opening
Developer Tools. Confirm SSH Access and SSH at Boot both show Off. Put only
your public `.pub` file there, open Import Keys, and check that the displayed
path and key fingerprint match. Cancel once and verify Authorized Keys is
still empty on a fresh card. Then explicitly authorize the key. Enable
SSH Access and verify login. Enable SSH at Boot explicitly for these trials
if using SSH, then reboot A once and verify login and the same host fingerprint.
Use strict host-key checking across the subsequent A → B → A legs to verify
the shared host identity and test key authorization. You can toggle SSH
Access and SSH at Boot back off from the device after the test.

The generated GPT and hashes apply to this export and trial bundle.
The owner's previously accepted AB-09d card and image are separate evidence.

## 1. Identify the card, stage files, then back up test data

Open a Bash shell on the build host. Set `BRICK_DEST` to the trusted **root**
SSH destination for the spare Brick. Verify the host key independently.
If using a local console, transfer the named files separately and issue the
remote commands there.

```bash
set -o pipefail
bundle=@BUNDLE@
brick() { ssh -o StrictHostKeyChecking=yes -o BatchMode=yes "${BRICK_DEST:?set trusted root SSH destination}" "$@"; }
onbrick() { brick sh /mnt/SDCARD/.ab09e4/brick-ab09e4.sh "$@"; }
brick 'cat /proc/sys/kernel/random/boot_id; tr -d "\000" </proc/device-tree/model; echo; blkid -p -s PTUUID -o value /dev/mmcblk0; cat /proc/mounts'
```

Check the displayed model `sun50iw10`, disk GUID
`@DISK_GUID@`, native read-only Slot A on p2,
state on p4 and exFAT data on p5. Stop if these differ. Run the following
blocks separately and stop at the first unexpected result. Keep the
frontend on the idle main menu with the test game exited and any transfer
finished.

```bash
(
  set -e
  brick 'set -eu; test "$(blkid -p -s PTUUID -o value /dev/mmcblk0)" = @DISK_GUID@; grep -q "^/dev/mmcblk0p5 /mnt/SDCARD exfat rw[, ]" /proc/mounts; mkdir /mnt/SDCARD/.ab09e4'
  brick 'set -C; cat > /mnt/SDCARD/.ab09e4/brick-ab09e4.sh' < "$bundle/brick-ab09e4.sh"
  brick 'set -C; cat > /mnt/SDCARD/.ab09e4/state-tool' < "$bundle/state-tool"
  onbrick baseline
)
```

Expected: active/known-good A, stable, result none; boot and both roots
match accepted hashes. The backup briefly pauses the idle frontend and
Diatom, includes SQLite sidecars and resumes both on exit. Keep the archive
private; the settings database can contain account data.

```bash
(
  set -e
  umask 077
  backup=$(mktemp -d "$HOME/brick-ab09e4-backup.XXXXXXXX")
  onbrick backup > "$backup/saves-settings.tar"
  tar -tf "$backup/saves-settings.tar" > "$backup/saves-settings.list"
  test -s "$backup/saves-settings.list"
  sha256sum "$backup/saves-settings.tar" > "$backup/saves-settings.sha256"
  printf 'Backup at %s\n' "$backup"
)
```

## 2. Install B, then stage it separately

Allow at least 256 MiB free on the games filesystem for the temporary
transfer. This block writes p3 only. The script verifies the candidate,
original p3, p2 and boot hashes before writing and checks full readback
after sync and a cache flush. It refuses a mounted p3. If any step fails,
leave A active and inspect the state and hashes before retrying.

```bash
(
  set -e
  brick 'set -C; gzip -dc > /mnt/SDCARD/.ab09e4/slot-b.partition' < "$bundle/slot-b.partition.gz"
  onbrick install-b WRITE-INACTIVE-P3
)
```

When install has passed, stage B. Inspect the output before executing the
separate reboot command. Expected state: A known good, B ready,
`AB09E4-GOOD-B`.

```bash
onbrick stage-b STAGE-ONLY
# Only after reviewing the successful stage result
brick 'sync && reboot'
```

## 3. Observe automatic B confirmation

Boot with Wi-Fi and SSH unavailable for the qualification leg, using an
authorized local console for evidence. Use the desktop for transfer only
as needed. Observe Slot B and its expected application version on the
panel or from the startup log. After three minutes run
`onbrick verify-stable B` (or run the helper locally). Require stable B,
`result=success`, ID `AB09E4-GOOD-B`, and a boot ID different from A.
Verify the test save, a rotating save state, settings and a real gameplay
checkpoint. Repeat relevant tests with empty media or Activity Lock
before seeking acceptance. The watchdog owns confirmation.

## 4. Return to A automatically

Record and acknowledge B success. Stage A and separately reboot.

```bash
onbrick ack ACKNOWLEDGE
onbrick stage-a STAGE-ONLY
# Review A ready with known-good B before rebooting.
brick 'sync && reboot'
```

Require stable A and success with ID `AB09E4-RETURN-A` after more than two
minutes. Verify its original identity and shared test data.

## 5. Deliberate unconfirmed trial

On a separate spare starting from the same verified baseline, prepare a
fault bundle with `BRICK_TRIAL_FAULT=1 bash scripts/brick-trial/prepare-trial.sh
VERIFIED_EXPORT_DIR PATCHED_SQUASHFS_BIN_DIR`. Its Diatom changes only the
reply verb to HEALTH_FAIL. It has its own version, payload ID and padded
slot digest. Use that generated bundle and the same baseline, backup and
p3 install checks. Run `onbrick stage-recovery STAGE-ONLY`, verify the
attempt record, then separately reboot. Use `onbrick status` or a local console
to capture attempted B before the reset. On the offline console, run
`sh /mnt/SDCARD/.ab09e4/brick-ab09e4.sh status`; the same path accepts
`verify-stable A` and `verify-stable B`. Retain boot/state output and logs.

Let the watchdog recover, then require a new boot ID, known-good A,
`result=incomplete` with ID `AB09E4-RECOVER-B`, and unchanged test data.
Capture the notice before acknowledging it. A direct fallback with no
attempted B does not establish watchdog recovery.

For human-readable transcripts use a Bash block with `set -o pipefail`
and `2>&1 | tee /dev/tty | wl-copy` on the outer block. Keep binary
transfers and backups outside that pipeline.
