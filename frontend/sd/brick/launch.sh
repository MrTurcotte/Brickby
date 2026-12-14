#!/bin/sh
# TortOS on the TrimUI Brick. plastron's init starts this once the card's
# games partition is mounted at /mnt/SDCARD, as on the GKD Pixel 2.
#
# The Pixel's launch.sh, plus what the Brick has and the Pixel doesn't: Wi-Fi
# and Bluetooth, started through the native services when left on.
# Everything that worked around TrimUI's firmware (its input daemon, LEDs,
# boot logo and splash, procd's services) went with it: the system is
# plastron, ours from the kernel up.

TORTOS_DIR=/mnt/SDCARD/Brickby
SDCARD=/mnt/SDCARD

export BIOS_PATH=$SDCARD/Bios
export ROMS_PATH=$SDCARD/Roms
export SAVES_PATH=$SDCARD/Saves
export CORES_PATH=$TORTOS_DIR/cores
export USERDATA_PATH=$SDCARD/.userdata/brick
export SHARED_USERDATA_PATH=$SDCARD/.userdata/shared
export LOGS_PATH=$USERDATA_PATH/logs
export HOME=$USERDATA_PATH
export TORTOS_DIATOM_SOCKET=/tmp/diatom.sock
export SDL_VIDEODRIVER=pvrfb SDL_RENDER_DRIVER=opengles2
# .asoundrc named as a top-level ALSA config file, and not only reached through
# alsa.conf's @hooks load: alsa-lib re-reads its config at the next open when a
# file in this list changes, and never checks files a hook loaded. So a headset
# paired after Diatom or Muse started, whose PCM bt_write_asoundrc has just
# added, was `Unknown PCM` to both until they restarted (measured 2026-09-25).
export ALSA_CONFIG_PATH=/usr/share/alsa/alsa.conf:$HOME/.asoundrc

# The system's own tool, which lights the panel: TortOS turns it off on its
# way out (a power-off, Auto Off), and the next pass needs it back on
BACKLIGHT=/usr/lib/brick/backlight

# Everything up to the launcher is on the boot's critical path, so it is done
# with the shell's own built-ins wherever one will do: every helper program is
# a process start, and on the Pixel they added up to 93 ms before the launcher
# started (measured 2026-10-01). The radios go in the background.

# The settings folder was named after TrimUI's model for the Brick, tg3040,
# until 2026-10-21. A card that still has it and not the new one has it renamed
# once, which on the same card costs nothing. With both there, neither is
# touched: merging two sets of settings is not a guess to make at boot.
OLD_USERDATA=$SDCARD/.userdata/tg3040
[ -d "$OLD_USERDATA" ] && [ ! -e "$USERDATA_PATH" ] &&
	mv "$OLD_USERDATA" "$USERDATA_PATH"

# Only on a fresh card are any of these missing
for d in "$BIOS_PATH" "$ROMS_PATH" "$SAVES_PATH" "$USERDATA_PATH" "$LOGS_PATH" \
         "$SHARED_USERDATA_PATH"; do
	[ -d "$d" ] || mkdir -p "$d"
done

# One log per boot, carrying the launcher and everything it starts. Ten boots
# kept: this one and tortos.log.1 to .9, newest first. One wasn't enough: a
# player's report can come several reboots after the fault. Only the last
# boot's log is moved out of the way here; the older ones shift along in the
# background, where nothing waits on them (in line, the renames took 260 ms of
# the boot on TrimUI's firmware, measured 2026-10-02).
LOG=$LOGS_PATH/brickby.log
[ -f "$LOG" ] && mv -f "$LOG" "$LOG.prev"
: > "$LOG"
(
	i=9
	while [ $i -gt 1 ]; do
		[ -f "$LOG.$((i - 1))" ] && mv -f "$LOG.$((i - 1))" "$LOG.$i"
		i=$((i - 1))
	done
	[ -f "$LOG.prev" ] && mv -f "$LOG.prev" "$LOG.1"
) &
[ -d "$OLD_USERDATA" ] &&
	echo "launch: $OLD_USERDATA left as it is: $USERDATA_PATH is there too" >> "$LOG"

# The settings this script needs before TortOS runs, which TortOS writes out
# for it (there is no sqlite3 here to read its database). Sourced rather than
# parsed: parsing costs a fork per value. The defaults are for a fresh card's
# first boot, before TortOS has ever run.
WIFI=0
BLUETOOTH=0
BOOT_ENV=$USERDATA_PATH/boot.env
[ -f "$BOOT_ENV" ] && . "$BOOT_ENV"

# Wi-Fi at boot, when it was left on. The supplicant rejoins a saved network
# by itself, but nothing asks for an address: so once it has joined, the DHCP
# client, started exactly as src/wifi.c starts it (the same PID file, no -q,
# so it stays and renews the lease), and TortOS finds it running rather than
# starting a second. /etc/init.d/wpa_supplicant stops it with the radio.
WPA_SOCK=/var/run/wpa_supplicant
DHCP_PID=/var/run/udhcpc.wlan0.pid
wifi_on() {
	/etc/init.d/wpa_supplicant start > /dev/null 2>&1 || {
		echo "wifi: the radio did not come up" >> "$LOG"
		return 1
	}
	i=0
	while [ $i -lt 25 ]; do
		if wpa_cli -p $WPA_SOCK -i wlan0 status 2> /dev/null |
		   grep -q '^wpa_state=COMPLETED'; then
			p=$(cat $DHCP_PID 2> /dev/null)
			[ -n "$p" ] && [ -d "/proc/$p" ] && return 0
			udhcpc -i wlan0 -S -t 5 -T 7 -b -p $DHCP_PID > /dev/null 2>&1
			return 0
		fi
		sleep 1
		i=$((i + 1))
	done
	echo "wifi: no saved network joined after ${i}s" >> "$LOG"
}

