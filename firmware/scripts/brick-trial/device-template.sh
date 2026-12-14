#!/bin/sh
# Owner-run on the Brick test card. No action reboots automatically.
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
CARD=/mnt/SDCARD
BASE=$CARD/.ab09e4
APP=/usr/share/tortos/card/Brickby
STATE=/var/lib/state/brickby-ab/ab08-integrated
DISK=/dev/mmcblk0
A=/dev/mmcblk0p2
B=/dev/mmcblk0p3
A_SHA=@A_SHA@
B_SHA=@B_SHA@
A_VERSION=@A_VERSION@
B_VERSION=@B_VERSION@
A_PAYLOAD=@A_PAYLOAD@
B_PAYLOAD=@B_PAYLOAD@
BOOT_SHA=@BOOT_SHA@
TOOL_SHA=@TOOL_SHA@
FRONTEND_SHA=@FRONTEND_SHA@
DIATOM_SHA=@DIATOM_SHA@
B_DIATOM_SHA=@B_DIATOM@
EXPECTED_GPT='@GPT_ROWS@'

fail() { printf '%s\n' "STOP: $*" >&2; exit 1; }
hash() {
    check=$(sha256sum < "$1") || fail "cannot hash $1"
    [ "${check%% *}" = "$2" ] || fail "hash mismatch for $1"
    printf '%s  %s\n' "$2" "$1"
}
mount_is() {
    awk -v device="$1" -v point="$2" -v fs="$3" -v mode="$4" '
        $5 == point {
            seen++
            for (i=7; i<=NF && $i!="-"; i++) {}
            if ($3==device && $4=="/" && $(i+1)==fs && index(","$6",", ","mode","))
                good++
        }
        END { exit !(seen==1 && good==1) }
    ' /proc/self/mountinfo
}
device_id() { cat "/sys/class/block/mmcblk0p$1/dev"; }
verify_device() {
    [ "$(id -u)" = 0 ] && [ "$(uname -m)" = aarch64 ] &&
        [ "$(tr -d '\000' < /proc/device-tree/model)" = sun50iw10 ] ||
        fail "expected the Brick's privileged AArch64 shell"
    [ "$(cat /sys/class/block/mmcblk0/queue/logical_block_size)" = 512 ] ||
        fail "unexpected logical sector size"
    gpt=$(partx --raw --noheadings --nr 1:4 --output NR,START,SECTORS,UUID,NAME "$DISK") ||
        fail "cannot read GPT"
    [ "$gpt" = "$EXPECTED_GPT" ] || fail "GPT differs from the accepted image"
    [ "$(blkid -p -s PTUUID -o value "$DISK")" = @DISK_GUID@ ] ||
        fail "disk GUID differs"
    [ "$(partx --raw --noheadings --nr 5 --output NR,NAME "$DISK")" = "5 tortos" ] ||
        fail "expected the provisioned games partition"
    [ "$(cat /sys/class/block/mmcblk0p5/start)" = 1220608 ] ||
        fail "unexpected games partition offset"
    mount_is "$(device_id 4)" /var/lib/state ext4 rw || fail "persistent state mount differs"
    mount_is "$(device_id 5)" "$CARD" exfat rw || fail "games mount differs"
    if mount_is "$(device_id 2)" / squashfs ro; then ACTIVE=A
    elif mount_is "$(device_id 3)" / squashfs ro; then ACTIVE=B
    else fail "expected a native read-only root slot"
    fi
    printf 'boot=%s active=%s\n' "$(cat /proc/sys/kernel/random/boot_id)" "$ACTIVE"
}
tool() { "$WORK/state-tool" --state "$STATE" "$@"; }
get_state() {
    S=$(tool show) || fail "cannot read trial record"
    printf '%s\n' "$S"
}
need() { printf '%s\n' "$S" | grep -Fxq "$1" || fail "expected state $1"; }
stable() {
    [ "$ACTIVE" = "$1" ] || fail "expected active $1"
    need "known_good=$1"
    need phase=stable
    need trial=-
}
identity() {
    case "$ACTIVE" in
        A) version=$A_VERSION; payload=$A_PAYLOAD;;
        B) version=$B_VERSION; payload=$B_PAYLOAD;;
    esac
    [ "$(cat "$APP/PAYLOAD-ID")" = "$payload" ] || fail "unexpected PAYLOAD-ID"
    [ "$(cat "$APP/VERSION")" = "$version" ] || fail "unexpected application VERSION"
    printf 'application=%s path=%s\n' "$version" "$APP"
    for name in brickby.elf diatom; do
        id=$(pidof "$name") || fail "$name is not running"
        case "$id" in ''|*[!0-9]*) fail "expected one $name process";; esac
        [ "$(readlink "/proc/$id/exe")" = "$APP/$name" ] &&
            [ "/proc/$id/root" -ef / ] &&
            [ "/proc/$id/exe" -ef "$APP/$name" ] ||
            fail "$name executable does not resolve to the active root"
        case "$name" in brickby.elf) expected=$FRONTEND_SHA;; diatom) expected=$DIATOM_SHA; [ "$ACTIVE" != B ] || expected=$B_DIATOM_SHA;; esac
        hash "/proc/$id/exe" "$expected"
        printf '%s pid=%s exe=%s\n' "$name" "$id" "$APP/$name"
    done
}
# A kernel built without CONFIG_SWAP may omit /proc/swaps entirely.
# SwapTotal still has to report exactly one well-formed zero value.
require_no_swap() {
    awk '
        $1 ~ /^SwapTotal(:|$)/ {
            seen++
            if ($1 != "SwapTotal:" || NF != 3 || $2 !~ /^0$/ || $3 != "kB")
                invalid = 1
        }
        END { exit !(seen == 1 && !invalid) }
    ' "$1" || return 1
    if [ -e "$2" ] || [ -L "$2" ]; then
        awk '
            NR == 1 {
                header = (NF == 5 && $1 == "Filename" && $2 == "Type" &&
                          $3 == "Size" && $4 == "Used" && $5 == "Priority")
            }
            NR > 1 && NF { entry = 1 }
            END { exit !(header && !entry) }
        ' "$2" || return 1
    fi
}

