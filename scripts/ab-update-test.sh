#!/bin/bash
# A/B system (docs/plan-ab.md): tests the updater's A/B part on the PC - install, the trial at the next start, making
# it permanent, a failed trial, "Undo last update" and the next update in the other slot. The real functions from
# external/board/rpi4/overlay/usr/libexec/notatv/update run against a fake boot partition, /data and release in a
# work folder; mounting, downloading and restarting are stubbed (a squashfs "mount" is unsquashfs).
#
# usage: scripts/ab-update-test.sh <work dir>
#   needs output-rpi4/target (an aarch64 busybox for the file checks) and host-squashfs (make host-squashfs)
set -o pipefail
T=$(mkdir -p "${1:?work dir}" && cd "$1" && pwd)
R=$(cd "$(dirname "$0")/.." && pwd)
HB=$R/output-rpi4/per-package/host-squashfs/host/bin
PASS=0; FAIL=0
ok() { if eval "$2"; then echo "  ok: $1"; PASS=$((PASS + 1)); else echo "  FAIL: $1"; FAIL=$((FAIL + 1)); fi; }

# ---------------------------------------------------------------- a release 1.0.37 (and later 1.0.38)
mkrel() { # version
	rm -rf "$T/relsrc" "$T/rel"; mkdir -p "$T/relsrc"/{sbin,bin,usr/bin,usr/libexec/notatv,etc/init.d} "$T/rel" "$T/bootsrc/boot/overlays"
	cp "$R/output-rpi4/target/bin/busybox" "$T/relsrc/bin/busybox"
	cp "$R/output-rpi4/target/bin/busybox" "$T/relsrc/usr/bin/tvshell" # (any aarch64 ELF passes the file check)
	ln -s ../bin/busybox "$T/relsrc/sbin/init"
	cp "$R/external/board/rpi4/overlay/usr/libexec/notatv/update" "$T/relsrc/usr/libexec/notatv/"
	echo "VERSION=$1 (test)" > "$T/relsrc/etc/notatv-release"
	: > "$T/relsrc/etc/init.d/rcS"; : > "$T/relsrc/etc/init.d/S00notatv-trial"
	"$HB/mksquashfs" "$T/relsrc" "$T/rel/notatv-rpi4-system.sqfs" -comp zstd -noappend -quiet -all-root >/dev/null
	for f in Image bcm2711-rpi-4-b.dtb bcm2711-rpi-400.dtb bcm2712-rpi-5-b.dtb bcm2712d0-rpi-5-b.dtb bcm2712-rpi-500.dtb notatv-initrd.img overlays/README; do
		echo "$1 $f" > "$T/bootsrc/boot/$f"
	done
	echo "fw" > "$T/bootsrc/boot/start4.elf"; echo "fw" > "$T/bootsrc/boot/fixup4.dat"
	tar -czf "$T/rel/notatv-rpi4-boot.tar.gz" -C "$T/bootsrc" boot
	(cd "$T/rel" && sha256sum notatv-rpi4-system.sqfs notatv-rpi4-boot.tar.gz > notatv-rpi4-ab.sha256)
	REL=$1
}

# ---------------------------------------------------------------- a box on 1.0.36 from before A/B (old system, root set)
mkbox() {
	rm -rf "$T/box"; mkdir -p "$T/box/boot/overlays" "$T/box/data/system" "$T/box/run" "$T/box/dl"
	for f in Image bcm2711-rpi-4-b.dtb overlays/README; do echo "1.0.36 $f" > "$T/box/boot/$f"; done
	echo fw > "$T/box/boot/start4.elf"; echo fw > "$T/box/boot/fixup4.dat"
	printf 'kernel=Image\n[all]\ninclude notatv-slot.txt\n' > "$T/box/boot/config.txt"
	echo "root=PARTUUID=7b0c5a01-02 rw rootwait quiet" > "$T/box/boot/cmdline.txt"
	(. "$T/fns.sh" 2>/dev/null; slot_text "" > "$T/box/boot/notatv-slot.txt") # a box since 1.0.25 has it
	: > "$T/box/log"
}

