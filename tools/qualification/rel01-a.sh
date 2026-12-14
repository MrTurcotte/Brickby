#!/usr/bin/env bash
set -euo pipefail
export PYTHONDONTWRITEBYTECODE=1
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
# shellcheck source=../lib/giblets-evidence.sh
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start REL01-A
if (( $# != 3 )); then
    echo 'Usage: rel01-a.sh ARTIFACT_DIRECTORY BUILD_COMMIT IMAGE_SHA256' >&2
    exit 2
fi
artifact=$(realpath -e -- "$1")
build_commit=$2
expected_sha=$3
[[ $build_commit =~ ^[0-9a-f]{40}$ && $expected_sha =~ ^[0-9a-f]{64}$ ]]
cd -- "$here/../.."
repo=$(pwd -P)
test -z "$(git status --porcelain)"
git merge-base --is-ancestor "$build_commit" HEAD
# Adding qualification tooling must not misattribute an earlier image.
git diff --quiet "$build_commit" HEAD -- frontend firmware emulator cores Makefile tools/build-mgba.sh tools/stage-vendor.sh tools/check-firmware-inputs.sh
printf 'Build source: %s\nVerification tooling HEAD: %s\n' "$build_commit" "$(git rev-parse HEAD)" > "$proof/source.txt"
stage=artifact
printf '%s  sdcard.img\n' "$expected_sha" | (cd "$artifact" && sha256sum -c -) > "$proof/image-verification.txt"
python3 - "$artifact" "$build_commit" "$expected_sha" > "$proof/manifest.txt" <<'PY'
import json
import pathlib
import sys
root = pathlib.Path(sys.argv[1])
revision, expected = sys.argv[2:]
m = json.loads((root / 'manifest.json').read_text())
assert m['build_succeeded'] is True
assert m['mode'] == 'development'
assert m['image']['size'] == (root / 'sdcard.img').stat().st_size
assert m['image']['sha256'] == expected
observations = m['checkout_observations']
assert isinstance(observations, dict) and observations
revisions = {k: v['revision'] for k, v in observations.items()
             if isinstance(v, dict) and 'revision' in v}
assert revisions and all(v == revision for v in revisions.values()), revisions
assert m.get('observations_changed') is False
# Select non-secret identity fields rather than dumping the whole manifest.
for key in ('schema', 'mode', 'build_succeeded', 'checkout_role',
            'observations_changed', 'image', 'buildroot_version',
            'buildroot_config', 'target_compiler'):
    if key in m:
        print(f'{key}: {json.dumps(m[key], sort_keys=True)}')
print('checkout revisions:', json.dumps(revisions, sort_keys=True))
PY
stage=release-tools
for tool in prepare-root.py produce.py assemble-factory.py; do
    printf '\n=== %s ===\n' "$tool"
    sha256sum "firmware/scripts/brick-update/$tool"
    python3 "firmware/scripts/brick-update/$tool" --help
done > "$proof/release-tools.txt" 2>&1
stage=inventory
git ls-files -- tools firmware/scripts frontend/tools frontend/mk emulator/tools > "$proof/tracked-tools.txt"
df -h "$repo" > "$proof/storage.txt"
git status --porcelain > "$proof/status.txt"
test ! -s "$proof/status.txt"
stage=complete
echo 'SUCCEES: Release qualification preflight complete.'
