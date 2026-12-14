#!/usr/bin/env bash
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1 LC_ALL=C TZ=UTC
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
# The container mounts the same library beside this script.
if [[ $here == / ]]; then library=/qualification-release.sh
else library=$(realpath -e -- "$here/../lib/qualification-release.sh")
fi
# shellcheck source=../lib/qualification-release.sh
source "$library"

qualify_in_builder() {
    artifact=$1 sdk=$2 output=$3 manifest_sha=$4
    release_tools=/firmware/scripts/brick-update
    [[ $EUID == 0 && $output == /qualification && -d $output && ! -L $output && $artifact == /artifact &&
        $manifest_sha =~ ^[0-9a-f]{64}$ ]] || die 'invalid offline builder invocation'
    cd -- "$output"
    restore_ownership_on_exit "$output"
    printf '%s\n' initialization > phase
    mkdir -- work prepared
    export TMPDIR="$output/work"
    release_record_sdk
    local boot wrong_boot
    release_derive_boot "$manifest_sha"
    release_compile_verifier
    local codec="$output/work/factory-receipt"
    cc -std=c11 -O2 -Wall -Wextra -Werror -I/firmware/buildroot/package/brick-rootswitch/src \
        "$release_tools/factory-receipt.c" -o "$codec"

    printf '%s\n' qualification-key > phase
    local key="$output/qualification-private.pem"
    public="$output/qualification-public.pem"
    openssl genpkey -algorithm ED25519 -out "$key"
    chmod 0600 -- "$key"
    openssl pkey -in "$key" -pubout -out "$public"

    key_id=rel01-b-qual
    cohort=rel01-b-qual-v1
    hardware=brick-ab-v1
    local release=r0000000001-rel01-b version=2.2.0-rel01-b payload
    local root="$output/prepared/candidate.squashfs" package="$output/qualification.bbup"
    local -a identity=(--key-id "$key_id" --state-compat "$cohort" --release-id "$release"
                       --version "$version" --boot-profile "$boot")
    release_prepare_root
    release_sign_package
    release_check_package
    release_negative_tests

    printf '%s\n' factory-image > phase
    python3 "$release_tools/assemble-factory.py" --artifact "$artifact" --host-dir "$sdk" \
        --public "$public" --root "$root" --package "$package" --codec "$codec" \
        --verifier "$verifier" --output "$output/factory.img" --payload-id "$payload" "${identity[@]}" \
        > work/factory-result
    grep -Fxq 'FACTORY IMAGE ASSEMBLY VERIFIED' work/factory-result

    printf '%s\n' artifact-checksums > phase
    sha256sum -- prepared/candidate.squashfs prepared/unsigned-manifest qualification-public.pem \
        qualification.bbup factory.img > SHA256SUMS
    sha256sum --strict --check SHA256SUMS
    grep -Fxq "factory_sha256=$(awk '$2=="factory.img" {print $1}' SHA256SUMS)" work/factory-result
    printf '%s\n' complete > phase
}

# Tests source the functions without starting a qualification or publication.
if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return; fi

