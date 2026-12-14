#!/usr/bin/env bash
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1 LC_ALL=C TZ=UTC GIT_NO_REPLACE_OBJECTS=1
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
if [[ $here == / ]]; then library=/qualification-release.sh
else library=$(realpath -e -- "$here/../lib/qualification-release.sh")
fi
source "$library"
qualification_name=REL01-D
source_commit=45190438d512d624613ab604758cd697d9b62f83
base_manifest=c780ddfeb7c98b6f7a305caa20c23e47c69c82e6ecb006d7511f681ae423a967
base_unsigned=e0e922c4aa989b200b83ce618f8d2e2efad4882c6a1da21c8c1af7bb9c08a8bd
base_package=6c53f56361e2bf0f81d681d07aaaf918cad630ec93b3f83568a5fcb8f77826cd
factory_sha=dcf79a5ca9f17776415b961405a13e469b3fb12ebe5116ab896d7e3d77c4a28d
public_sha=2ac4bb740f47ef4370172af2514e9e856c03612cb204766ee82061bd928368e9
sdk_receipt_sha=44912299e6f31d6b6319308ad1b7cee4ff8d8a72e27a999ec394379d3489b520
accepted_boot=a6c19e22c259240a33c6570ffe3786c9350a5f567dd6a171dbf0f41a95376fe9
release=r0000000002-rel01-d-theme-fixes
version=2.2.0-rel01-d-theme-fixes
key_id=rel01-b-qual
cohort=rel01-b-qual-v1
hardware=brick-ab-v1
sdk=/work/output-brick/host
package_name="$hardware-$release.bbup"

build_in_container() {
    # Match the canonical build's default mode creation. The export and logs
    # still sit inside the caller's mode-0700 output directory.
    umask 022
    python3 /rel01-d.py workspace /src /baseline/manifest.json /work
    export FLAVOR=brick
    # Drop only the launcher package build directory. This forces the new
    # frontend and overlays through their normal Buildroot make and install path.
    sh /src/scripts/build.sh tortos-dirclean
    BRICK_ARTIFACT_EXPORT=/out sh /src/scripts/build.sh
}

