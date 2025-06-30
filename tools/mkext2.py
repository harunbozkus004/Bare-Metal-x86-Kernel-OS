#!/usr/bin/env python3
"""
mkext2.py - build an ext2 (revision 1) file system image from a directory.

A from-scratch replacement for `mke2fs -d` so the OS can be built with only
clang + python3.  Produces: superblock (+ sparse backups), block group
descriptor table, block/inode bitmaps, inode tables, directories with the
"filetype" feature, and files using direct, single-, double- and
triple-indirect blocks.  Output passes `e2fsck -fn`.

Usage: mkext2.py [--size-mb N] [--block-size 1024|2048|4096] [--label L]
                 [--test-files] image.img source_dir
"""
import argparse
import math
import os
import stat
import struct
import time
import uuid

EXT2_MAGIC = 0xEF53
ROOT_INO = 2
FIRST_INO = 11
INODE_SIZE = 128
FEATURE_INCOMPAT_FILETYPE = 0x0002
FEATURE_RO_COMPAT_SPARSE_SUPER = 0x0001
FEATURE_RO_COMPAT_LARGE_FILE = 0x0002

S_IFREG, S_IFDIR, S_IFLNK = 0o100000, 0o040000, 0o120000
FT_REG, FT_DIR, FT_SYMLINK = 1, 2, 7


def pattern_bytes(n, seed):
    """Deterministic test pattern (the kernel test suite checks it)."""
    out = bytearray(n)
    for i in range(n):
        out[i] = (i ^ (i >> 8) ^ (i >> 16) ^ seed) & 0xFF
    return bytes(out)


def has_super(group):
    if group in (0, 1):
        return True
    for p in (3, 5, 7):
        g = group
        while g > 1 and g % p == 0:
            g //= p
        if g == 1:
            return True
    return False


