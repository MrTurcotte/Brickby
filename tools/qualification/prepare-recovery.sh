#!/usr/bin/env bash
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1 LC_ALL=C TZ=UTC
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
if [[ $here == / ]]; then library=/qualification-release.sh
else library=$(realpath -e -- "$here/../lib/qualification-release.sh")
fi
source "$library"
qualification_name=REL01-E1
manifest_sha=460f7dfaa459f580b028f871c23f3a2178b20aa743b00ca3f55d073237fa5285
development_sha=390ad5ced7194b7a8da6363a68d59193f9f55ee118598a65f842b161656c4485
b2_root_sha=7ecb9112cb9ea8e7f95c0b5d020c8f7b8d691ceec2edfcebc65523f6b0615252
b2_manifest_sha=6da4180b40acb3ab38a505acafe3a2a29c207c5e5e9bdf6879bb5d547137bda0
b2_package_sha=a2d185d11e679a78a07da8c9e17d7b815f2f2ae88fc3edc0dbe288ca53135fb4
b2_package=brick-ab-v1-r0000000002-rel01-d-theme-fixes.bbup
public_sha=2ac4bb740f47ef4370172af2514e9e856c03612cb204766ee82061bd928368e9
sdk_receipt_sha=44912299e6f31d6b6319308ad1b7cee4ff8d8a72e27a999ec394379d3489b520
accepted_boot=a6c19e22c259240a33c6570ffe3786c9350a5f567dd6a171dbf0f41a95376fe9
volume=brickby-permanent-build.gUJwGTTD
sdk=/work/output-brick/host
hardware=brick-ab-v1
key_id=rel01-b-qual
cohort=rel01-b-qual-v1

select_identity() {
    case "$1" in
        3) label=interrupted ;;
        4) label=failed-trial ;;
        5) label=recovered-update ;;
        *) die 'sequence must be 3, 4 or 5' ;;
    esac
    printf -v release 'r%010d-rel01-e1-%s' "$1" "$label"
    version="2.2.0-rel01-e1-$label"
    package_name="$hardware-$release.bbup"
}

receipt_files=(prepared/candidate.squashfs prepared/unsigned-manifest root-comparison.txt)

approved_inputs() {
    local receipt=$1 item
    expect_hash "$receipt" prepared.sha256
    for item in "${receipt_files[@]}"; do
        [[ -f $item && ! -L $item ]] || die "missing regular review input: $item"
    done
    # Check fixed names. Never allow a supplied receipt to name another file.
    sha256sum -- "${receipt_files[@]}" | cmp -s - prepared.sha256 ||
        die 'prepared bytes differ from the approved receipt'
}

compare_root() {
    python3 -B /prepare-recovery.py compare /baseline/prepared prepared "$sdk/bin/unsquashfs" \
        "$public" "$accepted_boot" "$release" "$version"
}

