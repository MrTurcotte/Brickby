#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
app=/usr/share/tortos/card/Brickby
version=2.2.0-ab11-ux06-refusal01
header="Brickby application $version from $app"
stamp='[12:34:56.789 +2.3s]'
refusal='trial: readiness-lock errno=0'

run_parser() {
    awk -v version="$version" -v app="$app" -f "$here/launcher-refusal.awk"
}

accept() {
    local name=$1 output
    shift
    output=$(printf '%s\n' "$@" | run_parser)
    [[ $output == 'LAUNCHER_HEALTH_REFUSAL readiness-lock' ]]
    printf 'PASS %s\n' "$name"
}

reject() {
    local name=$1 output status=0
    shift
    output=$(printf '%s\n' "$@" | run_parser) || status=$?
    [[ $status == 1 && -z $output ]]
    printf 'PASS %s\n' "$name"
}

accept bare "$header" "$refusal"
accept timestamped "$header" "$stamp $refusal"
accept leap-second "$header" "[23:59:60.000 +123.0s] $refusal"
reject empty ''
reject missing-header "$refusal"
reject header-only "$header"
reject refusal-before-header "$stamp $refusal" "$header"
reject wrong-version "Brickby application 2.2.0-ab11-other from $app" "$refusal"
reject wrong-app "Brickby application $version from /tmp/Brickby" "$refusal"
reject duplicate-header "$header" "$stamp $refusal" "$header"
reject other-header "$header" "$refusal" "Brickby application other from $app"
reject invalid-timestamp "$header" "[24:34:56.789 +2.3s] $refusal"
reject timestamp-missing-decimal "$header" "[12:34:56.789 +2s] $refusal"
reject wrong-errno "$header" "$stamp trial: readiness-lock errno=5"
reject trailing-data "$header" "$stamp $refusal extra"
reject leading-data "$header" "other $stamp $refusal"

status=0
output=$(
    { printf '%s\n' "$header" "$refusal"; printf '%262145s\n' ''; } | run_parser
) || status=$?
[[ $status == 1 && -z $output ]]
printf '%s\n' 'PASS oversized input with otherwise valid match'
