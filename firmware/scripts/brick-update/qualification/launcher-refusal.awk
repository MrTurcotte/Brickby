# Run on at most 262145 bytes of a launcher log. Supply the exact expected
# version and installed application directory with -v version= and -v app=.
# An invocation succeeds only for one matching launch header and its refusal.
BEGIN {
    if (version !~ /^[[:alnum:]._-]+$/ || app !~ /^\/[[:alnum:]_.\/-]+$/)
        invalid = 1
    header = "Brickby application " version " from " app
}
{
    # Reserve one byte for the record separator, including a final partial line.
    bytes += length($0) + 1
    if (bytes > 262144) {
        invalid = 1
        exit
    }
}
/^Brickby application / {
    headers++
    matching = ($0 == header)
    next
}
matching && ($0 == "trial: readiness-lock errno=0" ||
    $0 ~ /^\[([01][0-9]|2[0-3]):[0-5][0-9]:([0-5][0-9]|60)\.[0-9][0-9][0-9] \+[0-9]+\.[0-9]s\] trial: readiness-lock errno=0$/) {
    refusal = 1
}
END {
    if (invalid || headers != 1 || !matching || !refusal)
        exit 1
    print "LAUNCHER_HEALTH_REFUSAL readiness-lock"
}