# The native service owns the Bluetooth stack and route publisher. A
# delayed boot request leaves newer explicit requests in control.
bt_on() {
	/etc/init.d/bluetooth boot-start "$USERDATA_PATH" > /dev/null 2>&1 ||
		echo "bt: Bluetooth did not come up" >> "$LOG"
}

# The headsets' ALSA config, bt_pcm_name and bt_write_asoundrc, in a file of
# its own so TortOS runs the same code after a pair or a forget. Tested first:
# `.` on a missing file ends a non-interactive shell, and this one ending
# would leave no TortOS. Without it the boot goes on, with game sound on the
# speaker.
[ -f "$TORTOS_DIR/bt-alsa.sh" ] && . "$TORTOS_DIR/bt-alsa.sh"

# The radios once TortOS has drawn its first frame, which is when plastron's
# splash ends: loading Wi-Fi's driver and firmware beside TortOS's startup
# made the shelf about 0.15 s later (measured 2026-10-18, three cold boots
# each way). They come up a second or so later for it, still long before
# anyone could open a menu. Bounded: a splash that never ends (no TortOS
# drawing) holds them 20 s at most.
radios_after_splash() {
	i=0
	while [ $i -lt 200 ] && pidof splash > /dev/null; do
		sleep 0.1
		i=$((i + 1))
	done
	[ "$WIFI" = 1 ] && wifi_on &
	[ "$BLUETOOTH" = 1 ] && bt_on &
}
{ [ "$WIFI" = 1 ] || [ "$BLUETOOTH" = 1 ]; } && radios_after_splash &
# Tell the frontend whether this launcher actually queued a Bluetooth boot
# start. The database can hold a newer preference than the boot.env cache.
export BRICKBY_BT_BOOT_PENDING=$BLUETOOTH

# Running already? By the pid file and /proc, rather than pidof's walk of
# every process. A pid reused after a crash is caught by the name.
diatom_running() {
	local pid comm
	[ -f /tmp/diatom.pid ] && read pid < /tmp/diatom.pid || return 1
	[ -r "/proc/$pid/comm" ] && read comm < "/proc/$pid/comm" || return 1
	[ "$comm" = diatom ]
}

start_resident() {
	diatom_running && return
	[ -e "$TORTOS_DIATOM_SOCKET" ] && rm -f "$TORTOS_DIATOM_SOCKET"
	"$TORTOS_DIR/diatom" --socket "$TORTOS_DIATOM_SOCKET" \
		--cores "$CORES_PATH" \
		--save "$SAVES_PATH" --system "$BIOS_PATH" >> "$LOG" 2>&1 &
	echo $! > /tmp/diatom.pid
}

# Whole seconds since boot into NOW, for telling a crash loop from a normal
# exit. A variable rather than $(...), which would fork a subshell for it.
now_s() {
	local up rest
	read up rest < /proc/uptime
	NOW=${up%%.*}
}

cd "$TORTOS_DIR" || {
    printf '%s\n' "brickby: cannot change working directory to $TORTOS_DIR" >> "$LOG"
    printf '%s\n' "brickby: cannot change working directory to $TORTOS_DIR" > /dev/kmsg
    exit 1
}

# BEFORE start_resident, and that order is the whole point: alsa-lib caches
# its config at the first PCM open, so a definition written afterwards is
# invisible to that process for as long as it lives. Only when bt-alsa.sh
# was there to source.
command -v bt_write_asoundrc > /dev/null && bt_write_asoundrc
start_resident
[ -e /tmp/tortos_poweroff ] && rm -f /tmp/tortos_poweroff

# The launcher, restarted if it exits on its own; five fast failures in a row
# and the device powers off rather than looping on a broken build.
FAILS=0
while : ; do
	[ -x $BACKLIGHT ] && $BACKLIGHT on
	now_s; START=$NOW
	./brickby.elf >> "$LOG" 2>&1
	[ -f /tmp/tortos_poweroff ] && break
	now_s; END=$NOW
	if [ $((END - START)) -lt 5 ]; then
		FAILS=$((FAILS + 1))
		[ $FAILS -ge 5 ] && break
	else
		FAILS=0
	fi
	sleep 1
	# Bring the emulator back if it died, before the launcher restarts. Here
	# and not at the top of the loop: the first pass would ask the instant
	# after the start above, while the new process is still a copy of this
	# shell, and start a second Diatom. Measured 2026-10-01, two of them.
	start_resident
done
sync
# ChaOS: an update installs at the next boot (src/update.h): boot again rather
# than power off
if [ -f /tmp/chaos_reboot ]; then reboot; else poweroff; fi