b_unused() {
    [ -b "$B" ] && [ "$(cat /sys/class/block/mmcblk0p3/size)" = 524288 ] ||
        fail "inactive partition has unexpected type or size"
    [ -z "$(ls -A /sys/class/block/mmcblk0p3/holders)" ] || fail "p3 has holders"
    id=$(device_id 3)
    awk -v d="$id" '$3 == d { found=1 } END { exit found }' /proc/self/mountinfo ||
        fail "p3 is mounted"
    require_no_swap /proc/meminfo /proc/swaps ||
        fail "swap is active or zero swap could not be established"
}
check_both() {
    hash /dev/mmcblk0p1 "$BOOT_SHA"
    hash "$A" "$A_SHA"
    hash "$B" "$B_SHA"
}
supervisor() {
    set -- $(pidof ab08-wdt-wait) || fail "no trial supervisor"
    [ "$#" -eq 1 ] || fail "expected exactly one trial supervisor"
    SUP=$1
    [ "$(cat "/proc/$SUP/comm")" = ab08-wdt-wait ] || fail "supervisor changed"
    owner=0
    for fd in "/proc/$SUP/fd/"*; do
        case "$(readlink "$fd" || :)" in
            /dev/watchdog|'/dev/watchdog (deleted)') owner=$((owner + 1));;
        esac
    done
    [ "$owner" -eq 1 ] || fail "supervisor watchdog descriptor missing or ambiguous"
}
action=${1:-}
if [ "$action" = backup ]; then
    # Binary tar stream uses the original stdout; all diagnostics use stderr.
    exec 3>&1 1>&2
fi
verify_device
WORK=$(mktemp -d /tmp/ab09e4.XXXXXX) || fail "cannot allocate private work directory"
trap 'rm -r -- "$WORK"' EXIT
trap 'exit 1' HUP INT TERM
umask 077
cp "$BASE/state-tool" "$WORK/state-tool" || fail "copy accepted state tool first"
hash "$WORK/state-tool" "$TOOL_SHA"
chmod 700 "$WORK/state-tool"
[ "$("$WORK/state-tool" --state-format)" = BBAB2-health-v1 ] ||
    fail "state tool is incompatible with automatic confirmation"
get_state

