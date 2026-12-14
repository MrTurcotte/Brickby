# Brick trial transaction identity

AB-09e.4 enables BBAB2 staging and automatic confirmation together. The
supervisor in the shared initramfs is the only confirmation authority.
SIGUSR1 is ignored in that supervisor. Splash signaling is independent.

## Record encoding

Both formats are ASCII with one field per line, including a final LF. No
extra fields, whitespace, NUL bytes or alternate numeric spelling are allowed.
The parser limits input to 511 bytes. BBAB1 uses the first seven lines below,
with magic `BBAB1`. BBAB2 adds exactly three identity lines.

| Line | BBAB2 field | Encoding |
| --- | --- | --- |
| 1 | Magic | `BBAB2` |
| 2 | Record generation | Nine decimal digits, `000000001` through `999999999` |
| 3 | Known-good slot | `A` or `B` |
| 4 | Target slot | The other slot |
| 5 | Phase | `ready` or `attempted` |
| 6 | Result | `pending` |
| 7 | Update ID | 1–64 ASCII letters, digits, dots, underscores or hyphens. A lone hyphen is reserved |
| 8 | Expected application version | 1–128 ASCII bytes, first byte alphanumeric, remainder alphanumerics or `.+_-` |
| 9 | Expected embedded payload identity | 64 lowercase hexadecimal digits |
| 10 | Verified slot image SHA-256 | 64 lowercase hexadecimal digits |

Each transition advances the generation. Attempt retains all three identity
fields in the record. Recovery and confirmation produce a stable record and
clear the expected identity, so the stable result is again readable by BBAB1
tools. The generation, outcome, known-good slot and update ID retain their
existing meaning. BBAB1 pending records retain their legacy recovery behavior
and are ineligible for automatic confirmation. Unknown formats fail validation.

An uncommitted write leaves the original record authoritative. The temporary
file is written, synced and closed before rename. A failed rename is
`STORE_NOT_PUBLISHED`. Once rename succeeds the new record is visible. Failure
of the following directory fsync returns `STORE_DURABILITY_UNKNOWN`; the
operation must be inspected before retrying. Only a completed directory fsync
returns `STORE_DURABLE`. Existing watchdog failure behavior is retained.

## Compatibility and rollout

| Reader or use | BBAB1 | BBAB2 pending |
| --- | --- | --- |
| Existing shared initramfs and extracted target state tool | Existing behavior | Rejects format. In the existing selector an invalid record leads to rescue A, which may differ from known-good |
| AB-09e.1 live shared initramfs and state CLI | Existing behavior | Rejects at the live record boundary. The isolated codec can validate BBAB2 in host tests |
| AB-09e.4 shared initramfs and matching state CLI | Reads stable records. Recovers ready or attempted legacy trials as incomplete without trying the target | Supports verified staging and automatic confirmation |

The shared boot partition supplies `rdinit` independently of which root is
active. The Buildroot host tool builds from the same source and is used for
offline state-image initialization. Neither current root packages a state
tool. The physical trial procedure copied a separate target tool extracted
from the accepted initramfs. That copy must be replaced for a BBAB2 trial,
even if the card still boots the same root. New empty state images can remain
BBAB1. After a staged trial resolves, BBAB1 tools can read its stable
result.

Before enabling BBAB2 staging, install and verify the new shared initramfs,
ensure the matching target management tool is available from either slot,
and start from a stable BBAB1 record. Keep the old root bootable under the new
initramfs. Require a health-capable target for an automatic trial. Restoring
an older initramfs or using an older administrative tool while BBAB2 is
pending is unsupported. Resolve the transaction with the compatible tool
first. Never rewrite an interrupted trial to invent expected identity.

## Embedded payload identity

Build rule used by the Brick post-build hook and verified by SquashFS readback:

1. Enumerate the final installed native application tree
   `usr/share/tortos/card/Brickby` after target transformations such as
   stripping. Include VERSION and exclude only the root-level
   `PAYLOAD-ID` output itself. Sort by unsigned relative path bytes.
2. Hash the domain prefix `BRICKBY-PAYLOAD-V1` followed by a zero byte.
   Append each entry as a one-byte type (`D`, `F`, or `L`), a u32
   big-endian path length and the exact path bytes, and u32 big-endian
   mode bits masked to 07777. For files append the 32-byte binary SHA-256 of
   the installed bytes. For symlinks append a u32 big-endian target length
   and the exact target bytes. Directories have no extra field. Include the
   application root directory with an empty path. Reject unsupported
   entry types and duplicate paths. File aliases are represented by each
   path and its content digest. Inode numbers and timestamps are excluded.
