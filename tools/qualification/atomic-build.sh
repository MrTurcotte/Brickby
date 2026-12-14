#!/usr/bin/env bash
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1 LC_ALL=C TZ=UTC GIT_NO_REPLACE_OBJECTS=1
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
source "$here/../lib/qualification-release.sh"
qualification_name=ATOMIC-BUILD
atomic_commit=07bab4876ac7cabcb8d315c3ce183a14990bea8b
baseline_sha=460f7dfaa459f580b028f871c23f3a2178b20aa743b00ca3f55d073237fa5285
sdk_sha=44912299e6f31d6b6319308ad1b7cee4ff8d8a72e27a999ec394379d3489b520
boot_expected=a6c19e22c259240a33c6570ffe3786c9350a5f567dd6a171dbf0f41a95376fe9
a5_root_sha=4b5f2e93eefa0f399398ace685bcb1fed30c552d7c69ba565471cccdec238fa4
sdk=/work/output-brick/host
volume=brickby-permanent-build.gUJwGTTD

verify_build() {
    export TMPDIR=/out/work
    output=/out
    cd -- "$output"
    release_record_sdk
    expect_hash "$sdk_sha" sdk-tools.txt
    expect_hash "$baseline_sha" /baseline.json
    expect_hash "$a5_root_sha" /reference.squashfs
    python3 -B "$here/atomic-artifact.py" workspace /brickby /baseline.json
    export FLAVOR=brick
    umask 022
    printf '%s\n' build > phase
    sh /src/scripts/build.sh splash-dirclean tortos-dirclean
    BRICK_ARTIFACT_EXPORT=/out/development sh /src/scripts/build.sh
    release_record_sdk
    expect_hash "$sdk_sha" sdk-tools.txt
    artifact=$(realpath -e /out/development/.brick-sdcard-builds/current)
    [[ $artifact == /out/development/.brick-sdcard-builds/generation-* ]] || die 'invalid development export'
    verify_manifest /brickby "$artifact" > development-receipt.txt
    grep -Fxq "observed_build_commit=$1" development-receipt.txt
    release_tools=/src/scripts/brick-update
    release_derive_boot "$(sed -n 's/^manifest_sha256=//p' development-receipt.txt)"
    [[ $boot == "$boot_expected" ]] || die 'boot profile differs from the running qualification cohort'
    printf '%s\n' readback > phase
    grep -Fxq 'BR2_PACKAGE_BRICK_OTA_PUBLIC=y' /work/output-brick/.config
    python3 -B "$here/atomic-artifact.py" development /brickby /baseline.json "$artifact" \
        "$sdk/bin/unsquashfs" /reference.squashfs /tortos-vendor > atomic-assets.txt
    printf '%s\n' complete > phase
}

