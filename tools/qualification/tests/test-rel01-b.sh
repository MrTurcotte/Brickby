#!/usr/bin/env bash
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd -P)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
mkdir -- "$scratch/bin" "$scratch/artifact"
export REL01_TEST_RUNNER="$repo/tools/qualification/rel01-b.sh"
REL01_TEST_CHOWN=$(command -v chown)
export REL01_TEST_CHOWN
export BRICKBY_EVIDENCE_ROOT="$scratch/evidence"
export BRICKBY_GIBLETS="$scratch/bin/giblets"
export PATH="$scratch/bin:$PATH"

printf 'synthetic development image\n' > "$scratch/artifact/sdcard.img"
python3 - "$repo" "$scratch/artifact" <<'PY'
import hashlib
import json
from pathlib import Path
import subprocess
import sys

repo, artifact = map(Path, sys.argv[1:])

def git(ref):
    return subprocess.check_output(["git", "-C", repo, "rev-parse", ref], text=True).strip()

data = (artifact / "sdcard.img").read_bytes()
image = {"sha256": hashlib.sha256(data).hexdigest(), "size": len(data)}
revision = git("HEAD")
components = {"plastron": "firmware", "launcher": "frontend",
              "diatom": "emulator", "mgba": "cores/mgba"}
observations = {name: {"component": path, "dirty": False, "revision": revision,
                       "tree": git(f"{revision}:{path}")} for name, path in components.items()}
record = {"schema": 1, "mode": "development", "build_succeeded": True,
          "observations_changed": False, "invocation": "fixture", "image": image,
          "checkout_observations": observations,
          "verified": {"schema": 1, "invocation": "fixture", "image": image}}
(artifact / "manifest.json").write_text(json.dumps(record), encoding="utf-8")
PY