3. Write the lowercase SHA-256 plus LF to `PAYLOAD-ID` and verify the same
   identity from the completed image during trusted staging. At boot the
   watchdog can read the file and VERSION from the verified active root,
   compare them with the transaction and attribute the executables to
   that root without rehashing the partition.

The embedded string identifies the application content described by the
build rule. It does not authenticate a modified filesystem. The separately
recorded image SHA-256 covers the exact installed slot extent, including
padding under the current full-slot write/readback procedure. Verified
staging must check that extent and bind its digest to this record. The
whole-card export hash has a different scope. Compute the slot digest after
embedding the identity. Keeping that digest outside the embedded tree
avoids a circular dependency. Signed release metadata and its trust model
are separate future work.

## Health framing and owner state

ASCII, TAB-delimited, one final LF, maximum 255 bytes including the LF:

```text
BBH1C<TAB>boot-id<TAB>generation<TAB>target<TAB>known-good<TAB>update-id<TAB>payload-id<TAB>nonce<LF>
BBH1R<TAB>boot-id<TAB>generation<TAB>target<TAB>known-good<TAB>update-id<TAB>payload-id<TAB>nonce<LF>
```

`C` is the watchdog challenge. `R` echoes the challenge fields after the
frontend has established readiness. Boot ID is a lowercase canonical Linux
UUID, generation uses the record's nine-digit format, and the nonce is
32 fresh random bytes encoded as 64 lowercase hex digits. The generation
is that of the attempted record, after the attempt transition. There is
no wire-supplied PID or frontend instance ID.

During a trial the forked watchdog owner opens and listens on abstract
AF_UNIX SOCK_SEQPACKET `\0brickby-trial-v1`. Linux binds the listening
credentials at listen time, so the parent must never listen on its behalf.
PID 1 waits at most two seconds from watchdog arming for a readiness pipe
acknowledgement before handing off the trial root. Setup failure selects
known-good after the failed child releases its watchdog descriptor. If
that cannot be established, the hardware watchdog resets the boot. The
listener and accepted connection are nonblocking. The initial process credentials and held proc
directory bind the endpoint to one frontend. The owner closes the listener
when issuing a challenge, so a replacement cannot inherit eligibility.
The frontend checks root credentials, the shared initramfs rdinit executable,
mount namespace and the existing watchdog descriptor before accepting the
owner. PID 1 uses MS_MOVE, chroot and exec without unsharing the mount
namespace or deleting the old initramfs tree. The supervisor retains its
own original root reference, so /proc/PID/root/rdinit should resolve to
the same inode as /proc/PID/exe even after PID 1 changes its root. These
proc references and mount namespace identity still require native
qualification across the actual handoff.

After accepting an eligible frontend, the owner sends the following as two
packets, in order:

```text
BBDL1<TAB>absolute-monotonic-deadline-nanoseconds<LF>
BBH1C<TAB>…<LF>
```

After proving frontend readiness and receiving Diatom's matching pong, the
frontend sends the following as two packets, in order:

```text
BBPE1<TAB>nonce<TAB>diatom-pid<TAB>uid<TAB>gid<TAB>proc-start-ticks<LF>
BBH1R<TAB>…<LF>
```

Auxiliary fields use canonical unsigned decimal with no leading zeros
except zero itself. Each packet is at most 255 bytes including LF.
`BBPE1` uses the identity observed on the existing Diatom connection. The
owner independently reopens the Diatom proc directory and checks executable,
credentials, root, mount namespace and start ticks. It retains proc
references and checks again at publication. BBH1 framing is unchanged.

The owner uses one fresh, nonblocking kernel nonce per eligible challenge.
Missing entropy fails safely and never extends the trial. The absolute
deadline is 90 seconds from watchdog arming. A canonical response must
match the full attempted record and the same frontend instance. One accepted
response consumes the challenge. Before committing, the owner rechecks
root, state and data mounts and the embedded VERSION and PAYLOAD-ID, then
checks the record and deadline under the state lock. The hardware watchdog
remains at 16 seconds. Uncertain post-rename durability is reported and
retains its distinct outcome. A later boot handles the actual surviving
record.
