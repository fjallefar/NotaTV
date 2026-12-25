#!/usr/bin/env python3
"""NotaTV: build the A/B initramfs - a gzip'ed newc cpio with our init script, BusyBox, e2fsck
and the libraries they need, all taken from the target. Needs no root and no host tools (no cpio, no readelf).

usage: mkinitrd.py <target dir> <init script> <output .img>
"""
import gzip
import io
import os
import struct
import sys

# BusyBox applets the init script uses (each a symlink to busybox)
APPLETS = """sh mount umount switch_root sleep cat echo od dd tr mkdir ls reboot grep sed printf rm mv awk sync
             head wc""".split()
BINARIES = ["bin/busybox", "sbin/e2fsck"]


def elf_deps(path):
    """(interpreter, [DT_NEEDED names]) of a 64-bit little-endian ELF file."""
    with open(path, "rb") as f:
        d = f.read()
    if d[:4] != b"\x7fELF" or d[4] != 2 or d[5] != 1:
        raise SystemExit(f"mkinitrd: {path} is not a 64-bit little-endian ELF file")
    phoff, = struct.unpack_from("<Q", d, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", d, 0x36)
    interp, dyn, loads = None, None, []
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz, _, _ = struct.unpack_from("<IIQQQQQQ", d, phoff + i * phentsize)
        if p_type == 3:
            interp = d[p_offset:p_offset + p_filesz].rstrip(b"\0").decode()
        elif p_type == 2:
            dyn = (p_offset, p_filesz)
        elif p_type == 1:
            loads.append((p_vaddr, p_offset, p_filesz))
    needed, strtab = [], None
    if dyn:
        off, size = dyn
        for j in range(0, size, 16):
            tag, val = struct.unpack_from("<qQ", d, off + j)
            if tag == 0:
                break
            if tag == 1:
                needed.append(val)
            elif tag == 5:
                strtab = val
    names = []
    if needed:
        so = next(o + strtab - v for v, o, s in loads if v <= strtab < v + s)  # address -> file offset
        for n in needed:
            e = d.index(b"\0", so + n)
            names.append(d[so + n:e].decode())
    return interp, names


def find_lib(target, name):
    for d in ("lib", "lib64", "usr/lib", "usr/lib64"):
        p = os.path.join(target, d, name)
        if os.path.lexists(p):
            return f"{d}/{name}"
    raise SystemExit(f"mkinitrd: library {name} not found in the target")


class Cpio:
    def __init__(self):
        self.out = io.BytesIO()
        self.ino = 1

    def add(self, name, mode, data=b"", rdev=(0, 0)):
        name_b = name.encode() + b"\0"
        hdr = "070701" + "".join(f"{x:08x}" for x in (
            self.ino, mode, 0, 0, 1, 0, len(data), 0, 0, rdev[0], rdev[1], len(name_b), 0))
        self.ino += 1
        self.out.write(hdr.encode() + name_b)
        self.out.write(b"\0" * (-(110 + len(name_b)) % 4))
        self.out.write(data)
        self.out.write(b"\0" * (-len(data) % 4))

    def dir(self, name):
        self.add(name, 0o040755)

    def file(self, name, data, perm=0o755):
        self.add(name, 0o100000 | perm, data)

    def link(self, name, to):
        self.add(name, 0o120777, to.encode())

    def finish(self):
        self.add("TRAILER!!!", 0)
        return self.out.getvalue()


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    target, init, out = sys.argv[1:]
    files = {}  # path in the initramfs -> source file (real file, links resolved)
    todo = list(BINARIES)
    while todo:
        rel = todo.pop()
        if rel in files:
            continue
        src = os.path.realpath(os.path.join(target, rel))
        if not src.startswith(os.path.realpath(target) + os.sep):
            raise SystemExit(f"mkinitrd: {rel} points out of the target")
        files[rel] = src
        interp, needed = elf_deps(src)
        if interp:
            todo.append(interp.lstrip("/"))
        todo += [find_lib(target, n) for n in needed]

    c = Cpio()
    dirs = {"dev", "proc", "sys", "data", "boot", "lower", "layer", "newroot", "bin", "sbin"}
    for rel in files:
        parts = rel.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            dirs.add("/".join(parts[:i]))
    for d in sorted(dirs):
        c.dir(d)
    c.add("dev/console", 0o020600, rdev=(5, 1))
    c.add("dev/kmsg", 0o020644, rdev=(1, 11))
    for rel, src in sorted(files.items()):
        with open(src, "rb") as f:
            c.file(rel, f.read())
    for a in APPLETS:
        c.link(f"bin/{a}", "busybox")
    # the loader looks in /lib64 and /usr/lib64 on 64-bit ARM: the target has them as links to lib (without them
    # nothing in the initramfs can start - the kernel panicked on the first try on a Pi 5, 1/12)
    for l in ("lib64", "usr/lib64"):
        p = os.path.join(target, l)
        if os.path.islink(p):
            c.link(l, os.readlink(p))
    with open(init, "rb") as f:
        c.file("init", f.read())
    data = c.finish()
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode="wb", mtime=0, compresslevel=9) as g:
        g.write(data)
    with open(out, "wb") as f:
        f.write(buf.getvalue())
    print(f"initramfs: {out} ({len(buf.getvalue()) // 1024} KB, {len(files)} files)")


if __name__ == "__main__":
    main()