if [[ ${1-} == --inside-builder && $# == 5 ]]; then
    qualify_in_builder "${@:2}"
    exit
fi

usage() {
    echo 'Usage: rel01-b.sh ARTIFACT_DIRECTORY SDK_LOCATION NEW_OUTPUT_DIRECTORY'
    echo 'SDK_LOCATION is a host directory or VOLUME:/work/path/to/host.'
}

if [[ ${1-} == --help && $# == 1 ]]; then
    usage
    exit
fi
if (( $# != 3 )); then
    usage >&2
    exit 2
fi

# shellcheck source=../lib/giblets-evidence.sh
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start REL01-B
repo=$(cd -- "$here/../.." && pwd -P)
artifact=$(realpath -e -- "$1")
[[ -d $artifact ]] || die 'artifact directory required'
for file in sdcard.img manifest.json; do
    [[ -f $artifact/$file && ! -L $artifact/$file ]] || die "expected a regular $file"
done
[[ ! -e $3 && ! -L $3 ]] || die 'output path already exists'
output=$(realpath -e -- "$(dirname -- "$3")")/$(basename -- "$3")
case "$output/" in
    "$repo/"*|"$artifact/"*) die 'choose output outside the checkout and artifact directory' ;;
esac

sdk=$2
sdk_volume=
if [[ -d $sdk ]]; then
    sdk=$(realpath -e -- "$sdk")
    case "$output/" in
        "$sdk/"*) die 'choose output outside the SDK directory' ;;
    esac
    sdk_path=/work/output-brick/host
    sdk_mount="type=bind,src=$sdk,dst=$sdk_path,readonly"
elif [[ $sdk =~ ^([a-zA-Z0-9][a-zA-Z0-9_.-]*):(/work(/[a-zA-Z0-9_-][a-zA-Z0-9_.-]*)+)$ ]]; then
    sdk_volume=${BASH_REMATCH[1]}
    sdk_path=${BASH_REMATCH[2]}
    sdk_mount="type=volume,src=$sdk_volume,dst=/work,readonly,volume-nocopy"
else
    die 'expected a Buildroot host SDK directory or VOLUME:/work/path/to/host'
fi
for path in "$repo" "$artifact" "$output" "$sdk"; do
    [[ $path != *[,\"]* && $path != *$'\n'* && $path != *$'\r'* ]] || die 'unsupported Docker mount path'
done

stage=development-image
development=$(verify_manifest "$repo" "$artifact")
printf '%s\n' "$development" > "$proof/development-image.txt"
manifest_sha=$(sed -n 's/^manifest_sha256=//p' "$proof/development-image.txt")
stage=builder
[[ $(docker image inspect --format '{{.Id}}' "$builder") == "$builder" ]] ||
    die 'the qualified offline builder image is unavailable'
if [[ -n $sdk_volume ]]; then
    docker volume inspect "$sdk_volume" > /dev/null || die 'the supplied SDK volume is unavailable'
fi
printf 'builder_image=%s\nnetwork=none\n' "$builder" > "$proof/builder.txt"
{
    (cd "$here" && sha256sum rel01-b.sh)
    (cd "$here/../lib" && sha256sum qualification-release.sh)
} > "$proof/runner.txt"

stage=output-directory
mkdir -m 0700 -- "$output"
: > "$output/phase"
: > "$output/container-result"
echo "Private qualification output: $output"
stage=offline-qualification
docker_status=0
# Keep the full Buildroot external tree visible. Release Python resolves board
# policy and package metadata relative to it; the receipt codec uses its headers.
docker run --rm --pull=never --network=none --user 0:0 \
    --mount "type=bind,src=$repo/firmware/scripts/brick-update,dst=/firmware/scripts/brick-update,readonly" \
    --mount "type=bind,src=$repo/firmware/buildroot,dst=/firmware/buildroot,readonly" \
    --mount "type=bind,src=$here/rel01-b.sh,dst=/rel01-b.sh,readonly" \
    --mount "type=bind,src=$library,dst=/qualification-release.sh,readonly" \
    --mount "type=bind,src=$artifact/sdcard.img,dst=/artifact/sdcard.img,readonly" \
    --mount "type=bind,src=$artifact/manifest.json,dst=/artifact/manifest.json,readonly" \
    --mount "$sdk_mount" --mount "type=bind,src=$output,dst=/qualification" \
    "$builder" bash /rel01-b.sh --inside-builder /artifact "$sdk_path" /qualification "$manifest_sha" \
    > "$output/run.log" 2>&1 || docker_status=$?
record_builder_result "$docker_status"

stage=review-evidence
# Only these generated identity and verdict records enter the GIBLETS bundle.
for file in boot-profile.txt sdk-tools.txt verified-package.txt negative-results.txt; do
    cp -- "$output/$file" "$proof/$file"
done
cp -- "$output/SHA256SUMS" "$proof/artifact-sha256.txt"
printf '%s\n' 'Host assembly and readback verified. Qualification-only trust.' > "$proof/scope.txt"
stage=complete
echo 'REL01-B host qualification complete.'