inside_builder() {
    local action=$1 receipt=${2-}
    [[ $EUID == 0 && $here == / ]] || die 'invalid container entry'
    output=/qualification
    cd -- "$output"
    restore_ownership_on_exit "$output"
    printf '%s\n' initialization > phase
    local public=/qualification-public.pem key=/qualification-private.pem
    local release_tools=/firmware/scripts/brick-update artifact=/artifact
    local root="$output/prepared/candidate.squashfs" package="$output/$package_name"
    local boot=$accepted_boot wrong_boot="0${accepted_boot:1}" verifier payload
    local -a identity=(--key-id "$key_id" --state-compat "$cohort" --release-id "$release"
                       --version "$version" --boot-profile "$accepted_boot")
    expect_hash "$public_sha" "$public"
    if [[ $action == prepare ]]; then mkdir -- work prepared; fi
    export TMPDIR="$output/work"
    release_record_sdk
    expect_hash "$sdk_receipt_sha" sdk-tools.txt
    if [[ $action != sign ]]; then
        expect_hash "$b2_root_sha" /baseline/prepared/candidate.squashfs
        expect_hash "$b2_manifest_sha" /baseline/prepared/unsigned-manifest
        release_derive_boot "$manifest_sha"
        [[ $boot == "$accepted_boot" ]] || die 'shared boot profile differs from B2'
    fi

    case "$action" in
        prepare)
            expect_hash "$b2_package_sha" "/baseline/$b2_package"
            release_compile_verifier
            "$verifier" "$public" "$key_id" "$hardware" "$boot" "$cohort" "/baseline/$b2_package" > work/b2-verified
            grep -Fxq 'release=r0000000002-rel01-d-theme-fixes' work/b2-verified
            python3 -B /prepare-recovery.py signed-manifest "/baseline/$b2_package" /baseline/prepared/unsigned-manifest
            release_prepare_root
            printf '%s\n' release-inputs > phase
            compare_root > root-comparison.txt
            sha256sum -- "${receipt_files[@]}" > prepared.sha256
            ;;
        check)
            printf '%s\n' release-inputs > phase
            approved_inputs "$receipt"
            compare_root | cmp -s - root-comparison.txt ||
                die 'approved comparison failed independent readback'
            ;;
        sign)
            printf '%s\n' signing-authority > phase
            approved_inputs "$receipt"
            openssl pkey -passin pass: -in "$key" -pubout -outform DER > work/signing-public.der
            openssl pkey -pubin -in "$public" -pubout -outform DER > work/enrolled-public.der
            cmp -- work/signing-public.der work/enrolled-public.der
            payload=$(sed -n 's/^payload_id=//p' prepared/unsigned-manifest)
            [[ $payload =~ ^[a-f0-9]{64}$ ]] || die 'invalid approved payload identity'
            release_compile_verifier
            release_sign_package
            release_check_package
            python3 -B /prepare-recovery.py signed-manifest "$package" prepared/unsigned-manifest \
                > signed-manifest.txt
            release_negative_tests
            printf '%s\n' artifact-checksums > phase
            sha256sum -- "${receipt_files[@]}" "$package_name" > SHA256SUMS
            sha256sum --strict --check SHA256SUMS
            ;;
    esac
    printf '%s\n' complete > phase
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return; fi
case ${1-} in
    --inside-prepare|--inside-check|--inside-sign)
        [[ ( $1 == --inside-prepare && $# == 2 ) || ( $1 != --inside-prepare && $# == 3 ) ]] ||
            die 'invalid container arguments'
        select_identity "$2"
        inside_builder "${1#--inside-}" "${3-}"
        exit ;;
esac
usage() {
    echo 'Usage: prepare-recovery.sh --prepare SEQUENCE REL01_D2_OUTPUT REL01_B_OUTPUT NEW_OUTPUT'
    echo '       prepare-recovery.sh --sign SEQUENCE REL01_D2_OUTPUT REL01_B_OUTPUT PREPARED_OUTPUT REVIEWED_RECEIPT_SHA256'
}
if [[ ${1-} == --help && $# == 1 ]]; then usage; exit; fi
if [[ ( ${1-} != --prepare || $# != 5 ) && ( ${1-} != --sign || $# != 6 ) ]]; then usage >&2; exit 2; fi
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start REL01-E1
proof=$(realpath -e -- "$proof")
mode=${1#--}
sequence=$2
select_identity "$sequence"
receipt=${6-}
if [[ $mode == sign ]]; then
    [[ $receipt =~ ^[a-f0-9]{64}$ ]] || die 'explicit reviewed receipt SHA-256 required'
fi
repo=$(cd -- "$here/../.." && pwd -P)
d2=$(realpath -e -- "$3")
authority=$(realpath -e -- "$4")
artifact=$(realpath -e -- "$d2/development/.brick-sdcard-builds/generation-fa69e2c1cddd436493a12e2efe8fe551")
[[ ! -L $5 ]] || die 'output directory must not be a symlink'
output=$(realpath -e -- "$(dirname -- "$5")")/$(basename -- "$5")
[[ ! -L $output ]] || die 'output directory must not be a symlink'
for path in "$repo" "$d2" "$authority" "$artifact" "$output"; do
    [[ $path != *[,\"\\]* && $path != *[[:cntrl:]]* ]] || die 'unsupported path for Docker or checksum receipt'
done
for input in "$repo" "$d2" "$authority" "$artifact"; do
    [[ -d $input && $output/ != "$input/"* ]] || die 'expected input directories and separate output'
done
stage=baseline
expect_hash "$manifest_sha" "$artifact/manifest.json"
expect_hash "$development_sha" "$artifact/sdcard.img"
expect_hash "$b2_root_sha" "$d2/package/prepared/candidate.squashfs"
expect_hash "$b2_manifest_sha" "$d2/package/prepared/unsigned-manifest"
expect_hash "$b2_package_sha" "$d2/package/$b2_package"
expect_hash "$public_sha" "$authority/qualification-public.pem"
expect_hash "$sdk_receipt_sha" "$authority/sdk-tools.txt"
printf 'release=%s\nversion=%s\nmode=%s\nb2_root_sha256=%s\ndevelopment_sha256=%s\n' \
    "$release" "$version" "$mode" "$b2_root_sha" "$development_sha" > "$proof/inputs.txt"
printf 'builder_image=%s\nsdk_volume=%s\nsdk_receipt_sha256=%s\npublic_sha256=%s\n' \
    "$builder" "$volume" "$sdk_receipt_sha" "$public_sha" > "$proof/builder.txt"
stage=qualification-sequence-preflight
ledger=(python3 -I -B "$here/rel01-d.py")
"${ledger[@]}" check-claim "$HOME/Brickby-preservation" "$public_sha" "$release"
stage=builder
[[ $(docker image inspect --format '{{.Id}}' "$builder") == "$builder" ]] || die 'qualified offline builder unavailable'
docker volume inspect "$volume" >/dev/null || die 'qualified SDK volume unavailable'
if [[ $mode == prepare ]]; then
    mkdir -m 0700 -- "$output" || die 'prepare requires a new output directory'
else
    [[ -d $output && $(stat -c '%u:%a' -- "$output") == "$(id -u):700" && -d $output/work &&
       ! -L $output/work && -d $output/prepared && ! -L $output/prepared ]] ||
        die 'expected a caller-owned private prepared directory'
fi
exec {output_lock}< "$output"
flock -n "$output_lock" || die 'output already in use'
cd -- "$output"
printf 'Private qualification output: %s\n' "$output"

offline=(--rm --pull=never --network=none --user 0:0
         --mount "type=bind,src=$here/prepare-recovery.sh,dst=/prepare-recovery.sh,readonly"
         --mount "type=bind,src=$here/prepare-recovery.py,dst=/prepare-recovery.py,readonly"
         --mount "type=bind,src=$library,dst=/qualification-release.sh,readonly"
         --mount "type=bind,src=$repo/firmware/scripts/brick-update,dst=/firmware/scripts/brick-update,readonly"
         --mount "type=bind,src=$repo/firmware/buildroot,dst=/firmware/buildroot,readonly"
         --mount "type=bind,src=$authority/qualification-public.pem,dst=/qualification-public.pem,readonly"
         --mount "type=volume,src=$volume,dst=/work,readonly,volume-nocopy"
         --mount "type=bind,src=$output,dst=/qualification")
baseline=(--mount "type=bind,src=$artifact,dst=/artifact,readonly"
          --mount "type=bind,src=$d2/package/prepared,dst=/baseline/prepared,readonly")
run_builder() {
    local phase_name=$1 rc=0 log file
    shift
    stage="offline-$phase_name"
    container_receipt="$phase_name.txt"
    for file in phase container-result; do
        [[ ! -L $file && ( ! -e $file || -f $file ) ]] || die 'unsafe builder receipt'
        : > "$file"
    done
    log=$(mktemp "$phase_name.XXXXXXXX.log")
    printf 'Private %s log: %s/%s\n' "$phase_name" "$output" "$log"
    docker run "${offline[@]}" "$@" > "$log" 2>&1 || rc=$?
    record_builder_result "$rc"
}
if [[ $mode == prepare ]]; then
    run_builder prepare "${baseline[@]}" \
        --mount "type=bind,src=$d2/package/$b2_package,dst=/baseline/$b2_package,readonly" \
        "$builder" bash /prepare-recovery.sh --inside-prepare "$sequence"
    sha256sum prepared.sha256 | awk '{print "prepared_receipt_sha256=" $1}' | tee "$proof/approval.txt"
    cp -- boot-profile.txt root-comparison.txt "$proof/"
    cp -- prepared.sha256 "$proof/prepared-checksums.txt"
    stage=unsigned-ready
else
    stage=unsigned-approval
    approved_inputs "$receipt"
    [[ ! -e $package_name && ! -L $package_name ]] ||
        die 'signing output already exists'
    run_builder check "${baseline[@]}" "$builder" bash /prepare-recovery.sh --inside-check "$sequence" "$receipt"
    private="$authority/qualification-private.pem"
    [[ $(stat -c '%u:%a' -- "$authority") == "$(id -u):700" &&
       -f $private && ! -L $private && $(stat -c '%u:%a:%h' -- "$private") == "$(id -u):600:1" ]] ||
        die 'expected the private caller-owned REL01-B signing authority'
    stage=qualification-sequence-claim
    "${ledger[@]}" claim "$HOME/Brickby-preservation" "$public_sha" "$release" "$receipt"
    printf 'release=%s\nprepared_receipt_sha256=%s\nclaim=durable\n' "$release" "$receipt" > "$proof/claim.txt"
    run_builder sign --mount "type=bind,src=$private,dst=/qualification-private.pem,readonly" \
        "$builder" bash /prepare-recovery.sh --inside-sign "$sequence" "$receipt"
    stage=artifact-verification
    sha256sum --strict --check SHA256SUMS
    cp -- verified-package.txt signed-manifest.txt negative-results.txt root-comparison.txt "$proof/"
    cp -- SHA256SUMS "$proof/artifact-checksums.txt"
    stage=complete
    printf 'Verified qualification package: %s/%s\n' "$output" "$package_name"
fi
