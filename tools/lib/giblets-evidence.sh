# Source from a Bash runner after set -euo pipefail.
# Runner owns the stage variable and writes only reviewed text to $proof.
brickby_evidence_start() {
    local name=$1 base=${BRICKBY_EVIDENCE_ROOT:-$HOME/Brickby-preservation/evidence}
    umask 077
    mkdir -p -- "$base"
    proof=$(mktemp -d "$base/$name.XXXXXXXX")
    evidence_name=$name
    stage=preflight
    trap 'brickby_evidence_finish "$?"' EXIT
    printf 'Evidence: %s\n' "$proof"
}
brickby_evidence_finish() {
    local rc=$1 publish_rc=0
    trap - EXIT
    set +e
    printf '%s exit=%s stage=%s\n' "$evidence_name" "$rc" "$stage" > "$proof/RESULT.txt"
    (cd "$proof" && sha256sum -- *.txt > SHA256SUMS && sha256sum -c SHA256SUMS) || publish_rc=$?
    if (( publish_rc == 0 )); then
        "${BRICKBY_GIBLETS:-$HOME/bin/giblets}" pack "$proof" || publish_rc=$?
    fi
    if (( publish_rc != 0 )); then
        printf 'GIBLETS publication failed (%s); evidence retained at %s\n' "$publish_rc" "$proof" >&2
    fi
    if (( rc != 0 )); then exit "$rc"; fi
    exit "$publish_rc"
}
