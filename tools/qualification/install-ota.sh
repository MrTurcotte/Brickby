#!/usr/bin/env bash
set -euo pipefail
umask 077
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
usage() {
    echo 'Usage: install-ota.sh --install SSH PACKAGE PACKAGE_SHA256 REL01_B_OUTPUT FACTORY_SHA256 [BASELINE_RELEASE BASELINE_SLOT BASELINE_FLOOR [BASELINE_GENERATION]]'
    echo '       install-ota.sh {--failed-trial|--stage-only|--require-downgrade-refusal|--cancel-while-writing} SSH PACKAGE PACKAGE_SHA256 REL01_B_OUTPUT FACTORY_SHA256 BASELINE_RELEASE BASELINE_SLOT BASELINE_FLOOR BASELINE_GENERATION'
    echo '       install-ota.sh --resume-failed-trial SSH PACKAGE PACKAGE_SHA256 REL01_B_OUTPUT FACTORY_SHA256 BASELINE_RELEASE BASELINE_SLOT EXPECTED_RECOVERED_FLOOR STAGED_GENERATION BOOT_ID BASELINE_PADDED_SHA256'
    echo '       install-ota.sh --probe-transport SSH'
    echo '--install authorizes one native installation and, after verified staging, one ordinary reboot.'
    echo '--failed-trial authorizes a malformed-lock fixture and one ordinary reboot for watchdog qualification.'
    echo '--resume-failed-trial authorizes one fixture and one ordinary reboot from the specified staged boot, with no installation.'
    echo '--probe-transport uses synthetic bytes to compare SSH framing readers without installing or writing to the Brick.'
}
if [[ ${1-} == --help && $# == 1 ]]; then usage; exit; fi
case ${1-} in
    --probe-transport) [[ $# == 2 ]] || { usage >&2; exit 2; } ;;
    --resume-failed-trial) [[ $# == 12 ]] || { usage >&2; exit 2; } ;;
    --install) [[ $# == 6 || $# == 9 || $# == 10 ]] || { usage >&2; exit 2; } ;;
    --failed-trial|--stage-only|--require-downgrade-refusal|--cancel-while-writing)
        [[ $# == 10 ]] || { usage >&2; exit 2; } ;;
    *) usage >&2; exit 2 ;;
esac
source "$here/../lib/giblets-evidence.sh"
brickby_evidence_start INSTALL-OTA
stage=qualification
python3 -I -B "$here/install-ota.py" "$@" > "$proof/install.txt"
stage=complete
