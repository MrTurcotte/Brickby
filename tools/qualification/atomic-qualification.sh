#!/usr/bin/env bash
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1 LC_ALL=C TZ=UTC GIT_NO_REPLACE_OBJECTS=1
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
source "$here/../lib/qualification-release.sh"
qualification_name=REL01-F
b6_release=r0000000006-rel01-f-atomic-demo
b6_version=2.2.0-rel01-f-atomic-demo
b6_root_sha=66571b863f1c3e2e2fdc5283ca86002dfdc91aea8b63725e7a7585f76224f3da
b6_manifest_sha=491c931ce1c6ebaf09cba0a85f5d2144e0875799829418cc8b19d23f1877d10b
b6_package_sha=eb8535b1cde98f88d7a28318ba7615e9c2c53819d2abb537c2bbe1649e7abff3
hardware=brick-ab-v1
key_id=rel01-b-qual
cohort=rel01-b-qual-v1
public_sha=2ac4bb740f47ef4370172af2514e9e856c03612cb204766ee82061bd928368e9
image_sha=ff6681e2336cc7ce101293280f036629d06eb69055aa99ef01a89a46429e9b77
manifest_sha=bc3a17323bd0fab2f4021fea109613e471fff8b39b93921db67b6d791a28ccbc
development_generation=generation-6ceffb0d31c1430f888afd2eb937bbef
source_commit=07bab4876ac7cabcb8d315c3ce183a14990bea8b
assets_sha=ea56e2986e7d77a67e05f5ef1440b3eeb82114b53a251d800d0d90e2188e9532
sdk_sha=44912299e6f31d6b6319308ad1b7cee4ff8d8a72e27a999ec394379d3489b520
expected_boot=a6c19e22c259240a33c6570ffe3786c9350a5f567dd6a171dbf0f41a95376fe9
reference_sha=4b5f2e93eefa0f399398ace685bcb1fed30c552d7c69ba565471cccdec238fa4
volume=brickby-permanent-build.gUJwGTTD
sdk=/work/output-brick/host
receipts=(prepared/candidate.squashfs prepared/unsigned-manifest boot-profile.txt sdk-tools.txt
          atomic-assets.txt manifest-readback.txt)

select_release() {
    sequence=$1
    case "$sequence" in
        6) release=$b6_release; version=$b6_version ;;
        7) qualification_name=REL01-G3
           release=r0000000007-rel01-g3-atomic-redundancy
           version=2.2.0-rel01-g3-atomic-redundancy
           receipts+=(inventory-delta.txt) ;;
        *) die 'supported Atomic qualification sequences are 6 and 7' ;;
    esac
    package_name="$hardware-$release.bbup"
}

approved_receipt() {
    local file
    expect_hash "$1" prepared.sha256
    for file in "${receipts[@]}"; do
        [[ -f $file && ! -L $file ]] || die 'missing or unsafe prepared artifact'
    done
    sha256sum -- "${receipts[@]}" | cmp -s - prepared.sha256 || die 'prepared artifact differs from review'
}

unsigned_readback() {
    python3 -B "$here/atomic-artifact.py" manifest /brickby prepared "$sdk/bin/unsquashfs" \
        "$public" "$key_id" "$cohort" "$release" "$version" "$expected_boot" > "$1"
    python3 -B "$here/atomic-artifact.py" root /brickby "$root" "$sdk/bin/unsquashfs" \
        /reference.squashfs /vendor > "$2"
    expect_hash "$assets_sha" "$2"
    if [[ $sequence == 7 ]]; then
        check_b6 /b6 /b6.bbup
        release_compile_verifier
        "$verifier" "$public" "$key_id" "$hardware" "$boot" "$cohort" /b6.bbup > work/b6-native-verification.txt
        python3 -B /brickby/tools/qualification/prepare-recovery.py signed-manifest \
            /b6.bbup /b6/unsigned-manifest
        printf '%s\n' release-inputs > phase
        python3 -B "$here/atomic-artifact.py" compare /brickby /b6 prepared \
            "$sdk/bin/unsquashfs" "$public" "$expected_boot" "$b6_release" "$b6_version" "$release" "$version" > "$3"
    fi
}

