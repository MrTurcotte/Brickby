# Shared offline release preparation for qualification runners.
builder=sha256:ceab9d0e5f022f9544e6638eb9725bf05083d0c92523e5ce452e59e964c870ad

die() {
    printf '%s: %s\n' "${qualification_name:-REL01-B}" "$*" >&2
    exit 1
}

expect_hash() {
    local expected=$1 file=$2
    [[ -f $file && ! -L $file ]] || die "missing or non-regular input: ${file##*/}"
    printf '%s  %s\n' "$expected" "$file" | sha256sum --status --strict -c - ||
        die "checksum mismatch: ${file##*/}"
}

verify_manifest() {
    python3 - "$@" <<'PY'
from pathlib import Path
import re
import runpy
import subprocess
import sys

repo, artifact = map(Path, sys.argv[1:])
tools = runpy.run_path(str(repo / "firmware/scripts/brick-artifacts.py"))
manifest = artifact / "manifest.json"
record = tools["json_read"](manifest)
manifest_id = tools["digest"](manifest)
image = tools["digest"](artifact / "sdcard.img")
if (record.get("mode") != "development" or record.get("build_succeeded") is not True
        or record.get("observations_changed") is not False
        or image != record.get("image") or image != record["verified"].get("image")
        or record["verified"].get("schema") != 1
        or record["verified"].get("invocation") != record.get("invocation")):
    raise SystemExit("development image or manifest verification failed")

def git(*args):
    return subprocess.check_output(["git", "-C", repo, *args], text=True).strip()

components = {"plastron": "firmware", "launcher": "frontend",
              "diatom": "emulator", "mgba": "cores/mgba"}
observations = record["checkout_observations"]
if set(observations) != components.keys():
    raise SystemExit("expected canonical monorepo build observations")
revision = observations["plastron"]["revision"]
if not re.fullmatch(r"[0-9a-f]{40}", revision):
    raise SystemExit("invalid build revision")
git("merge-base", "--is-ancestor", revision, "HEAD")
for name, path in components.items():
    entry = observations[name]
    if (entry["revision"] != revision or entry["component"] != path or entry["dirty"] is not False
            or entry["tree"] != git("rev-parse", f"{revision}:{path}")):
        raise SystemExit(f"build source observation mismatch: {name}")

if tools["json_read"](manifest) != record or tools["digest"](manifest) != manifest_id:
    raise SystemExit("development manifest changed during preflight")
print(f"manifest_sha256={manifest_id['sha256']}")
print(f"development_sha256={image['sha256']}")
print(f"development_bytes={image['size']}")
print(f"observed_build_commit={revision}")
print(f"qualification_tools_head={git('rev-parse', 'HEAD')}")
PY
}

extract_boot() {
    python3 - "$release_tools" "$artifact" "$sdk" "$output/work" "$1" <<'PY'
import hashlib
import json
from pathlib import Path
import subprocess
import sys

tools, artifact, sdk, work = map(Path, sys.argv[1:5])
sys.path.insert(0, str(tools))
from bootstrap import CHECK, MIB, digest, region
from produce import BOOT_FILES, boot_profile

manifest = artifact / "manifest.json"
data = manifest.read_bytes()
if hashlib.sha256(data).hexdigest() != sys.argv[5]:
    raise SystemExit("development manifest changed after preflight")
record = json.loads(data)
inputs = record["verified"]["inputs"]

boot = work / "boot"
boot.mkdir()
boot_image = work / "boot.vfat"
with (artifact / "sdcard.img").open("rb") as image:
    CHECK["verify_gpt"](image, record["image"]["size"])
    for name, offset, limit in (
        ("u-boot-sunxi-with-spl.bin", CHECK["SPL_OFFSET"], 4 * MIB - CHECK["SPL_OFFSET"]),
        ("rootfs.squashfs", 68 * MIB, 256 * MIB),
        ("state.ext4", 580 * MIB, 16 * MIB),
    ):
        expected = inputs[name]
        size = expected["size"]
        if type(size) is not int or not 0 < size <= limit:
            raise SystemExit(f"invalid manifest extent: {name}")
        if region(image, offset, size) != expected["sha256"]:
            raise SystemExit(f"development image region mismatch: {name}")
    with boot_image.open("xb") as dest:
        region(image, 4 * MIB, 64 * MIB, dest)

for name in BOOT_FILES:
    subprocess.run([sdk / "bin/mcopy", "-i", boot_image, "::/" + name, boot / name],
                   check=True, stdout=sys.stderr)
    if digest(boot / name) != inputs[name]:
        raise SystemExit(f"development boot asset mismatch: {name}")
print(boot_profile(boot))
boot_image.unlink()
for name in BOOT_FILES:
    (boot / name).unlink()
boot.rmdir()
PY
}

expect_rejection() {
    local label=$1 expected=$2 profile=$3 package=$4 result
    if "$verifier" "$public" "$key_id" "$hardware" "$profile" "$cohort" "$package" \
        > "$output/work/$label.stdout" 2> "$output/work/$label.stderr"; then
        die "$label was accepted"
    else
        result=$?
    fi
    [[ $result == 1 && ! -s $output/work/$label.stdout ]] &&
        printf '%s\n' "$expected" | cmp -s - "$output/work/$label.stderr" ||
        die "$label failed for an unexpected reason"
    printf '%s: rejected (%s)\n' "$label" "$expected" >> "$output/negative-results.txt"
}

