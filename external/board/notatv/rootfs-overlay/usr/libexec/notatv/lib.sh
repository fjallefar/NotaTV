# NotaTV shared shell functions
CONF=/data/notatv/notatv.conf
RUN=/run/notatv
H=/usr/libexec/notatv

cfg_get() { # key [default]
	v=$(grep -m1 "^$1=" "$CONF" 2>/dev/null | cut -d= -f2-)
	[ -n "$v" ] && echo "$v" || echo "$2"
}

cfg_set() { # key value  (only used by scripts when tvshell is not running)
	mkdir -p /data/notatv
	# the file has logins in it: only root may read it, also when it is written here
	rm -f "$CONF.tmp"
	(umask 077; grep -v "^$1=" "$CONF" > "$CONF.tmp" 2>/dev/null)
	# no line breaks/control characters: one setting per line
	printf '%s=%s\n' "$1" "$(printf '%s' "$2" | tr '\000-\037\177' ' ')" >> "$CONF.tmp"
	mv "$CONF.tmp" "$CONF"
}

log() { echo "[$(date +%T)] $*" >> /tmp/notatv.log; }
# a planned stop (S05notatv stop via rcK, tryboot - which restarts without rcK): the next start knows it was asked
# for (bootcheck). No mark = the box stopped by itself (crash, freeze, lost power)
mark_clean() { echo "$1" > /data/notatv/.shutdown-ok 2>/dev/null; sync; }
progress() { echo "$*" > /tmp/notatv-progress; log "$*"; }
# message to the user interface: English text with %s and arguments after \037 (tvshell translates, see tr_msg)
msg() { f=$1; shift; printf '%s' "$f"; for a in "$@"; do printf '\037%s' "$a"; done; printf '\n'; }
device_name() { cfg_get device_name NotaTV; }
# which Raspberry Pi: 4 (BCM2711), 5 (BCM2712) or 0 (other) - one image runs on both
board_pi() {
	c=$(tr '\000' ' ' < /proc/device-tree/compatible 2>/dev/null)
	case "$c" in *brcm,bcm2712*) echo 5 ;; *brcm,bcm2711*) echo 4 ;; *) echo 0 ;; esac
}

# a partition on the system disk (its /sys path): the one / is on, or - with the A/B system (docs/plan-ab.md), where /
# is an overlay on a system file - the data partition the initramfs mounted (it found the disk by the disk id)
sys_part() {
	for m in / /data; do
		mm=$(mountpoint -d $m 2>/dev/null) || continue
		p=$(readlink -f "/sys/dev/block/$mm" 2>/dev/null) || continue
		[ -e "$p/partition" ] && { echo "$p"; return 0; }
	done
	return 1
}
# running the A/B system: "a" or "b" (the system file it runs from), else nothing
ab_sys() {
	[ "$(awk '$2 == "/" { print $3; exit }' /proc/mounts)" = overlay ] || return 1
	for a in $(cat /proc/cmdline); do case "$a" in notatv.sys=a|notatv.sys=b) echo "${a#*=}"; return 0 ;; esac; done
	return 1
}

# the data partition (label NOTADATA) on the same disk as the root filesystem - never one on another disk, e.g. a
# USB stick someone labelled NOTADATA (its settings and app packages would be used, as root)
data_dev() {
	p=$(sys_part) || return 1
	for q in "${p%/*}"/*/partition; do
		[ -e "$q" ] || continue
		d=/dev/$(basename "${q%/partition}")
		blkid "$d" 2>/dev/null | grep -q 'LABEL="NOTADATA"' && { echo "$d"; return 0; }
	done
	return 1
}

# the boot partition (label NOTABOOT): partition 1 on the same disk as the root filesystem (the updater has its own copy)
boot_dev() {
	p=$(sys_part) || return 1
	for q in "${p%/*}"/*/partition; do
		[ "$(cat "$q" 2>/dev/null)" = 1 ] || continue
		d=/dev/$(basename "${q%/partition}")
		blkid "$d" 2>/dev/null | grep -q 'LABEL="NOTABOOT"' && { echo "$d"; return 0; }
	done
	return 1
}