check_b6() {
    expect_hash "$b6_root_sha" "$1/candidate.squashfs"
    expect_hash "$b6_manifest_sha" "$1/unsigned-manifest"
    expect_hash "$b6_package_sha" "$2"
}

inside() {
    local action=$1 reviewed=${2-} payload verifier wrong_boot readback
    [[ $EUID == 0 ]] || die 'packaging needs root inside the isolated builder'
    output=/qualification
    cd "$output"
    restore_ownership_on_exit "$output"
    printf '%s\n' initialization > phase
    release_tools=/brickby/firmware/scripts/brick-update
    artifact=/artifact
    public=/qualification-public.pem
    root="$output/prepared/candidate.squashfs"
    package="$output/$package_name"
    boot=$expected_boot
    local -a identity=(--key-id "$key_id" --state-compat "$cohort" --release-id "$release"
                       --version "$version" --boot-profile "$expected_boot")
    expect_hash "$public_sha" "$public"
    case "$action" in
    prepare)
        mkdir -- work prepared
        export TMPDIR="$output/work"
        release_record_sdk
        expect_hash "$sdk_sha" sdk-tools.txt
        release_derive_boot "$manifest_sha"
        [[ $boot == "$expected_boot" ]] || die 'exported boot profile differs from the accepted cohort'
        release_prepare_root
        expect_hash "$manifest_sha" "$artifact/manifest.json"
        printf '%s\n' release-inputs > phase
        unsigned_readback manifest-readback.txt atomic-assets.txt inventory-delta.txt
        sha256sum -- "${receipts[@]}" > prepared.sha256
        ;;
    check)
        approved_receipt "$reviewed"
        export TMPDIR="$output/work"
        printf '%s\n' sdk > phase
        readback=$(mktemp -d work/readback.XXXXXXXX)
        (cd "$readback"; release_record_sdk; expect_hash "$sdk_sha" sdk-tools.txt)
        printf '%s\n' release-inputs > phase
        unsigned_readback "$readback/manifest-readback.txt" "$readback/atomic-assets.txt" "$readback/inventory-delta.txt"
        cmp -s -- manifest-readback.txt "$readback/manifest-readback.txt" ||
            die 'independent readback lost the reviewed identity'
        if [[ $sequence == 7 ]]; then
            cmp -s -- inventory-delta.txt "$readback/inventory-delta.txt" || die 'independent inventory differs from review'
        fi
        grep -Fxq "boot_profile=$expected_boot" boot-profile.txt
        expect_hash "$sdk_sha" sdk-tools.txt
        ;;
    sign)
        approved_receipt "$reviewed"
        export TMPDIR="$output/work"
        printf '%s\n' sdk > phase
        readback=$(mktemp -d work/sdk.XXXXXXXX)
        (cd "$readback"; release_record_sdk; expect_hash "$sdk_sha" sdk-tools.txt)
        key=/qualification-private.pem
        printf '%s\n' signing-authority > phase
        openssl pkey -passin pass: -in "$key" -pubout -outform DER > work/signing-public.der
        openssl pkey -pubin -in "$public" -pubout -outform DER > work/enrolled-public.der
        cmp -- work/signing-public.der work/enrolled-public.der
        payload=$(sed -n 's/^payload_id=//p' prepared/unsigned-manifest)
        [[ $payload =~ ^[a-f0-9]{64}$ ]] || die 'invalid reviewed payload identity'
        wrong_boot="0${boot:1}"
        release_compile_verifier
        release_sign_package
        release_check_package
        # Reuse the archive framing check to compare the embedded signed manifest.
        python3 -B /brickby/tools/qualification/prepare-recovery.py signed-manifest \
            "$package" prepared/unsigned-manifest > signed-manifest.txt
        release_negative_tests
        sha256sum -- "${receipts[@]}" "$package_name" > SHA256SUMS
        sha256sum --strict -c SHA256SUMS
        ;;
    esac
    printf '%s\n' complete > phase
}

