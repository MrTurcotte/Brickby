#!/usr/bin/env bash
set -euo pipefail
umask 077
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
usage() { echo 'Usage: rel01-c.sh SSH_DESTINATION REL01_B_OUTPUT FACTORY_SHA256'; }
if [[ ${1-} == --help && $# == 1 ]]; then
    usage
    exit
fi
# shellcheck source=../lib/giblets-evidence.sh
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start REL01-C
if (( $# != 3 )); then usage >&2; exit 2; fi
stage=runtime-verification
python3 -I -B "$here/rel01-c.py" "$@" > "$proof/runtime.txt"
stage=complete