finish_in_builder() {
    local status=$1 owner=$2 directory=$3 result=$1 ownership=restored
    trap - EXIT
    if ! chown -hRP -- "$owner" "$directory"; then
        printf '%s: output ownership restoration failed\n' "${qualification_name:-REL01-B}" >&2
        ownership=failed
        if (( result == 0 )); then result=1; fi
    fi
    if ! printf '%s %s\n' "$status" "$ownership" > "$directory/container-result"; then
        printf '%s: could not write the container result\n' "${qualification_name:-REL01-B}" >&2
        if (( result == 0 )); then result=1; fi
    fi
    exit "$result"
}

restore_ownership_on_exit() {
    local directory=$1 owner handler
    owner=$(stat -c '%u:%g' -- "$directory")
    # Capture the ownership and path now, before these locals go out of scope.
    printf -v handler 'finish_in_builder "$?" %q %q' "$owner" "$directory"
    trap "$handler" EXIT
}

record_builder_result() {
    local docker_status=$1 phase reported execution=unreported ownership=unreported
    if [[ -f $output/phase && ! -L $output/phase ]] &&
        IFS= read -r -n 64 phase < "$output/phase"; then
        case "$phase" in
            initialization|sdk|boot-profile|compile|qualification-key|prepare-root|sign-package|\
            verify-package|negative-tests|factory-image|artifact-checksums|release-inputs|signing-authority|complete) stage=$phase ;;
        esac
    fi
    if [[ -f $output/container-result && ! -L $output/container-result ]] &&
        IFS= read -r -n 64 reported < "$output/container-result" &&
        [[ $reported =~ ^([0-9]{1,3})\ (restored|failed)$ ]]; then
        execution=${BASH_REMATCH[1]}
        ownership=${BASH_REMATCH[2]}
    fi
    printf 'container_phase=%s\ndocker_exit=%s\nqualification_exit=%s\nownership_restoration=%s\n' \
        "$stage" "$docker_status" "$execution" "$ownership" > "$proof/${container_receipt:-container.txt}"

    case "$ownership" in
        failed)
            printf '%s: output ownership restoration failed; see the private log\n' "${qualification_name:-REL01-B}" >&2
            if [[ $execution == 0 ]]; then stage=ownership-restore; fi
            ;;
        unreported)
            printf '%s: container did not report output ownership restoration\n' "${qualification_name:-REL01-B}" >&2
            ;;
    esac
    if (( docker_status != 0 )); then
        printf '%s: offline qualification failed in %s (%s); see the private log\n' \
            "${qualification_name:-REL01-B}" "$stage" "$docker_status" >&2
        exit "$docker_status"
    fi
    [[ $stage == complete && $execution == 0 && $ownership == restored ]] ||
        die 'builder did not report complete qualification and ownership restoration'
}

release_record_sdk() {
    printf '%s\n' sdk > phase
    local tool
    for tool in bin/unsquashfs bin/mksquashfs bin/mcopy bin/brickby-state-tool \
        sbin/mkfs.ext4 sbin/debugfs sbin/e2fsck; do
        [[ -f $sdk/$tool && -x $sdk/$tool ]] || die "required SDK executable missing: $tool"
        (cd "$sdk" && sha256sum -- "$tool")
    done > sdk-tools.txt
}

release_derive_boot() {
    printf '%s\n' boot-profile > phase
    boot=$(extract_boot "$1")
    [[ $boot =~ ^[0-9a-f]{64}$ ]] || die 'invalid derived boot profile'
    printf 'boot_profile=%s\n' "$boot" > boot-profile.txt
    # Change exactly one hex digit for the negative policy test.
    wrong_boot="0${boot:1}"
    [[ $wrong_boot != "$boot" ]] || wrong_boot="1${boot:1}"
}

release_compile_verifier() {
    printf '%s\n' compile > phase
    verifier="$output/work/bbup-verify"
    cc -std=c11 -O2 -Wall -Wextra -Werror -I"$sdk/include" \
        "$release_tools/verify.c" "$release_tools/package.c" \
        -L"$sdk/lib" -Wl,-rpath,"$sdk/lib" -lcrypto -lz -o "$verifier"
}

release_prepare_root() {
    printf '%s\n' prepare-root > phase
    python3 "$release_tools/prepare-root.py" --artifact "$artifact" --host-dir "$sdk" \
        --public "$public" --output "$output/prepared" "${identity[@]}"
    payload=$(sed -n 's/^payload_id=//p' prepared/unsigned-manifest)
    [[ $payload =~ ^[0-9a-f]{64}$ ]] || die 'invalid prepared payload identity'
}

release_sign_package() {
    printf '%s\n' sign-package > phase
    python3 "$release_tools/produce.py" pack --decoder "$sdk/bin/unsquashfs" \
        --key "$key" --hardware "$hardware" --payload-id "$payload" "${identity[@]}" "$root" "$package"
}

release_check_package() {
    printf '%s\n' verify-package > phase
    "$verifier" "$public" "$key_id" "$hardware" "$boot" "$cohort" "$package" > work/verified
    grep -E '^(release|version|payload_id|image_sha256|root_bytes)=' prepared/unsigned-manifest |
        sort > work/expected
    sort work/verified > work/actual
    cmp work/expected work/actual
    cp -- work/verified verified-package.txt
}

release_negative_tests() {
    printf '%s\n' negative-tests > phase
    head -c -1 -- "$package" > work/truncated.bbup
    expect_rejection truncated-package archive-end "$boot" "$output/work/truncated.bbup"
    rm -- work/truncated.bbup
    expect_rejection mismatched-boot-profile incompatible-boot "$wrong_boot" "$package"
}