if [[ $here == /runner/qualification ]]; then
    case "${1-}:$#" in
        --inside-prepare:2|--inside-check:3|--inside-sign:3)
            select_release "$2"
            inside "${1#--inside-}" "${3-}"
            exit ;;
    esac
    die 'invalid internal invocation'
fi

usage() {
    echo 'Usage: atomic-qualification.sh --prepare [--sequence 6|7] [NEW_OUTPUT]'
    echo '       atomic-qualification.sh --sign [--sequence 6|7] PREPARED_OUTPUT REVIEWED_RECEIPT_SHA256'
}
case "${1-}" in
    --help) [[ $# == 1 ]] || exit 2; usage; exit ;;
    --prepare|--sign) mode=${1#--}; shift ;;
    *) usage >&2; exit 2 ;;
esac
if [[ ${1-} == --sequence ]]; then
    [[ $# -ge 2 ]] || { usage >&2; exit 2; }
    select_release "$2"
    shift 2
else
    select_release 6
fi
[[ ( $mode == prepare && $# -le 1 ) || ( $mode == sign && $# == 2 ) ]] || { usage >&2; exit 2; }
base="$HOME/Brickby-preservation"
build="$base/atomic-20261213T153138Z"
source_tree="$build/source"
artifact="$build/development/.brick-sdcard-builds/$development_generation"
reference="$base/rel01-e1-seq5-20261213T063640Z/prepared/candidate.squashfs"
authority="$base/rel01-b-20261212T193829Z"
vendor="$HOME/Brickby-consolidation-r2/permanent-build.gUJwGTTD/vendor"
public="$authority/qualification-public.pem"
b6="$base/rel01-f-atomic-unsigned-20261213T163605Z"
b6_package="$b6/$hardware-$b6_release.bbup"
output_prefix=rel01-f-atomic
if [[ $sequence == 7 ]]; then output_prefix=rel01-g3-atomic; fi
requested=${1:-$base/$output_prefix-unsigned-$(date -u +%Y%m%dT%H%M%SZ)}
reviewed=${2-}
[[ ! -L $requested ]] || die 'output path must not be a symlink'
output=$(realpath -e -- "$(dirname -- "$requested")")/$(basename -- "$requested")
for path in "$here" "$build" "$reference" "$authority" "$vendor" "$b6" "$output"; do
    [[ $path != *[,\"\\]* && $path != *[[:cntrl:]]* ]] || die 'unsupported bind mount path'
done
repo=$(cd -- "$here/../.." && pwd -P)
for input in "$repo" "$build" "$authority" "$vendor" "$b6"; do
    [[ $output/ != "$input/"* ]] || die 'output must be separate from input directories'
done
[[ $mode == prepare || $reviewed =~ ^[a-f0-9]{64}$ ]] || die 'explicit reviewed checksum SHA-256 required'

source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start "$qualification_name"
proof=$(realpath -e -- "$proof")
stage=preflight
expect_hash "$manifest_sha" "$artifact/manifest.json"
expect_hash "$image_sha" "$artifact/sdcard.img"
expect_hash "$assets_sha" "$build/atomic-assets.txt"
expect_hash "$sdk_sha" "$build/sdk-tools.txt"
expect_hash "$reference_sha" "$reference"
expect_hash "$public_sha" "$public"
if [[ $sequence == 7 ]]; then check_b6 "$b6/prepared" "$b6_package"; fi
[[ $(git -C "$source_tree" rev-parse HEAD) == "$source_commit" &&
   -z $(git --no-optional-locks -C "$source_tree" status --porcelain --untracked-files=all) ]] ||
    die 'accepted build checkout changed'
(cd "$repo"; bash tools/check-firmware-inputs.sh vendor "$vendor") > /dev/null
ledger=(python3 -I -B "$here/rel01-d.py")
"${ledger[@]}" check-claim "$base" "$public_sha" "$release"
printf 'mode=%s\nrelease=%s\nversion=%s\nsource_commit=%s\nimage_sha256=%s\nmanifest_sha256=%s\npublic_sha256=%s\n' \
    "$mode" "$release" "$version" "$source_commit" "$image_sha" "$manifest_sha" "$public_sha" > "$proof/inputs.txt"

stage=offline-builder
[[ $(docker image inspect --format '{{.Id}}' "$builder") == "$builder" ]] || die 'qualified offline builder unavailable'
docker volume inspect "$volume" >/dev/null
if [[ $mode == prepare ]]; then
    mkdir -m 0700 -- "$output" || die 'prepare requires a new output directory'
else
    [[ -d $output && $(stat -c '%u:%a' -- "$output") == "$(id -u):700" &&
       -d $output/prepared && ! -L $output/prepared && -d $output/work && ! -L $output/work ]] ||
        die 'expected a private, caller-owned prepared output'
    [[ ! -e $output/$package_name && ! -L $output/$package_name ]] || die 'package path already exists'
fi
exec {lock}< "$output"
flock -n "$lock" || die 'output is in use'
cd -- "$output"
printf 'Private Atomic qualification output: %s\n' "$output"
offline=(--rm --pull=never --network=none --user 0:0
         --mount "type=volume,src=$volume,dst=/work,readonly,volume-nocopy"
         --mount "type=bind,src=$source_tree,dst=/brickby,readonly"
         --mount "type=bind,src=$here/..,dst=/runner,readonly"
         --mount "type=bind,src=$artifact,dst=/artifact,readonly"
         --mount "type=bind,src=$public,dst=/qualification-public.pem,readonly"
         --mount "type=bind,src=$reference,dst=/reference.squashfs,readonly"
         --mount "type=bind,src=$vendor,dst=/vendor,readonly"
         --mount "type=bind,src=$output,dst=/qualification")
if [[ $sequence == 7 ]]; then
    offline+=(--mount "type=bind,src=$b6/prepared,dst=/b6,readonly"
              --mount "type=bind,src=$b6_package,dst=/b6.bbup,readonly")
fi

run_builder() {
    local operation=$1 status=0 log file
    shift
    stage="offline-$operation"
    container_receipt="$operation.txt"
    for file in phase container-result; do
        [[ ! -L $file && ( ! -e $file || -f $file ) ]] || die 'unsafe builder receipt'
        : > "$file"
    done
    log=$(mktemp "$operation.XXXXXXXX.log")
    printf 'Private %s log: %s/%s\n' "$operation" "$output" "$log"
    docker run "${offline[@]}" "$@" "$builder" bash /runner/qualification/atomic-qualification.sh \
        "--inside-$operation" "$sequence" ${reviewed:+"$reviewed"} > "$log" 2>&1 || status=$?
    record_builder_result "$status"
}

if [[ $mode == prepare ]]; then
    run_builder prepare
    approved=$(sha256sum -- prepared.sha256)
    printf 'prepared_receipt_sha256=%s\nqualification_claim=unallocated\n' "${approved%% *}" | tee "$proof/approval.txt"
    cp -- prepared.sha256 "$proof/prepared-checksums.txt"
else
    run_builder check
    key="$authority/qualification-private.pem"
    [[ -f $key && ! -L $key && $(stat -c '%u:%a:%h' -- "$key") == "$(id -u):600:1" ]] ||
        die 'expected the private REL01-B qualification key with mode 0600'
    stage=qualification-claim
    "${ledger[@]}" claim "$base" "$public_sha" "$release" "$reviewed"
    printf 'qualification_claim=durable\nreviewed_receipt_sha256=%s\n' "$reviewed" > "$proof/claim.txt"
    run_builder sign --mount "type=bind,src=$key,dst=/qualification-private.pem,readonly"
    sha256sum -- "$package_name" > "$proof/package.txt"
    cp -- negative-results.txt verified-package.txt "$proof/"
fi
cp -- boot-profile.txt atomic-assets.txt manifest-readback.txt sdk-tools.txt "$proof/"
if [[ $sequence == 7 ]]; then cp -- inventory-delta.txt "$proof/"; fi
stage=complete
