#!/bin/bash
# A/B system: tests the real initramfs script (external/board/rpi4/initramfs/init) in QEMU on the PC.
# The PC's own kernel and a static x86 BusyBox stand in for the Pi's; the disk is a small copy of a NotaTV card
# (disk id 7b0c5a01: 1 boot (FAT), 2 the old system, 3 data with /system/a.sqfs and b.sqfs). Each fake system only
# says what it sees (root, data, the layer) and powers off.
#
# usage: scripts/ab-test.sh <work dir> <static x86 busybox>
#   mksquashfs: $MKSQUASHFS or output-rpi4/per-package/host-squashfs/host/bin/mksquashfs (make host-squashfs)
# Needs qemu-system-x86_64 (with KVM), mtools, e2fsprogs, sfdisk, zstd, cpio.
set -euo pipefail
W=${1:?work dir}; BB=$(readlink -f "${2:?static x86 busybox}")
R=$(cd "$(dirname "$0")/.." && pwd)
INIT=$R/external/board/rpi4/initramfs/init
MKSQ=${MKSQUASHFS:-$R/output-rpi4/per-package/host-squashfs/host/bin/mksquashfs}
K=/usr/lib/modules/$(uname -r)
[ -x "$MKSQ" ] || { echo "mksquashfs missing ($MKSQ)"; exit 1; }
mkdir -p "$W"; cd "$W"
PASS=0; FAIL=0

# ---------------------------------------------------------------- initramfs: our init + modules the PC kernel lacks
rm -rf ir; mkdir -p ir/bin ir/sbin ir/lib/modules
cp "$BB" ir/bin/busybox
for a in $(ir/bin/busybox --list); do [ "$a" = busybox ] || ln -sf busybox ir/bin/$a; done
cp /usr/bin/e2fsck ir/sbin/e2fsck
ldd /usr/bin/e2fsck | grep -o '/[^ ]*' | while read -r l; do mkdir -p "ir$(dirname "$l")"; cp -L "$l" "ir$l"; done
MODS="loop squashfs overlay fat vfat nls_iso8859-1 i6300esb"
for m in $MODS; do zstd -qdc "$(find $K/kernel -name "$m.ko.zst" | head -1)" > ir/lib/modules/$m.ko; done
cat > ir/init <<EOF
#!/bin/sh
export PATH=/bin:/sbin
mount -t proc proc /proc
for m in $MODS; do insmod /lib/modules/\$m.ko 2>/dev/null; done
umount /proc
exec /init.real
EOF
chmod 755 ir/init; cp "$INIT" ir/init.real; chmod 755 ir/init.real
(cd ir && find . | cpio -o -H newc --quiet | gzip) > initrd.img

# ---------------------------------------------------------------- fake systems
mksys() { # dir name
	rm -rf "$1"; mkdir -p "$1"/{bin,sbin,etc,proc,sys,dev,data,tmp,run}
	cp "$BB" "$1/bin/busybox"
	for a in sh mount umount awk cat touch sync poweroff sleep grep echo; do ln -s busybox "$1/bin/$a"; done
	echo "VERSION=$2 (test)" > "$1/etc/notatv-release"
	cat > "$1/sbin/init" <<EOF
#!/bin/sh
export PATH=/bin
mount -t proc proc /proc
echo "RESULT system=$2 root=\$(awk '\$2 == "/" { print \$3 }' /proc/mounts) data=\$(awk '\$2 == "/data" { print \$3 }' /proc/mounts)"
[ -e /persist-test ] && echo "RESULT persisted=yes" || echo "RESULT persisted=no"
touch /persist-test 2>/dev/null
if grep -q notatv.test_hold /proc/cmdline; then echo "RESULT holding"; sleep 100; echo "RESULT survived"; fi
sync; poweroff -f
EOF
	chmod 755 "$1/sbin/init"
}
mksys sys-a a; mksys sys-b b; mksys part part
rm -f a.sqfs b.sqfs
"$MKSQ" sys-a a.sqfs -comp zstd -noappend -quiet -all-root >/dev/null
"$MKSQ" sys-b b.sqfs -comp zstd -noappend -quiet -all-root >/dev/null

slot() { # set mode -> the 128-byte slot file, as update/init write it
	{ if [ -n "$1" ]; then printf 'os_prefix=%s\n' "$1"; else printf '# kernel set: the root of the boot partition\n'; fi
	  [ "$2" = ab ] && printf 'initramfs notatv-initrd.img followkernel\n'
	  printf '# written by the NotaTV updater - do not edit\n'; } | awk '{ s = s $0 "\n" } END { printf "%s", s; for (i = length(s); i < 127; i++) printf "#"; printf "\n" }'
}