package_in_container() {
    local operation=$1 manifest_sha=$2 prepared_sha=${3-}
    [[ $EUID == 0 && $manifest_sha =~ ^[a-f0-9]{64}$ ]] || die 'invalid container arguments'
    output=/qualification
    cd -- "$output"
    restore_ownership_on_exit "$output"
    local release_tools=/firmware/scripts/brick-update artifact=/artifact
    local public=/qualification-public.pem key=/qualification-private.pem
    local root="$output/prepared/candidate.squashfs" package="$output/$package_name"
    local boot=$accepted_boot wrong_boot verifier payload
    local -a identity=(--key-id "$key_id" --state-compat "$cohort" --release-id "$release"
                       --version "$version" --boot-profile "$accepted_boot")
    printf '%s\n' initialization > phase
    expect_hash "$public_sha" "$public"
    if [[ $operation == prepare ]]; then
        mkdir -- work prepared
        export TMPDIR="$output/work"
        release_record_sdk
        expect_hash "$sdk_receipt_sha" /baseline/sdk-tools.txt
        cmp -- sdk-tools.txt /baseline/sdk-tools.txt
        release_derive_boot "$manifest_sha"
        [[ $boot == "$accepted_boot" ]] || die 'candidate boot profile differs from the accepted hardware profile'
        printf '%s\n' release-inputs > phase
        release_compile_verifier
        "$verifier" "$public" "$key_id" "$hardware" "$boot" "$cohort" /baseline/qualification.bbup > work/enrolled
        grep -Fxq 'release=r0000000001-rel01-b' work/enrolled
        python3 /rel01-d.py binaries /firmware /baseline/manifest.json /artifact/manifest.json \
            /baseline/candidate.squashfs /artifact/sdcard.img "$sdk/bin/unsquashfs" "$output/work" > reused.txt
        release_prepare_root
        sha256sum -- prepared/candidate.squashfs prepared/unsigned-manifest > prepared.sha256
    else
        export TMPDIR="$output/work"
        release_record_sdk
        expect_hash "$sdk_receipt_sha" sdk-tools.txt
        printf '%s\n' signing-authority > phase
        expect_hash "$prepared_sha" prepared.sha256
        sha256sum --strict --check prepared.sha256
        openssl pkey -passin pass: -in "$key" -pubout -outform DER > work/signing-public.der
        openssl pkey -pubin -in "$public" -pubout -outform DER > work/enrolled-public.der
        cmp -- work/signing-public.der work/enrolled-public.der
        # Compile a fresh independent verifier rather than consuming a binary
        # left by the preparation container.
        release_compile_verifier
        payload=$(sed -n 's/^payload_id=//p' prepared/unsigned-manifest)
        [[ $payload =~ ^[a-f0-9]{64}$ ]] || die 'invalid prepared payload identity'
        wrong_boot="0${boot:1}"
        release_sign_package
        release_check_package
        release_negative_tests
        printf '%s\n' artifact-checksums > phase
        sha256sum -- prepared/candidate.squashfs prepared/unsigned-manifest "$package_name" > SHA256SUMS
        sha256sum --strict --check SHA256SUMS
    fi
    printf '%s\n' complete > phase
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return; fi
case ${1-} in
    --inside-build) [[ $# == 1 && $here == / ]]; build_in_container; exit ;;
    --inside-prepare|--inside-sign)
        [[ $here == / && ( $1 == --inside-prepare && $# == 2 || $1 == --inside-sign && $# == 3 ) ]]
        package_in_container "${1#--inside-}" "${@:2}"
        exit ;;
esac
usage() {
    echo 'Usage: rel01-d.sh --produce BASE_DEVELOPMENT_ARTIFACT REL01_B_OUTPUT WORK_VOLUME VENDOR GPU XR829 NEW_OUTPUT'
}
if [[ ${1-} == --help && $# == 1 ]]; then usage; exit; fi
if [[ ${1-} != --produce || $# != 8 ]]; then usage >&2; exit 2; fi

source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start REL01-D
repo=$(cd -- "$here/../.." && pwd -P)
baseline=$(realpath -e -- "$2")
authority=$(realpath -e -- "$3")
volume=$4
vendor=$(realpath -e -- "$5")
gpu=$(realpath -e -- "$6")
xr=$(realpath -e -- "$7")
[[ ! -e $8 && ! -L $8 ]] || die 'output path already exists'
result=$(realpath -e -- "$(dirname -- "$8")")/$(basename -- "$8")
[[ $(id -u) == 1000 && $volume =~ ^[a-zA-Z0-9][a-zA-Z0-9_.-]*$ ]] ||
    die 'use the qualified builder user (uid 1000) and an existing named work volume'
for path in "$repo" "$baseline" "$authority" "$vendor" "$gpu" "$xr" "$result"; do
    [[ $path != *[,\"\\]* && $path != *[[:cntrl:]]* ]] || die 'unsupported path for Docker or checksum receipt'
done
for input in "$repo" "$baseline" "$authority" "$vendor" "$gpu" "$xr"; do
    [[ -d $input && $result/ != "$input/"* ]] || die 'expected input directories and separate output'
done

stage=baseline
expect_hash "$base_manifest" "$baseline/manifest.json"
expect_hash "$base_unsigned" "$authority/prepared/unsigned-manifest"
expect_hash "$base_package" "$authority/qualification.bbup"
expect_hash "$factory_sha" "$authority/factory.img"
expect_hash "$public_sha" "$authority/qualification-public.pem"
expect_hash "$sdk_receipt_sha" "$authority/sdk-tools.txt"
[[ $(stat -c '%u:%a' -- "$authority") == "$(id -u):700" ]] ||
    die 'the REL01-B output directory must be caller-owned and private'
private="$authority/qualification-private.pem"
[[ -f $private && ! -L $private && $(stat -c '%u:%a:%h' -- "$private") == "$(id -u):600:1" ]] ||
    die 'expected the caller-owned private REL01-B key with mode 0600'
grep -Fxq "boot_profile=$accepted_boot" "$authority/boot-profile.txt"
verify_manifest "$repo" "$baseline" > "$proof/baseline.txt"
printf 'release=r0000000001-rel01-b\nactive_slot=A\nauthenticated_floor=1\nboot_profile=%s\n' \
    "$accepted_boot" > "$proof/accepted-hardware.txt"
stage=qualification-sequence-preflight
python3 -B "$here/rel01-d.py" check-claim "$HOME/Brickby-preservation" "$public_sha" "$release"

stage=builder
[[ $(docker image inspect --format '{{.Id}}' "$builder") == "$builder" ]] ||
    die 'the qualified offline builder image is unavailable'
docker volume inspect "$volume" >/dev/null || die 'the qualified build volume is unavailable'
mkdir -m 0700 -- "$result"
echo "Private qualification output: $result"
printf 'source_commit=%s\nbuilder_image=%s\nnetwork=none\n' "$source_commit" "$builder" > "$proof/tools.txt"
{
    (cd "$here"; sha256sum rel01-d.sh rel01-d.py)
    (cd "$here/../lib"; sha256sum qualification-release.sh)
} >> "$proof/tools.txt"

stage=source
git -c core.hooksPath=/dev/null clone --quiet --local --no-checkout -- "$repo" "$result/source"
git -C "$result/source" -c core.hooksPath=/dev/null checkout --quiet --detach "$source_commit"
(cd "$result/source"; bash tools/check-firmware-inputs.sh source &&
    bash tools/check-firmware-inputs.sh vendor "$vendor") > "$result/input.log" 2>&1
cp -- "$vendor/MGBA-BUILD-INPUTS.txt" "$result/"
git -C "$result/source" log -1 --format=fuller > "$result/SOURCE.txt"

offline=(--rm --pull=never --network=none --env PYTHONDONTWRITEBYTECODE=1 --env LC_ALL=C
         --mount "type=bind,src=$here/rel01-d.sh,dst=/rel01-d.sh,readonly"
         --mount "type=bind,src=$here/rel01-d.py,dst=/rel01-d.py,readonly"
         --mount "type=bind,src=$library,dst=/qualification-release.sh,readonly")
src="$result/source"
stage=firmware-build
mkdir -m 0700 -- "$result/development"
docker run "${offline[@]}" --user 1000:1000 --env BRICKBY_MONOREPO=/brickby \
    --mount "type=bind,src=$src,dst=/brickby,readonly" \
    --mount "type=bind,src=$src/firmware,dst=/src,readonly" \
    --mount "type=bind,src=$src/frontend,dst=/tortos,readonly" \
    --mount "type=bind,src=$src/emulator,dst=/diatom,readonly" \
    --mount "type=bind,src=$vendor,dst=/tortos-vendor,readonly" \
    --mount "type=bind,src=$gpu,dst=/brick-gpu,readonly" \
    --mount "type=bind,src=$xr,dst=/brick-xr829,readonly" \
    --mount "type=bind,src=$baseline/manifest.json,dst=/baseline/manifest.json,readonly" \
    --mount "type=bind,src=$result/development,dst=/out" \
    --mount "type=volume,src=$volume,dst=/work,volume-nocopy" "$builder" \
    python3 /src/scripts/brick-artifacts.py locked /work/.brick-build.lock bash /rel01-d.sh --inside-build \
    > "$result/build.log" 2>&1

stage=build-verification
artifact=$(realpath -e -- "$result/development/.brick-sdcard-builds/current")
[[ $artifact/ == "$result/development/.brick-sdcard-builds/"* ]] || die 'unexpected development export path'
verify_manifest "$src" "$artifact" > "$proof/development-image.txt"
grep -Fxq "observed_build_commit=$source_commit" "$proof/development-image.txt"
python3 -B "$here/rel01-d.py" compare "$src/firmware" "$baseline/manifest.json" "$artifact/manifest.json"
manifest_sha=$(sed -n 's/^manifest_sha256=//p' "$proof/development-image.txt")
printf 'build_warning_lines=%s\n' "$(awk '/warning:/{n++} END {print n+0}' "$result/build.log")" > "$proof/build.txt"

output="$result/package"
mkdir -m 0700 -- "$output"
: > "$output/phase"
: > "$output/container-result"
packaging=(--user 0:0
    --mount "type=bind,src=$src/firmware/scripts/brick-update,dst=/firmware/scripts/brick-update,readonly"
    --mount "type=bind,src=$src/firmware/buildroot,dst=/firmware/buildroot,readonly"
    --mount "type=bind,src=$src/firmware/scripts/brick-artifacts.py,dst=/firmware/scripts/brick-artifacts.py,readonly"
    --mount "type=bind,src=$authority/qualification-public.pem,dst=/qualification-public.pem,readonly"
    --mount "type=volume,src=$volume,dst=/work,readonly,volume-nocopy"
    --mount "type=bind,src=$output,dst=/qualification")
stage=offline-preparation
container_receipt=preparation.txt
status=0
docker run "${offline[@]}" "${packaging[@]}" \
    --mount "type=bind,src=$baseline/manifest.json,dst=/baseline/manifest.json,readonly" \
    --mount "type=bind,src=$authority/prepared/candidate.squashfs,dst=/baseline/candidate.squashfs,readonly" \
    --mount "type=bind,src=$authority/qualification.bbup,dst=/baseline/qualification.bbup,readonly" \
    --mount "type=bind,src=$authority/sdk-tools.txt,dst=/baseline/sdk-tools.txt,readonly" \
    --mount "type=bind,src=$artifact/manifest.json,dst=/artifact/manifest.json,readonly" \
    --mount "type=bind,src=$artifact/sdcard.img,dst=/artifact/sdcard.img,readonly" "$builder" \
    bash /rel01-d.sh --inside-prepare "$manifest_sha" > "$result/prepare.log" 2>&1 || status=$?
record_builder_result "$status"
cp -- "$output/boot-profile.txt" "$output/reused.txt" "$output/sdk-tools.txt" "$proof/"
prepared_sha=$(sha256sum -- "$output/prepared.sha256")
prepared_sha=${prepared_sha%% *}

stage=qualification-sequence-claim
python3 -B "$here/rel01-d.py" claim "$HOME/Brickby-preservation" "$public_sha" "$release" "$prepared_sha"
printf 'release=%s\nversion=%s\nsequence=2\nqualification_public_sha256=%s\nprepared_checksums_sha256=%s\n' \
    "$release" "$version" "$public_sha" "$prepared_sha" > "$proof/sequence.txt"

stage=offline-signing
container_receipt=signing.txt
: > "$output/phase"
: > "$output/container-result"
status=0
docker run "${offline[@]}" "${packaging[@]}" \
    --mount "type=bind,src=$private,dst=/qualification-private.pem,readonly" "$builder" \
    bash /rel01-d.sh --inside-sign "$manifest_sha" "$prepared_sha" > "$result/sign.log" 2>&1 || status=$?
record_builder_result "$status"
stage=artifact-verification
(cd "$output"; sha256sum --strict --check SHA256SUMS)
cp -- "$output/verified-package.txt" "$output/negative-results.txt" "$proof/"
cp -- "$output/SHA256SUMS" "$proof/artifact-sha256.txt"
stage=complete
printf 'Verified qualification package: %s\n' "$output/$package_name"