if [[ ${1-} == --inside-build && $# == 2 && $here == /runner/qualification ]]; then
    verify_build "$2"
    exit
fi

usage() {
    echo 'Usage: atomic-build.sh SOURCE_COMMIT REL01_D2_OUTPUT A5_ROOT VENDOR GPU XR829 NEW_OUTPUT'
}
if [[ ${1-} == --help && $# == 1 ]]; then usage; exit; fi
[[ $# == 7 && $1 =~ ^[a-f0-9]{40}$ ]] || { usage >&2; exit 2; }
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start ATOMIC-BUILD
commit=$1
repo=$(cd -- "$here/../.." && pwd -P)
d2=$(realpath -e -- "$2")
reference=$(realpath -e -- "$3")
vendor=$(realpath -e -- "$4")
gpu=$(realpath -e -- "$5")
xr=$(realpath -e -- "$6")
[[ ! -e $7 && ! -L $7 ]] || die 'output path already exists'
out=$(realpath -e -- "$(dirname -- "$7")")/$(basename -- "$7")
for path in "$repo" "$d2" "$reference" "$vendor" "$gpu" "$xr" "$out"; do
    [[ $path != *[,\"\\]* && $path != *[[:space:]]* ]] || die 'unsupported host path'
done
for input in "$repo" "$d2" "$vendor" "$gpu" "$xr"; do
    [[ -d $input && $out/ != "$input/"* ]] || die 'expected isolated output'
done
stage=inputs
[[ $(id -u) == 1000 ]] || die 'expected qualified builder user, uid 1000'
git -C "$repo" merge-base --is-ancestor "$commit" main
git -C "$repo" diff --quiet "$atomic_commit" "$commit" -- branding firmware frontend emulator cores ||
    die 'source components differ from accepted Atomic source'
baseline="$d2/development/.brick-sdcard-builds/generation-fa69e2c1cddd436493a12e2efe8fe551/manifest.json"
expect_hash "$baseline_sha" "$baseline"
expect_hash "$a5_root_sha" "$reference"
printf 'source_commit=%s\nbuilder=%s\nvolume=%s\nsdk_receipt_sha256=%s\n' \
    "$commit" "$builder" "$volume" "$sdk_sha" > "$proof/inputs.txt"
stage=builder
[[ $(docker image inspect --format '{{.Id}}' "$builder") == "$builder" ]] || die 'pinned offline builder unavailable'
docker volume inspect "$volume" >/dev/null
mkdir -m 0700 -- "$out"
printf 'Private unsigned output: %s\n' "$out"
git -c core.hooksPath=/dev/null clone --quiet --local --no-hardlinks --no-checkout -- "$repo" "$out/source"
git -C "$out/source" -c core.hooksPath=/dev/null checkout --quiet --detach "$commit"
src="$out/source"
(cd -- "$src"; bash tools/check-firmware-inputs.sh source; bash tools/check-firmware-inputs.sh vendor "$vendor") \
    > "$out/input.log" 2>&1
mkdir -m 0700 -- "$out/work" "$out/development"
stage=offline-build
status=0
docker run --rm --pull=never --network=none --user 1000:1000 --env BRICKBY_MONOREPO=/brickby \
    --mount "type=bind,src=$here,dst=/runner/qualification,readonly" \
    --mount "type=bind,src=$here/../lib,dst=/runner/lib,readonly" \
    --mount "type=bind,src=$src,dst=/brickby,readonly" \
    --mount "type=bind,src=$src/firmware,dst=/src,readonly" \
    --mount "type=bind,src=$src/frontend,dst=/tortos,readonly" \
    --mount "type=bind,src=$src/emulator,dst=/diatom,readonly" \
    --mount "type=bind,src=$vendor,dst=/tortos-vendor,readonly" \
    --mount "type=bind,src=$gpu,dst=/brick-gpu,readonly" \
    --mount "type=bind,src=$xr,dst=/brick-xr829,readonly" \
    --mount "type=bind,src=$baseline,dst=/baseline.json,readonly" \
    --mount "type=bind,src=$reference,dst=/reference.squashfs,readonly" \
    --mount "type=bind,src=$out,dst=/out" \
    --mount "type=volume,src=$volume,dst=/work,volume-nocopy" "$builder" \
    python3 -B /src/scripts/brick-artifacts.py locked /work/.brick-build.lock \
    bash /runner/qualification/atomic-build.sh --inside-build "$commit" > "$out/build.log" 2>&1 || status=$?
phase=unreported
if [[ -f $out/phase ]]; then
    IFS= read -r -n 32 phase < "$out/phase" || phase=unreported
    case $phase in sdk|build|boot-profile|readback|complete) ;; *) phase=unreported ;; esac
fi
printf 'builder_exit=%s\nphase=%s\n' "$status" "$phase" > "$proof/build.txt"
(( status == 0 )) || exit "$status"
[[ $phase == complete ]] || die 'build did not complete verification'
cp -- "$out/"{development-receipt,boot-profile,atomic-assets,sdk-tools}.txt "$proof/"
(cd -- "$out"; sha256sum -- development-receipt.txt boot-profile.txt atomic-assets.txt sdk-tools.txt > BUILD-SHA256SUMS)
stage=complete
