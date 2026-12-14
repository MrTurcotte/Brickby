# Brickby regression case: The Scarlet Fire Test

**ID:** OTA01-H03 / Scarlet Fire Test
**Named by Flint:** 2026-12-10

**Approved by Dave:** 2026-12-10

**Purpose:** Verify normal consumer OTA installation while Muse plays a familiar audio track in the background, without introducing persistent download debris or compromising the confirmed firmware.

## Procedure

1. Begin on a confirmed firmware with Wi-Fi available and a newer, authorized signed update published to the designated release repository.
2. Start Scarlet Fire in Muse and leave playback active in the background. Use a lawfully obtained copy; this record does not bundle the audio.
3. Open System Updates, select Check for Updates, then Install Update through the normal user interface.
4. Listen for unexpected pauses, distortion, crackling, or stuttering during discovery, download, authentication and installation. Record the owner's audible observations separately from instrumented evidence. Intentional shutdown/restart is not an audio failure.
5. Before restart, verify the staged image, unchanged active and boot partitions, empty private RAM staging and absence of persistent download residue.
6. Restart normally, acknowledge the successful update, and verify the new confirmed firmware, authenticated previous firmware, persistence canaries and boot-history database integrity.

## First execution: 2026-12-10, Brick Hammer

**Result:** Consumer OTA PASS; background Muse active, owner reported success. Specific absence of audible dropouts was not separately recorded, and no objective audio capture was collected.

- Source A21 (2.2.0-ota01-ram-staging02), destination B22 (2.2.0-ota01-ram-staging03).
- Owner receipt: `consumer_ui_staged=yes`, `background_muse=yes`.
- Release `r0000000022-ota01-ram-staging03`, release ID 477149966, asset ID 861822127.
- Package 54,665,983 bytes, SHA-256 `ead1604e158f8e41bea077a1023744947273e73e4ddd7a22a066a03ea986a947`.
- Active B22 padded image SHA-256 `b726a6a3f6086c2804ac849eef6fb721d76574cff1603ddd5550ab4bd9dfdaeb`.
- 120 memory observations; minimum MemAvailable 785828 KiB (767.4 MiB). Observation span includes user interaction and is not a timed installation benchmark.
- 96 MiB private tmpfs, root-owned 0700, nosuid/nodev/noexec. Zero allocated blocks and no entries after staging. Legacy download.part absent at baseline, staged, pending and final snapshots.
- Inactive p3 wrote exactly 524288 sectors; p1 and active p2 write counters remained zero. Both protected hashes matched.
- Stable generation 73, release floor 22; A21 previous-confirmed and restore-eligible. Final boot ID `cb19dd25-0905-4aff-99c5-1f93d80328cb`.
- Both persistence canaries and SQLite integrity passed.

## Evidence

- GIBLETS repository: `the private Brickby qualification evidence archive`
- Pinned commit: `998cde5d10aabc9a304c848b60b21a8142bef8db`
- Path: `logs/20261210T185923Z-18282a339700.txt`
- Archive: 27723 bytes; SHA-256 `e5a41dec421e41956cb7d5f8be5afd2fd32008b9070507897ab45024e58607fe`
- All 12 manifest entries and archive SHA-256 independently verified by Flint.

## Scope

This is the named successful consumer OTA/background playback regression, not a full audio latency or endurance qualification. Do not manufacture an additional firmware release solely to repeat this positive case. Low-memory refusal and interrupted-download cleanup are separate cases; this successful execution does not establish either. The track's redistribution and attribution terms should be verified before bundling it in any distributed test fixture.
