# Brickby authenticated root update package v1

BBUP1 is a root-only development package format. It carries no boot
partition, installer script, user data or credentials. This directory
contains host tools and a host-only installer-boundary fixture.

## Byte format

One gzip member with method 8, FLG zero and MTIME zero. XFL and OS are
informational. Verify the gzip CRC and size trailer and require EOF after
the member. The decompressed stream is the following restricted ustar
archive, in order:

| Name | Exact content constraint |
| --- | --- |
| `manifest` | 1 to 4096 bytes of canonical ASCII described below |
| `manifest.sig` | Exactly 64 raw Ed25519 signature bytes |
| `root.squashfs` | Exactly the signed `root_bytes` bytes, including any padding already present in the verified source file |

Each entry starts with a 512-byte header. Names are exact and NUL-padded.
Mode is `0000644`, UID and GID are each `0000000`, sizes are exactly eleven
octal digits and NUL, mtime is eleven zero digits and NUL, and type is
ASCII `0`. Use the ustar magic `ustar\0` and version `00`. The checksum
field is six octal digits followed by NUL and space, calculated with the
eight checksum bytes set to ASCII spaces. Mode/UID/GID end in NUL.
All other header bytes are zero. Pad each data field to the next 512-byte
boundary with zeros. End with exactly two full zero blocks. Additional
tar padding, tar extensions, traversal names, special files, aliases,
additional gzip members and trailing content are rejected. The reader
never performs extraction.

The manifest is exactly the following ordered fields, with LF after every
line including the last. Values below illustrate types rather than defaults.

```text
BBUP1
key=<trusted key identifier>
hardware=<board/layout identifier>
boot=<64 lowercase hexadecimal characters>
state=<shared-data compatibility identifier>
release=<release/update identifier>
version=<embedded app VERSION>
payload_id=<64 lowercase hexadecimal characters>
root_bytes=<canonical decimal byte count>
root_sha256=<64 lowercase hexadecimal characters>
image_sha256=<64 lowercase hexadecimal characters>
```

Identifiers and version start with an ASCII alphanumeric. Subsequent
characters may be ASCII alphanumerics, period, underscore, hyphen or plus
(except release IDs cannot contain plus). Maximum lengths are 32 for each
of key/hardware/state, 64 for release and 128 for version. Byte count uses
no leading zeros and is in 96…268435456. The decoded root must be native
SquashFS 4.0 with LZ4, a 131072-byte block size and a superblock
`bytes_used` within the declared root. The qualified host producer checks
the full SquashFS semantics and derives `version` and `payload_id`.
The installed byte representation is the root member followed by zeros
to exactly 268435456 bytes. `root_sha256` covers the root member;
`image_sha256` covers that complete installed representation.

Sign the exact manifest bytes with PureEd25519, with the `BBUP1\n`
prefix included as the format domain. Use no separate digest input to
Ed25519. The verifier accepts one trusted key/key-ID pair, hardware ID,
boot profile and shared-data compatibility ID from its trusted caller.
Package fields cannot supply a key or relax policy. Signature verification
precedes interpretation of the manifest. Release order, enrollment,
production trust provisioning and live bootslot compatibility policy
are outside this host prototype. A signed release cannot be assumed to
support a data migration merely because it has a valid signature.

BBBOOT1 defines a host profile of qualified boot files, separate from the
card GPT and FAT metadata. Hash ASCII `BBBOOT1\n` followed by one
`name<TAB>length<TAB>sha256<LF>` for each of `Image`, `Image.lz4`,
`boot.scr`, `brick.dtb` and `initramfs.cpio.gz`, in that order. The target
compatibility reader, module/ABI policy and optional bounded SPL identity
still require integration review. This command hashes a supplied directory
of independently qualified boot assets.

## Host tools and future installer boundary

`produce.py boot-profile DIRECTORY` prints a BBBOOT1 digest.
`produce.py pack` takes a qualified raw SquashFS file, the patched
`unsquashfs`, an externally supplied private key and explicit policy
values. It copies the input once into a sealed anonymous raw-root
snapshot on the host so semantic verification, digests and packaging consume
the same bytes. It publishes only a complete package without replacing
an existing output. The producer uses OpenSSL CLI for signing, Python
hashlib (OpenSSL on the tested host), gzip and the existing semantic verifier.

`bbup-verify PUBKEY KEY_ID HARDWARE BOOT_PROFILE STATE_COMPAT PACKAGE`
authenticates and verifies a local file. C uses OpenSSL EVP for Ed25519
and SHA-256 and zlib for decompression. It copies at most 96 MiB of
compressed input to one sealed memfd. A configured limit may be smaller.
Seal refusal or staging I/O failure fails closed. There is no mutable
fallback or allocation of a full padded image. Parser buffers are bounded
and validation consumes exactly the signed root, bounded archive overhead
and virtual zero padding. The CLI is read-only and does not open a target.

`bbup_prepare()` returns an opaque `bbup_verified` handle only after full
authentication and validation. `bbup_replay()` checks the seals and
passes exactly the verified 256 MiB representation to a caller-provided
sink in a second pass. The caller must separately hold the authorized
installer lock, revalidate the actual inactive target, and manage
invalidation, cancellation, flush, readback and BBAB2 staging. A replay
sink error may have consumed some bytes. It cannot be treated as a
successful install. The test sink only hashes memory. It checks lock
contention and never opens a partition.

## Reproduce host checks

Run from the Plastron checkout. Use ephemeral test keys only. The test
runner creates and removes them in its private temporary workspace.

```bash
scratch=$(mktemp -d)
decoder="$PWD/out/ab09e4-checkpoint-20261204/squashfs-tools-4.6.1/unsquashfs"
cc -std=c11 -O2 -Wall -Wextra -Werror scripts/brick-update/{package,verify}.c \
  -lcrypto -lz -o "$scratch/bbup-verify"
cc -std=c11 -O2 -Wall -Wextra -Werror scripts/brick-update/{package,test-interface}.c \
  -Wl,--wrap=memfd_create,--wrap=write -lcrypto -lz -o "$scratch/interface"
PYTHONDONTWRITEBYTECODE=1 python3 scripts/brick-update/test-package.py \
  "$scratch/bbup-verify" "$scratch/interface" "$decoder"
```

For sanitizer runs use `-O1 -g -fsanitize=address,undefined
-fno-sanitize-recover=undefined -no-pie` in place of `-O2`, and run the
same test command. LeakSanitizer's process inspection is blocked in the
sandbox. Use `ASAN_OPTIONS=detect_leaks=0` there and record that limitation.

## Native retention and release sequencing

The native installer retains the exact authenticated manifest and detached
signature under the p4 transaction lock. It reuses this same manifest
verification for offline restoration without retaining the original
archive. Native installation uses a signed release sequence in the
existing release ID field. The BBUP1 wire format remains unchanged.
See [the installer specification](INSTALLER.md) for the inventory format,
native release ID convention, trust policy and restore commands.