cat > "$scratch/bin/giblets" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ $1 == pack ]]
cd -- "$2"
sha256sum --strict -c SHA256SUMS
if grep -Fq 'PRIVATE-FIXTURE' ./*.txt; then exit 92; fi
printf '%s\n' "$2" > "$BRICKBY_EVIDENCE_ROOT/last-run"
SH

cat > "$scratch/bin/chown" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ $# == 4 && $1 == -hRP && $2 == -- && $4 == "$REL01_TEST_OUTPUT" ]]
[[ $3 == "$(stat -c '%u:%g' "$4")" ]]
printf '%s\n' "$3" > "$4/chown-called"
if [[ $REL01_TEST_MODE == *cleanup-fail ]]; then
    echo 'simulated chown failure' >&2
    exit 8
fi
exec "$REL01_TEST_CHOWN" "$@"
SH

cat > "$scratch/bin/docker" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
case "$1:$2" in
    image:inspect) printf '%s\n' "${!#}"; exit ;;
    volume:inspect) [[ $3 == brickby-permanent-build.gUJwGTTD ]]; exit ;;
    run:--rm) ;;
    *) exit 91 ;;
esac
repo=${REL01_TEST_RUNNER%/tools/qualification/rel01-b.sh}
test_arg() { printf '%s\n' "${@:2}" | grep -Fxq -- "$1"; }
test_arg "type=bind,src=$repo/firmware/buildroot,dst=/firmware/buildroot,readonly" "$@"
test_arg "type=bind,src=$repo/firmware/scripts/brick-update,dst=/firmware/scripts/brick-update,readonly" "$@"
test_arg "type=bind,src=$repo/tools/lib/qualification-release.sh,dst=/qualification-release.sh,readonly" "$@"
test_arg 'type=volume,src=brickby-permanent-build.gUJwGTTD,dst=/work,readonly,volume-nocopy' "$@"
test_arg '--network=none' "$@"
test_arg '--pull=never' "$@"
test_arg '/work/output-brick/host' "$@"
REL01_TEST_OUTPUT=$(printf '%s\n' "$@" | sed -n 's/^type=bind,src=\(.*\),dst=\/qualification$/\1/p')
export REL01_TEST_OUTPUT
[[ $(stat -c %a "$REL01_TEST_OUTPUT") == 700 ]]
if [[ $REL01_TEST_MODE == no-receipt ]]; then
    echo 'PRIVATE-FIXTURE' > "$REL01_TEST_OUTPUT/phase"
    exit 0
fi
if [[ $REL01_TEST_MODE == docker-failure ]]; then
    echo 'PRIVATE-FIXTURE' >&2
    exit 125
fi

# Execute the real EXIT callback in a separate Bash process, with a fixture
# operation in place of privileged image construction.
source "$REL01_TEST_RUNNER"
restore_ownership_on_exit "$REL01_TEST_OUTPUT"
ln -s -- "$REL01_TEST_SENTINEL" "$REL01_TEST_OUTPUT/external"
ln -s -- "$(dirname -- "$REL01_TEST_SENTINEL")" "$REL01_TEST_OUTPUT/external-dir"
printf '%s\n' 'PRIVATE-FIXTURE' > "$REL01_TEST_OUTPUT/qualification-private.pem"
echo 'PRIVATE-FIXTURE'
if [[ $REL01_TEST_MODE == failure* ]]; then
    printf '%s\n' prepare-root > "$REL01_TEST_OUTPUT/phase"
    exit 19
fi
for file in boot-profile.txt sdk-tools.txt verified-package.txt negative-results.txt SHA256SUMS; do
    echo 'simulated qualification output' > "$REL01_TEST_OUTPUT/$file"
done
printf '%s\n' complete > "$REL01_TEST_OUTPUT/phase"
SH

chmod +x -- "$scratch/bin/"*
mkdir -- "$scratch/outside"
export REL01_TEST_SENTINEL="$scratch/outside/file"
touch -- "$REL01_TEST_SENTINEL"
sentinel=$(stat -c '%u:%g %z' "$REL01_TEST_SENTINEL")

run_case() {
    local mode=$1 expected=$2 phase=$3 execution=$4 ownership=$5 result_stage=$6
    local rc=0 out="$scratch/$mode" proof docker_expected=$2
    if [[ $mode == no-receipt ]]; then docker_expected=0; fi
    REL01_TEST_MODE=$mode "$REL01_TEST_RUNNER" "$scratch/artifact" \
        brickby-permanent-build.gUJwGTTD:/work/output-brick/host "$out" > "$scratch/$mode.log" 2>&1 || rc=$?
    if [[ $rc != "$expected" ]]; then
        cat "$scratch/$mode.log" >&2
        printf '%s: expected exit %s, got %s\n' "$mode" "$expected" "$rc" >&2
        return 1
    fi
    proof=$(< "$BRICKBY_EVIDENCE_ROOT/last-run")
    grep -Fxq "REL01-B exit=$expected stage=$result_stage" "$proof/RESULT.txt"
    grep -Fxq "container_phase=$phase" "$proof/container.txt"
    grep -Fxq "docker_exit=$docker_expected" "$proof/container.txt"
    grep -Fxq "qualification_exit=$execution" "$proof/container.txt"
    grep -Fxq "ownership_restoration=$ownership" "$proof/container.txt"
    if [[ $ownership != unreported ]]; then
        [[ -f $out/chown-called && -L $out/external && -f $out/qualification-private.pem ]]
    fi
    if [[ $ownership == failed ]]; then
        grep -Fq 'output ownership restoration failed' "$scratch/$mode.log"
        grep -Fq 'simulated chown failure' "$out/run.log"
    fi
    [[ $(stat -c '%u:%g %z' "$REL01_TEST_SENTINEL") == "$sentinel" ]]
    printf 'PASS %s\n' "$mode"
}

run_case success 0 complete 0 restored complete
run_case failure 19 prepare-root 19 restored prepare-root
run_case success-cleanup-fail 1 complete 0 failed ownership-restore
run_case failure-cleanup-fail 19 prepare-root 19 failed prepare-root
run_case no-receipt 1 offline-qualification unreported unreported offline-qualification
run_case docker-failure 125 offline-qualification unreported unreported offline-qualification

# Exercise the canonical dependency that was absent in the first Docker run.
PYTHONPATH="$repo/firmware/buildroot/board/brick" python3 - <<'PY'
import re
from brick_image_content import pvr_firmware_digest

if not re.fullmatch(r"[0-9a-f]{64}", pvr_firmware_digest()):
    raise SystemExit("expected a canonical PowerVR firmware checksum")
print("PASS canonical root verifier reads the package checksum")
PY