class Image:
    def __init__(self, size_mb, block_size, label):
        self.bs = block_size
        self.blocks = size_mb * 1024 * 1024 // block_size
        self.first_data_block = 1 if block_size == 1024 else 0
        self.bpg = 8 * block_size
        self.groups = math.ceil((self.blocks - self.first_data_block) / self.bpg)
        inodes_per_block = block_size // INODE_SIZE
        # One inode per 4 KiB, rounded to whole blocks.
        want = max(64, (size_mb * 1024 * 1024 // 4096) // self.groups)
        self.ipg = min(8 * block_size, math.ceil(want / inodes_per_block) * inodes_per_block)
        self.itable_blocks = self.ipg * INODE_SIZE // block_size
        self.inodes = self.ipg * self.groups
        self.gdt_blocks = math.ceil(self.groups * 32 / block_size)
        self.label = label
        self.now = 1749373200  # fixed build timestamp: 2025-06-08 09:00:00 UTC
        self.data = bytearray(self.blocks * block_size)
        self.block_used = bytearray(self.blocks)  # 1 = in use
        self.inode_used = bytearray(self.inodes + 1)
        self.dirs_per_group = [0] * self.groups
        self.inode_tab = {}
        self.layout = []
        for g in range(self.groups):
            start = self.first_data_block + g * self.bpg
            end = min(start + self.bpg, self.blocks)
            b = start
            if has_super(g):
                for i in range(1 + self.gdt_blocks):
                    self.block_used[b + i] = 1
                b += 1 + self.gdt_blocks
            bbitmap, ibitmap, itable = b, b + 1, b + 2
            for i in range(2 + self.itable_blocks):
                self.block_used[b + i] = 1
            b += 2 + self.itable_blocks
            if b >= end:
                raise SystemExit("image too small for its metadata")
            self.layout.append((start, end, bbitmap, ibitmap, itable))
        if self.first_data_block:
            self.block_used[0] = 1
        for ino in range(1, FIRST_INO):
            self.inode_used[ino] = 1
        self.next_block_hint = 0

    # alloc
    def alloc_block(self):
        for b in range(self.next_block_hint or self.first_data_block, self.blocks):
            if not self.block_used[b]:
                self.block_used[b] = 1
                self.next_block_hint = b + 1
                return b
        raise SystemExit("image full")

    def alloc_inode(self, is_dir):
        for ino in range(FIRST_INO, self.inodes + 1):
            if not self.inode_used[ino]:
                self.inode_used[ino] = 1
                if is_dir:
                    self.dirs_per_group[(ino - 1) // self.ipg] += 1
                return ino
        raise SystemExit("out of inodes")

    def write_block(self, b, payload):
        assert len(payload) <= self.bs
        self.data[b * self.bs:b * self.bs + len(payload)] = payload

    # inodes
    def store_data(self, content):
        """Allocate blocks for content; returns (i_block list, sector count)."""
        bs, ppb = self.bs, self.bs // 4
        nblocks = math.ceil(len(content) / bs)
        data_blocks = []
        for i in range(nblocks):
            b = self.alloc_block()
            self.write_block(b, content[i * bs:(i + 1) * bs])
            data_blocks.append(b)
        meta = 0
        i_block = [0] * 15
        i_block[:min(12, nblocks)] = data_blocks[:12]
        rest = data_blocks[12:]

        def build(level, items):
            # Store `items` (block numbers) under an indirect tree of `level`.
            nonlocal meta
            b = self.alloc_block()
            meta += 1
            if level == 1:
                chunk = items[:ppb]
                self.write_block(b, struct.pack("<%dI" % len(chunk), *chunk))
                return b, items[ppb:]
            ptrs = []
            while items and len(ptrs) < ppb:
                child, items = build(level - 1, items)
                ptrs.append(child)
            self.write_block(b, struct.pack("<%dI" % len(ptrs), *ptrs))
            return b, items

        for slot, level in ((12, 1), (13, 2), (14, 3)):
            if rest:
                i_block[slot], rest = build(level, rest)
        if rest:
            raise SystemExit("file too large")
        return i_block, (nblocks + meta) * (bs // 512)

    def write_inode(self, ino, mode, size, links, i_block, sectors):
        # Layout: mode, uid, size, atime, ctime, mtime, dtime, gid, links,
        # blocks (512-byte units), flags, osd1, block[15], generation,
        # file_acl, size_high, faddr, osd2[12]  -> 128 bytes.
        self.inode_tab[ino] = struct.pack(
            "<HHIIIIIHHIII15IIIII12s",
            mode, 0, size, self.now, self.now, self.now, 0, 0, links, sectors, 0, 0,
            *i_block, 0, 0, 0, 0, b"\0" * 12)

    def dir_block_entries(self, entries):
        """Pack (ino, name, ftype) entries into directory blocks."""
        blocks, cur, used = [], [], 0
        for ino, name, ft in entries:
            nb = name.encode()
            need = (8 + len(nb) + 3) & ~3
            if used + need > self.bs:
                blocks.append(cur)
                cur, used = [], 0
            cur.append([ino, nb, ft, need])
            used += need
        blocks.append(cur)
        out = []
        for blk in blocks:
            blk[-1][3] += self.bs - sum(e[3] for e in blk)
            raw = b""
            for ino, nb, ft, rec in blk:
                raw += struct.pack("<IHBB", ino, rec, len(nb), ft) + nb
                raw += b"\0" * (rec - 8 - len(nb))
            out.append(raw)
        return b"".join(out)

    # populate
    def add_tree(self, path, ino, parent_ino):
        entries = [(ino, ".", FT_DIR), (parent_ino, "..", FT_DIR)]
        subdirs = 0
        children = []
        for name in sorted(os.listdir(path)) if path else []:
            full = os.path.join(path, name)
            st = os.lstat(full)
            if stat.S_ISDIR(st.st_mode):
                cino = self.alloc_inode(True)
                children.append((full, cino))
                entries.append((cino, name, FT_DIR))
                subdirs += 1
            elif stat.S_ISREG(st.st_mode):
                with open(full, "rb") as f:
                    content = f.read()
                entries.append((self.add_file(content, st.st_mode & 0o777 or 0o644), name, FT_REG))
        return entries, subdirs, children

    def add_file(self, content, perms=0o644):
        ino = self.alloc_inode(False)
        i_block, sectors = self.store_data(content)
        self.write_inode(ino, S_IFREG | perms, len(content), 1, i_block, sectors)
        return ino

    def make_dir(self, ino, entries, subdirs, perms=0o755):
        raw = self.dir_block_entries(entries)
        i_block, sectors = self.store_data(raw)
        self.write_inode(ino, S_IFDIR | perms, len(raw), 2 + subdirs, i_block, sectors)

    def build(self, src, test_files):
        self.inode_used[ROOT_INO] = 1
        self.dirs_per_group[0] += 1

        def populate(path, ino, parent, extra):
            entries, subdirs, children = self.add_tree(path, ino, parent)
            entries += extra
            subdirs += sum(1 for e in extra if e[2] == FT_DIR)
            for cpath, cino in children:
                populate(cpath, cino, ino, [])
            self.make_dir(ino, entries, subdirs)

        extra = []
        lf = self.alloc_inode(True)
        extra.append((lf, "lost+found", FT_DIR))
        if test_files:
            tdir = self.alloc_inode(True)
            extra.append((tdir, "test", FT_DIR))
        populate(src, ROOT_INO, ROOT_INO, extra)
        # Leave room in lost+found for fsck.
        lf_entries = self.dir_block_entries([(lf, ".", FT_DIR), (ROOT_INO, "..", FT_DIR)])
        lf_raw = lf_entries + b"".join(struct.pack("<IH", 0, self.bs) + b"\0" * (self.bs - 6)
                                       for _ in range(3))
        i_block, sectors = self.store_data(lf_raw)
        self.write_inode(lf, S_IFDIR | 0o700, len(lf_raw), 2, i_block, sectors)
        if test_files:
            files = [
                ("hello.txt", b"Hello from an ext2 file system!\n"),
                ("small.bin", pattern_bytes(5000, 1)),  # direct blocks only
                ("medium.bin", pattern_bytes(200 * 1024, 2)),  # + single indirect
                ("large.bin", pattern_bytes(1100 * 1024, 3)),  # + double indirect
            ]
            ents = [(tdir, ".", FT_DIR), (ROOT_INO, "..", FT_DIR)]
            for name, content in files:
                ents.append((self.add_file(content), name, FT_REG))
            self.make_dir(tdir, ents, 0)

    # write
    def finish(self, out):
        bs = self.bs
        for ino, raw in self.inode_tab.items():
            g, idx = (ino - 1) // self.ipg, (ino - 1) % self.ipg
            off = self.layout[g][4] * bs + idx * INODE_SIZE
            self.data[off:off + INODE_SIZE] = raw
        free_blocks_total = 0
        gdt = b""
        for g, (start, end, bbitmap, ibitmap, itable) in enumerate(self.layout):
            bm = bytearray(bs)
            free_b = 0
            for i in range(self.bpg):
                b = start + i
                if b >= end or self.block_used[b]:
                    bm[i // 8] |= 1 << (i % 8)
                else:
                    free_b += 1
            self.write_block(bbitmap, bm)
            im = bytearray(bs)
            free_i = 0
            for i in range(8 * bs):
                ino = g * self.ipg + i + 1
                if i >= self.ipg or self.inode_used[ino]:
                    im[i // 8] |= 1 << (i % 8)
                else:
                    free_i += 1
            self.write_block(ibitmap, im)
            free_blocks_total += free_b
            gdt += struct.pack("<IIIHHH14x", bbitmap, ibitmap, itable, free_b, free_i,
                               self.dirs_per_group[g])
        free_inodes_total = sum(1 for ino in range(1, self.inodes + 1) if not self.inode_used[ino])
        uid = uuid.uuid4().bytes
        for g in range(self.groups):
            if not has_super(g):
                continue
            sb = struct.pack(
                "<IIIIIIIIIIIIIHHHHHHIIIIHHIHHIII16s16s64sI",
                self.inodes, self.blocks, 0, free_blocks_total, free_inodes_total,
                self.first_data_block, {1024: 0, 2048: 1, 4096: 2}[bs],
                {1024: 0, 2048: 1, 4096: 2}[bs], self.bpg, self.bpg, self.ipg,
                self.now, self.now, 0, 0xFFFF, EXT2_MAGIC, 1, 1, 0, self.now, 0, 0, 1, 0, 0,
                FIRST_INO, INODE_SIZE, g, 0, FEATURE_INCOMPAT_FILETYPE,
                FEATURE_RO_COMPAT_SPARSE_SUPER,
                uid, self.label.encode()[:16], b"", 0)
            sb += b"\0" * (1024 - len(sb))
            first = self.layout[g][0]
            if g == 0:
                self.data[1024:2048] = sb  # always at byte offset 1024
                gdt_block = self.first_data_block + 1
            else:
                self.write_block(first, sb)
                gdt_block = first + 1
            self.data[gdt_block * bs:gdt_block * bs + len(gdt)] = gdt
        with open(out, "wb") as f:
            f.write(self.data)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size-mb", type=int, default=32)
    ap.add_argument("--block-size", type=int, default=1024, choices=[1024, 2048, 4096])
    ap.add_argument("--label", default="x86os")
    ap.add_argument("--test-files", action="store_true")
    ap.add_argument("image")
    ap.add_argument("source", nargs="?")
    a = ap.parse_args()
    img = Image(a.size_mb, a.block_size, a.label)
    img.build(a.source, a.test_files)
    img.finish(a.image)


if __name__ == "__main__":
    main()
