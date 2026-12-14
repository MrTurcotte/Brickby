#!/usr/bin/env bash
set -euo pipefail
umask 077
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
usage() {
    echo 'Usage: flash-image.sh --inspect IMAGE SHA256 DEVICE'
    echo '       flash-image.sh --write IMAGE SHA256 DEVICE INSPECTION_TOKEN'
}
if [[ ${1-} == --help && $# == 1 ]]; then
    usage
    exit
fi

# shellcheck source=../lib/giblets-evidence.sh
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start FLASH-IMAGE
case "$#:${1-}" in
    4:--inspect|5:--write) ;;
    *) usage >&2; exit 2 ;;
esac
stage=flash
python3 -I -B "$here/flash-image.py" "$proof" "$@" > "$proof/flash.txt"
stage=complete