case "$action" in
    baseline)
        stable A
        need result=none
        need notice_pending=no
        b_unused
        hash /dev/mmcblk0p1 "$BOOT_SHA"
        hash "$A" "$A_SHA"
        hash "$B" "$A_SHA"
        identity
        ;;
    backup)
        stable A
        need result=none
        identity
        front=$(pidof brickby.elf) || fail "frontend disappeared"
        diatom=$(pidof diatom) || fail "Diatom disappeared"
        case "$front:$diatom" in *[!0-9:]*) fail "unexpected process list";; esac
        resume_after_backup() {
            kill -CONT "$front" "$diatom" 2>/dev/null || :
            rm -r -- "$WORK"
        }
        trap resume_after_backup EXIT
        kill -STOP "$front" "$diatom" || fail "cannot pause settings and save writers"
        sync || fail "backup sync failed"
        cd "$CARD" || fail "cannot open data mount"
        userdata=.userdata/brick
        if [ ! -d "$userdata" ] && [ -d .userdata/tg3040 ]; then
            userdata=.userdata/tg3040
        fi
        library=.userdata/shared/.tortos/library.db
        db=$userdata/tortos.db
        [ -d Saves ] && [ -f "$db" ] && [ -f "$library" ] ||
            fail "missing saves directory or settings database"
        set -- Saves "$db" "$library"
        for path in "$db-wal" "$db-shm" "$db-journal" "$library-wal" \
                    "$library-shm" "$library-journal" "$userdata/boot.env"; do
            [ ! -f "$path" ] || set -- "$@" "$path"
        done
        tar -cf - "$@" >&3 || fail "backup stream failed"
        ;;
    install-b)
        [ "${2:-}" = WRITE-INACTIVE-P3 ] || fail "explicit write operand required"
        stable A
        need result=none
        need notice_pending=no
        b_unused
        stage=$BASE/slot-b.partition
        [ -f "$stage" ] && [ ! -L "$stage" ] &&
            [ "$(wc -c < "$stage")" -eq 268435456 ] || fail "expected full padded payload"
        hash "$stage" "$B_SHA"
        hash /dev/mmcblk0p1 "$BOOT_SHA"
        hash "$A" "$A_SHA"
        hash "$B" "$A_SHA"
        b_unused
        dd if="$stage" of="$B" bs=1048576 || fail "p3 write failed; leave A active"
        sync || fail "sync failed; leave A active"
        blockdev --flushbufs "$B" || fail "p3 flush failed; leave A active"
        check_both
        get_state
        stable A
        need result=none
        ;;
    stage-b|stage-recovery|stage-a)
        case "$action:@FAULT@" in
            stage-b:1|stage-recovery:0) fail "select the trial action matching this bundle";;
        esac
        [ "${2:-}" = STAGE-ONLY ] || fail "explicit stage operand required"
        case "$action" in
            stage-b) stable A; TARGET=B; UPDATE=AB09E4-GOOD-B;;
            stage-recovery) stable A; TARGET=B; UPDATE=AB09E4-RECOVER-B;;
            stage-a) stable B; TARGET=A; UPDATE=AB09E4-RETURN-A;;
        esac
        need result=none
        need notice_pending=no
        check_both
        case "$TARGET" in
            A) version=$A_VERSION; payload=$A_PAYLOAD; digest=$A_SHA;;
            B) version=$B_VERSION; payload=$B_PAYLOAD; digest=$B_SHA;;
        esac
        tool stage "$TARGET" "$UPDATE" "$version" "$payload" "$digest" ||
            fail "stage failed; inspect state before any reboot"
        ;;
    status) :;;
    inspect) identity;;
    inspect-recovery-trial)
        [ "$ACTIVE" = B ] || fail "recovery trial is not running Slot B"
        need phase=attempted
        need result=pending
        need known_good=A
        need trial=B
        need update_id=AB09E4-RECOVER-B
        identity
        supervisor
        printf 'unconfirmed supervisor=%s\n' "$SUP"
        ;;
    verify-stable)
        case "${2:-}" in A|B) stable "$2";; *) fail "specify A or B";; esac
        identity
        check_both
        ;;
    ack)
        [ "${2:-}" = ACKNOWLEDGE ] || fail "explicit acknowledgement operand required"
        stable "$ACTIVE"
        need notice_pending=yes
        tool ack || fail "acknowledgement failed"
        ;;
    *) fail "unknown action";;
esac