# ---------------------------------------------------------------- the disk
B0=2048; B1=133120; B2=264192 # partition starts (sectors)
# mkdisk [a=ok|missing|short|garbage] [b=...] [heal=N] [dev=1] [sig=xxxxxxxx] [slot=<set>:<mode>]
mkdisk() {
	local a=ok b=ok heal= dev= try= sig=7b0c5a01 sl=":ab" x
	for x in "$@"; do case "$x" in try=*) try=1 ;; a=*) a=${x#a=} ;; b=*) b=${x#b=} ;; heal=*) heal=${x#heal=} ;; dev=*) dev=1 ;; sig=*) sig=${x#sig=} ;; slot=*) sl=${x#slot=} ;; esac; done
	rm -rf bootd datad; mkdir -p bootd/nota-b datad/system datad/notatv
	head -c 4096 /dev/urandom > bootd/Image; cp bootd/Image bootd/nota-b/Image
	cp initrd.img bootd/notatv-initrd.img; cp initrd.img bootd/nota-b/notatv-initrd.img
	slot "${sl%%:*}" "${sl#*:}" > bootd/notatv-slot.txt
	[ -n "$heal" ] && echo "$heal" > bootd/notatv-heal
	for s in a b; do
		eval st=\$$s
		case "$st" in
		ok) cp $s.sqfs datad/system/; echo "$(stat -c %s $s.sqfs) 1.0.99" > datad/system/$s.ok ;;
		short) head -c 100000 $s.sqfs > datad/system/$s.sqfs; echo "$(stat -c %s $s.sqfs) 1.0.99" > datad/system/$s.ok ;;
		garbage) head -c "$(stat -c %s $s.sqfs)" /dev/urandom > datad/system/$s.sqfs; echo "$(stat -c %s $s.sqfs) 1.0.99" > datad/system/$s.ok ;;
		missing) ;;
		esac
	done
	[ -n "$dev" ] && echo "ssh_enabled=1" > datad/notatv/notatv.conf
	[ -n "$try" ] && echo "tried / |ab|1.0.98" > datad/system/try
	rm -f boot.vfat part.ext4 data.ext4 disk.img
	mkfs.fat -C -n NOTABOOT boot.vfat 65536 >/dev/null
	MTOOLS_SKIP_CHECK=1 mcopy -s -i boot.vfat bootd/* ::
	mkfs.ext4 -q -L notatv -d part part.ext4 64M
	mkfs.ext4 -q -L NOTADATA -d datad data.ext4 256M
	truncate -s $(( (B2 + 524288 + 2048) * 512 )) disk.img
	printf 'label: dos\nlabel-id: 0x%s\nstart=%d, size=131072, type=c\nstart=%d, size=131072, type=83\nstart=%d, size=524288, type=83\n' \
		"$sig" $B0 $B1 $B2 | sfdisk -q disk.img
	dd if=boot.vfat of=disk.img bs=512 seek=$B0 conv=notrunc status=none
	dd if=part.ext4 of=disk.img bs=512 seek=$B1 conv=notrunc status=none
	dd if=data.ext4 of=disk.img bs=512 seek=$B2 conv=notrunc status=none
}
boot_file() { MTOOLS_SKIP_CHECK=1 mtype -i disk.img@@$((B0 * 512)) "::$1" 2>/dev/null || true; }
data_file() { dd if=disk.img of=d.ext4 bs=512 skip=$B2 count=524288 status=none; debugfs -R "cat $1" d.ext4 2>/dev/null || true; }

run() { # name, extra kernel arguments
	echo "=== $1"
	timeout 150 qemu-system-x86_64 -enable-kvm -cpu host -m 512 -nographic -no-reboot -kernel $K/vmlinuz -initrd initrd.img \
		-append "console=ttyS0 panic=1 loglevel=3 root=PARTUUID=7b0c5a01-02 rw rootwait $2" \
		-drive file=disk.img,format=raw,if=virtio -device i6300esb > "out-$1.log" 2>&1 || true
	tr -d '\r' < "out-$1.log" | grep -E '^(RESULT|NotaTV:)' | sed 's/^/    /' || true
}
expect() { # name, pattern (grep -E on the log), what
	if tr -d '\r' < "out-$1.log" | grep -Eq "$2"; then echo "  ok: $3"; PASS=$((PASS + 1)); else echo "  FAIL: $3"; FAIL=$((FAIL + 1)); fi
}
expect_eq() { # got, want, what
	if [ "$1" = "$2" ]; then echo "  ok: $3"; PASS=$((PASS + 1)); else echo "  FAIL: $3 (got '$1', want '$2')"; FAIL=$((FAIL + 1)); fi
}

# ---------------------------------------------------------------- the cases
mkdisk
run a-normal "notatv.sys=a"
expect a-normal 'RESULT system=a root=overlay data=ext4' "system a starts with an overlay root and /data"
expect_eq "$(data_file /system/booted)" a "the initramfs notes the system it started"

mkdisk
run b-normal "notatv.sys=b"
expect b-normal 'RESULT system=b root=overlay data=ext4' "system b starts from the set in nota-b/"

mkdisk a=missing
run a-missing "notatv.sys=a"
expect a-missing 'switching to the other version \(ab\)' "a missing: switches to the other version"
expect_eq "$(boot_file notatv-slot.txt | head -2 | tr '\n' ' ')" "os_prefix=nota-b/ initramfs notatv-initrd.img followkernel " "a missing: the slot file now names nota-b/ with the initramfs"
expect_eq "$(boot_file notatv-heal | tr -d '\r\n')" 1 "a missing: the switch is counted"
run a-missing-next "notatv.sys=b" # what the firmware loads after the restart
expect a-missing-next 'RESULT system=b' "a missing: the restart starts b"

mkdisk a=garbage
run a-garbage "notatv.sys=a"
expect a-garbage 'could not be opened' "a not squashfs: noticed"
expect a-garbage 'switching to the other version' "a not squashfs: switches to b"

mkdisk a=short
run a-short "notatv.sys=a"
expect a-short 'missing or incomplete' "a cut short (size differs from a.ok): noticed"

mkdisk a=missing
run a-try "notatv.sys=a notatv.test_tryboot=1"
expect a-try 'did not start - going back' "tryboot start with a broken system: restarts without switching"
expect_eq "$(boot_file notatv-slot.txt | head -1)" "# kernel set: the root of the boot partition" "tryboot: the slot file is not touched"
expect_eq "$(boot_file notatv-heal)" "" "tryboot: no switch counted"

mkdisk a=missing b=missing
run both-missing "notatv.sys=a"
expect both-missing 'switching to the other version \(legacy\)' "a and b missing: switches to the other set before A/B"
expect_eq "$(boot_file notatv-slot.txt | head -2 | tr '\n' ' ')" "os_prefix=nota-b/ # written by the NotaTV updater - do not edit " "a and b missing: the other set without the initramfs"

mkdisk a=missing heal=2
run heal-limit "notatv.sys=a"
expect heal-limit 'starting the old system' "two switches already: the old system partition"
expect heal-limit 'RESULT system=part root=ext4' "the old system starts from partition 2"

mkdisk sig=12345678
run wrong-disk "notatv.sys=a"
expect wrong-disk 'system disk was not found' "a disk with another id is never used"

mkdisk dev=1
run dev-1 "notatv.sys=a"
expect dev-1 'RESULT persisted=no' "developer mode, 1st start: nothing yet"
run dev-2 "notatv.sys=a"
expect dev-2 'RESULT persisted=yes' "developer mode: files written to / stay (layer on /data)"
mkdisk
run ram-1 "notatv.sys=a"
run ram-2 "notatv.sys=a"
expect ram-2 'RESULT persisted=no' "normal mode: files written to / are gone after a restart"

mkdisk
run no-sys ""
expect no-sys 'no system named' "no notatv.sys: noticed"

mkdisk
run oc-try "notatv.sys=a notatv.test_tryboot=1 notatv.test_hold watchdog.open_timeout=15"
expect oc-try 'RESULT survived' "tryboot without an update waiting (overclock test): no watchdog"

mkdisk try=1
run watchdog "notatv.sys=a notatv.test_tryboot=1 notatv.test_hold watchdog.open_timeout=15"
expect watchdog 'RESULT holding' "tryboot: the new system starts"
if tr -d '\r' < out-watchdog.log | grep -q 'RESULT survived'; then echo "  FAIL: tryboot: a system that never takes over the watchdog is restarted"; FAIL=$((FAIL + 1))
else echo "  ok: tryboot: a system that never takes over the watchdog is restarted"; PASS=$((PASS + 1)); fi

echo; echo "passed $PASS, failed $FAIL"
[ "$FAIL" = 0 ]