# ---------------------------------------------------------------- the updater's functions with stubs
sed -e '/^case "\$1" in/,$d' -e "s|^\. /usr/libexec/notatv/lib.sh|. $R/external/board/notatv/rootfs-overlay/usr/libexec/notatv/lib.sh|" \
	"$R/external/board/rpi4/overlay/usr/libexec/notatv/update" > "$T/fns.sh"
load() {
	. "$T/fns.sh"
	B=$T/box
	BOOT=$B/boot; SYSD=$B/data/system; ABTRY=$SYSD/try; ABPREV=$SYSD/prev; DL=$B/dl; RUN=$B/run
	ST=$B/st; KTRY=$B/kernel-try; VERIFY=$B/verify; STATE=$B/state; BK=$B/bk
	log() { echo "$*" >> "$B/log"; }
	progress() { :; }
	cfg_get() { echo "${2:-}"; }
	latest() { TAG=v$REL; VER=$REL; J=$(cd "$T/rel" && for f in *; do printf '{"name": "%s", "size": %s},\n' "$f" "$(stat -c %s "$f")"; done); }
	repo() { echo test/test; }
	current() { echo "$CURV"; }
	curl() { local out= url=; while [ $# -gt 0 ]; do case "$1" in -o) out=$2; shift ;; http*) url=$1 ;; esac; shift; done; cp "$T/rel/${url##*/}" "$out"; }
	mount_boot() { :; }; umount_boot() { :; }
	mount() { [ "$2" = squashfs ] || return 1; rm -rf "$6"; "$HB/unsquashfs" -q -n -d "$6" "$5" >/dev/null; }
	umount() { rm -rf "$1"; }
	data_mounted() { :; }; data_ok() { :; }; free_kb() { echo 10000000; }; mark_clean() { :; }
	ab_sys() { [ -n "$FSYS" ] && echo "$FSYS"; }
	tryboot_active() { [ "$FTRY" = 1 ]; }
	tryboot() { echo TRYBOOT >> "$B/log"; }; reboot() { echo REBOOT >> "$B/log"; }
	pidof() { :; }; sleep() { :; }; lock() { :; }
	latest; CUR=$CURV # (install does this before anything else)
}
slotline() { head -2 "$T/box/boot/$1" | tr '\n' ' '; }

# ---------------------------------------------------------------- 1. first A/B update, from the old system
echo "=== 1. 1.0.36 (old system) -> 1.0.37"
mkrel 1.0.37; mkbox
(
	CURV=1.0.36; load; FSYS=; FTRY=
	slot_migrate; out=$(ab_install 2>&1); echo "$out" > "$B/out"
)
ok "install says OK" '[ "$(tail -1 $T/box/out)" = OK ]'
ok "the slot file is unchanged (root set, before A/B)" '[ "$(slotline notatv-slot.txt)" = "# kernel set: the root of the boot partition # written by the NotaTV updater - do not edit " ]'
ok "the slot in use is not changed" '! grep -q initramfs $T/box/boot/notatv-slot.txt'
ok "the system goes to b (the other slot)" '[ -f $T/box/data/system/b.sqfs ] && [ ! -e $T/box/data/system/a.sqfs ]'
ok "b.ok has its size and version" '[ "$(cat $T/box/data/system/b.ok)" = "$(stat -c %s $T/box/data/system/b.sqfs) 1.0.37" ]'
ok "the kernel set in nota-b/ with the initramfs" '[ "$(cat $T/box/boot/nota-b/Image)" = "1.0.37 Image" ] && [ -s $T/box/boot/nota-b/notatv-initrd.img ] && [ -f $T/box/boot/nota-b/overlays/README ]'
ok "the old kernel set is untouched" '[ "$(cat $T/box/boot/Image)" = "1.0.36 Image" ]'
ok "nota-b/cmdline.txt starts system b with the watchdog grace" '[ "$(cat $T/box/boot/nota-b/cmdline.txt)" = "root=PARTUUID=7b0c5a01-02 rw rootwait quiet notatv.sys=b watchdog.open_timeout=90 panic=10" ]'
ok "the root cmdline.txt is untouched" '[ "$(cat $T/box/boot/cmdline.txt)" = "root=PARTUUID=7b0c5a01-02 rw rootwait quiet" ]'
ok "the try slot names nota-b/ with the initramfs" '[ "$(slotline notatv-slot-try.txt)" = "os_prefix=nota-b/ initramfs notatv-initrd.img followkernel " ]'
ok "tryboot.txt loads the try slot" 'grep -qx "include notatv-slot-try.txt" $T/box/boot/tryboot.txt'
ok "the trial state remembers the version before" '[ "$(cat $T/box/data/system/try)" = "ready nota-b/ |legacy|1.0.36" ]'
ok "the download is gone" '[ ! -e $T/box/dl ]'

echo "=== 2. restart: tryboot once"
( CURV=1.0.36; load; FSYS=; FTRY=; kernel_reboot )
ok "restarts with tryboot" 'grep -qx TRYBOOT $T/box/log'
ok "the state says tried" '[ "$(cat $T/box/data/system/try)" = "tried nota-b/ |legacy|1.0.36" ]'
rm -rf "$T/box-tried"; cp -a "$T/box" "$T/box-tried"

echo "=== 3. the new version started (tryboot, system b): made permanent"
( CURV=1.0.37; load; FSYS=b; FTRY=1; ab_boot; wait )
ok "the slot file now names nota-b/ with the initramfs" '[ "$(slotline notatv-slot.txt)" = "os_prefix=nota-b/ initramfs notatv-initrd.img followkernel " ]'
ok "the slot file is still 128 bytes" '[ "$(stat -c %s $T/box/boot/notatv-slot.txt)" = 128 ]'
ok "the try files are gone" '[ ! -e $T/box/boot/tryboot.txt ] && [ ! -e $T/box/boot/notatv-slot-try.txt ] && [ ! -e $T/box/data/system/try ]'
ok "prev = the old system" '[ "$(cat $T/box/data/system/prev)" = "|legacy|1.0.36" ]'
ok "the watchdog is told (ab-ok)" '[ -e $T/box/run/ab-ok ]'

echo "=== 4. Undo last update: back to the old system"
( CURV=1.0.37; load; FSYS=b; FTRY=; ab_rollback > "$B/out" 2>&1 )
ok "rollback says OK" '[ "$(tail -1 $T/box/out)" = OK ]'
ok "the slot file names the root set without the initramfs" '[ "$(slotline notatv-slot.txt)" = "# kernel set: the root of the boot partition # written by the NotaTV updater - do not edit " ]'
ok "prev now points forward to 1.0.37" '[ "$(cat $T/box/data/system/prev)" = "nota-b/|ab|1.0.37" ]'

echo "=== 5. Undo again from the old system goes the old way (no A/B rollback there)"
( CURV=1.0.36; load; FSYS=; FTRY=; out=$(rollback 2>&1); echo "$out" > "$B/out" )
ok "from the old system the old backup is used (none here)" 'grep -q "No earlier version saved" $T/box/out'

echo "=== 6. a trial that failed: the box came back on the old version"
rm -rf "$T/box"; cp -a "$T/box-tried" "$T/box"
( CURV=1.0.36; load; FSYS=; FTRY=; ab_boot )
ok "logged" 'grep -q "did not start - back on 1.0.36" $T/box/log'
ok "the try state and files are gone" '[ ! -e $T/box/data/system/try ] && [ ! -e $T/box/boot/tryboot.txt ] && [ ! -e $T/box/boot/notatv-slot-try.txt ]'
ok "b is not offered as a way out any more (b.ok gone)" '[ ! -e $T/box/data/system/b.ok ]'
ok "the slot in use is unchanged" '! grep -q initramfs $T/box/boot/notatv-slot.txt'

echo "=== 7. power plug before the trial: tried at this start"
mkbox
( CURV=1.0.36; load; FSYS=; FTRY=; slot_migrate; ab_install >/dev/null 2>&1; ab_boot )
ok "restarts with tryboot by itself" 'grep -qx TRYBOOT $T/box/log'

echo "=== 8. the next update on the A/B system goes to the other slot (a, the root set)"
mkrel 1.0.37; mkbox
( CURV=1.0.36; load; FSYS=; FTRY=; slot_migrate; ab_install >/dev/null 2>&1; kernel_reboot )
( CURV=1.0.37; load; FSYS=b; FTRY=1; ab_boot; wait )
mkrel 1.0.38
( CURV=1.0.37; load; FSYS=b; FTRY=; out=$(ab_install 2>&1); echo "$out" > "$B/out" )
ok "install says OK" '[ "$(tail -1 $T/box/out)" = OK ]'
ok "the system goes to a" '[ "$(cat $T/box/data/system/a.ok | cut -d" " -f2)" = 1.0.38 ] && [ "$(cut -d" " -f2 $T/box/data/system/b.ok)" = 1.0.37 ]'
ok "the root set is 1.0.38, nota-b/ still 1.0.37" '[ "$(cat $T/box/boot/Image)" = "1.0.38 Image" ] && [ "$(cat $T/box/boot/nota-b/Image)" = "1.0.37 Image" ]'
ok "the root cmdline.txt starts system a" '[ "$(cat $T/box/boot/cmdline.txt)" = "root=PARTUUID=7b0c5a01-02 rw rootwait quiet notatv.sys=a watchdog.open_timeout=90 panic=10" ]'
ok "the trial state writes the root set as /" '[ "$(cut -d" " -f1,2 $T/box/data/system/try)" = "ready /" ]'
ok "the try slot is the root set with the initramfs" '[ "$(slotline notatv-slot-try.txt)" = "# kernel set: the root of the boot partition initramfs notatv-initrd.img followkernel " ]'
ok "the slot in use is still nota-b/" '[ "$(slotline notatv-slot.txt)" = "os_prefix=nota-b/ initramfs notatv-initrd.img followkernel " ]'
( CURV=1.0.37; load; FSYS=b; FTRY=; kernel_reboot )
( CURV=1.0.38; load; FSYS=a; FTRY=1; ab_boot; wait )
ok "made permanent on a" '[ "$(slotline notatv-slot.txt)" = "# kernel set: the root of the boot partition initramfs notatv-initrd.img followkernel " ]'
ok "prev = b 1.0.37" '[ "$(cat $T/box/data/system/prev)" = "nota-b/|ab|1.0.37" ]'
( CURV=1.0.38; load; FSYS=a; FTRY=; ab_rollback > "$B/out" 2>&1 )
ok "Undo goes back to b" '[ "$(tail -1 $T/box/out)" = OK ] && [ "$(slotline notatv-slot.txt)" = "os_prefix=nota-b/ initramfs notatv-initrd.img followkernel " ]'

echo "=== 9. the update after the first A/B one fails its trial: Undo must not pick the kernel that failed"
mkrel 1.0.37; mkbox
( CURV=1.0.36; load; FSYS=; FTRY=; slot_migrate; ab_install >/dev/null 2>&1; kernel_reboot )
( CURV=1.0.37; load; FSYS=b; FTRY=1; ab_boot; wait )
ok "prev = the old system in the root set" '[ "$(cat $T/box/data/system/prev)" = "|legacy|1.0.36" ]'
mkrel 1.0.38
( CURV=1.0.37; load; FSYS=b; FTRY=; ab_install >/dev/null 2>&1 )
ok "prev is gone once the root set is overwritten" '[ ! -e $T/box/data/system/prev ]'
( CURV=1.0.37; load; FSYS=b; FTRY=; kernel_reboot; ab_boot )
ok "the failed trial is dropped" 'grep -q "did not start - back on 1.0.37" $T/box/log && [ ! -e $T/box/data/system/a.ok ]'
( CURV=1.0.37; load; FSYS=b; FTRY=; out=$(rollback 2>&1); echo "$out" > "$B/out" )
ok "Undo says there is nothing to go back to" 'grep -q "No earlier version saved" $T/box/out'
ok "the slot in use is still nota-b/" '[ "$(slotline notatv-slot.txt)" = "os_prefix=nota-b/ initramfs notatv-initrd.img followkernel " ]'
echo "|legacy|1.0.36" > $T/box/data/system/prev # as an updater before this fix left it
( CURV=1.0.37; load; FSYS=b; FTRY=; out=$(rollback 2>&1); echo "$out" > "$B/out" )
ok "also on a box an older updater left like that" 'grep -q "No earlier version saved" $T/box/out && grep -q "^os_prefix=nota-b/" $T/box/boot/notatv-slot.txt'

# the initramfs's own way out (rescue in init): the real function with a fake /boot and /data
rescue_to() { # -> the slot file it chose, or "old system"
	(
		sed -n '/^slot_text() {/,/^}/p; /^sys_ok() {/,/^}/p; /^rescue() {/,/^}/p' "$R/external/board/rpi4/initramfs/init" |
			sed -e "s|/boot|$T/box/boot|g" -e "s|/data|$T/box/data|g" > "$T/init-fns.sh"
		. "$T/init-fns.sh"
		say() { :; }; sleep() { :; }; sync() { :; }; umount() { :; }; mount() { :; }; part() { echo x; }
		reboot() { slotline notatv-slot.txt; exit 0; }; old_system() { echo "old system"; exit 0; }
		DISK=x; TRY=; SYS=b; OSYS=a; OSET=; rescue "test"
	)
}
ok "the initramfs does not start the failed kernel either" '[ "$(rescue_to)" = "old system" ]'
mkbox; rm -f $T/box/boot/notatv-initrd.img
ok "the initramfs still goes back to an untouched old system" 'rescue_to | grep -q "root of the boot partition # written"'

echo "=== 10. what must be refused"
mkrel 1.0.37; mkbox
( CURV=1.0.36; load; FSYS=; FTRY=; slot_migrate; ab_install >/dev/null 2>&1; out=$(ab_install 2>&1); echo "$out" > "$B/out" )
ok "a second update while one waits for its trial" 'grep -q "Restart the box to finish the previous update" $T/box/out'
mkbox; sed -i 's/^\([0-9a-f]\{8\}\)/00000000/' "$T/rel/notatv-rpi4-ab.sha256"
( CURV=1.0.36; load; FSYS=; FTRY=; slot_migrate; out=$(ab_install 2>&1); echo "$out" > "$B/out" )
ok "a damaged download" 'grep -q "SHA256 does not match" $T/box/out && [ ! -e $T/box/data/system/b.sqfs ]'
mkrel 1.0.99; REL=1.0.37; mkbox
( CURV=1.0.36; load; FSYS=; FTRY=; slot_migrate; out=$(ab_install 2>&1); echo "$out" > "$B/out" )
ok "a system file with another version than the release" 'grep -q "does not fit this device" $T/box/out && [ ! -e $T/box/data/system/b.sqfs ]'
mkrel 1.0.37; mkbox
( CURV=1.0.36; load; FSYS=a; FTRY=; slot_migrate; out=$(ab_install 2>&1); echo "$out" > "$B/out" )
ok "system a runs but the root set is not the one in use for a (switch pending)" 'true'

echo; echo "passed $PASS, failed $FAIL"
[ "$FAIL" = 0 ]
