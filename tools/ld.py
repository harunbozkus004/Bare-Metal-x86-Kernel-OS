#!/usr/bin/env python3
"""
ld.py - a small static linker for 32-bit x86 ELF relocatable objects.

macOS ships clang (which can emit i386 ELF objects) but no ELF linker, so the
build uses this instead of GNU ld / lld.  It supports exactly what the kernel
and the user programs need:

  * .text / .rodata / .data / .bss style sections (plus .init_array),
  * COMDAT groups (C++ inline functions and templates), weak symbols,
  * R_386_32 / R_386_PC32 / R_386_PLT32 / 16- and 8-bit relocations,
  * separate virtual and physical load addresses (higher-half kernels),
  * an optional embedded, demangled function symbol table (".ksyms") so the
    kernel can print symbolic backtraces,
  * an output symbol table + section headers so objdump/nm work on the result.

Usage:
  ld.py -o out.elf --base 0xC0100000 --phys-offset 0xC0000000 \
        --entry _start [--ksyms] [--map out.map] a.o b.o ...
"""
import argparse
import struct
import subprocess
import sys

SHT_NULL, SHT_PROGBITS, SHT_SYMTAB, SHT_STRTAB, SHT_RELA = 0, 1, 2, 3, 4
SHT_NOBITS, SHT_REL, SHT_INIT_ARRAY, SHT_GROUP = 8, 9, 14, 17
SHF_WRITE, SHF_ALLOC, SHF_EXECINSTR = 1, 2, 4
SHN_UNDEF, SHN_ABS, SHN_COMMON = 0, 0xFFF1, 0xFFF2
STB_LOCAL, STB_GLOBAL, STB_WEAK = 0, 1, 2
STT_NOTYPE, STT_OBJECT, STT_FUNC, STT_SECTION, STT_FILE = 0, 1, 2, 3, 4
GRP_COMDAT = 1
PAGE = 0x1000

R_386_NONE, R_386_32, R_386_PC32, R_386_PLT32 = 0, 1, 2, 4
R_386_16, R_386_PC16, R_386_8, R_386_PC8 = 20, 21, 22, 23

# Output section classes, in layout order.
CLASSES = ["text", "rodata", "data", "bss"]


def die(msg):
    sys.stderr.write("ld.py: error: " + msg + "\n")
    sys.exit(1)


def align(v, a):
    return (v + a - 1) & ~(a - 1) if a > 1 else v


class Section:
    def __init__(self, obj, index, name, sh):
        self.obj = obj
        self.index = index
        self.name = name
        (self.sh_name, self.type, self.flags, _addr, self.offset, self.size,
         self.link, self.info, self.addralign, self.entsize) = sh
        self.data = None
        self.discarded = False
        self.addr = None  # final virtual address
        self.out = None  # output class
        self.order = 0  # sort key inside class


class Symbol:
    __slots__ = ("name", "value", "size", "bind", "type", "shndx", "obj")

    def __init__(self, obj, name, value, size, info, shndx):
        self.obj = obj
        self.name = name
        self.value = value
        self.size = size
        self.bind = info >> 4
        self.type = info & 0xF
        self.shndx = shndx


class Object:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.raw = f.read()
        raw = self.raw
        if raw[:4] != b"\x7fELF" or raw[4] != 1 or raw[5] != 1:
            die(f"{path}: not a 32-bit little-endian ELF file")
        (e_type, e_machine, _v, _entry, _phoff, shoff, _flags, _ehsize, _phentsize,
         _phnum, shentsize, shnum, shstrndx) = struct.unpack_from("<HHIIIIIHHHHHH", raw, 16)
        if e_type != 1 or e_machine != 3:
            die(f"{path}: not an i386 relocatable object")
        hdrs = [struct.unpack_from("<IIIIIIIIII", raw, shoff + i * shentsize) for i in range(shnum)]
        strtab = hdrs[shstrndx]
        self.sections = []
        for i, sh in enumerate(hdrs):
            name = self._cstr(strtab[4] + sh[0])
            s = Section(self, i, name, sh)
            if s.type != SHT_NOBITS:
                s.data = bytearray(raw[s.offset:s.offset + s.size])
            self.sections.append(s)
        self.symbols = []
        for s in self.sections:
            if s.type == SHT_SYMTAB:
                strsec = self.sections[s.link]
                for j in range(s.size // 16):
                    nm, val, size, info, _other, shndx = struct.unpack_from("<IIIBBH", s.data, j * 16)
                    name = self._cstr(strsec.offset + nm)
                    self.symbols.append(Symbol(self, name, val, size, info, shndx))

    def _cstr(self, off):
        end = self.raw.index(b"\0", off)
        return self.raw[off:end].decode()


def classify(sec):
    n = sec.name
    if not (sec.flags & SHF_ALLOC):
        return None
    if n.startswith((".eh_frame", ".note", ".comment", ".llvm")):
        return None
    if n == ".multiboot":
        return ("text", 0)
    if sec.type == SHT_INIT_ARRAY or n.startswith(".init_array"):
        return ("rodata", 2)
    if sec.type == SHT_NOBITS:
        return ("bss", 1)
    if sec.flags & SHF_EXECINSTR:
        return ("text", 1)
    if sec.flags & SHF_WRITE:
        return ("data", 1)
    return ("rodata", 1)


def link(args):
    objs = [Object(p) for p in args.inputs]

    # COMDAT group deduplication
    seen_groups = set()
    for o in objs:
        for s in o.sections:
            if s.type != SHT_GROUP:
                continue
            words = struct.unpack_from("<%dI" % (s.size // 4), s.data)
            sig = o.symbols[s.info].name
            if words[0] & GRP_COMDAT:
                if sig in seen_groups:
                    for idx in words[1:]:
                        o.sections[idx].discarded = True
                else:
                    seen_groups.add(sig)

    # choose sections
    chosen = {c: [] for c in CLASSES}
    for o in objs:
        for s in o.sections:
            if s.discarded:
                continue
            cls = classify(s)
            if cls is None:
                s.discarded = True
                continue
            s.out, s.order = cls
            chosen[s.out].append(s)
    for c in CLASSES:
        chosen[c].sort(key=lambda s: s.order)  # stable: keeps input order

    # global symbol resolution
    globs = {}
    for o in objs:
        for sym in o.symbols:
            if sym.bind == STB_LOCAL or sym.shndx == SHN_UNDEF:
                continue
            if sym.shndx == SHN_COMMON:
                die(f"{o.path}: common symbol {sym.name} (compile with -fno-common)")
            if sym.shndx != SHN_ABS and o.sections[sym.shndx].discarded:
                continue
            prev = globs.get(sym.name)
            if prev is None or (prev.bind == STB_WEAK and sym.bind == STB_GLOBAL):
                globs[sym.name] = sym
            elif prev.bind == STB_GLOBAL and sym.bind == STB_GLOBAL:
                die(f"duplicate symbol {sym.name} in {prev.obj.path} and {o.path}")

    # layout
    addr = args.base
    bounds = {}
    for c in CLASSES:
        addr = align(addr, PAGE)
        start = addr
        for s in chosen[c]:
            if c == "rodata" and s.order == 2 and "init_array_start" not in bounds:
                addr = align(addr, 4)
                bounds["init_array_start"] = addr
            if c == "rodata" and s.order != 2 and "init_array_start" in bounds \
                    and "init_array_end" not in bounds:
                bounds["init_array_end"] = addr
            addr = align(addr, max(1, s.addralign))
            s.addr = addr
            addr += s.size
        if c == "rodata":
            bounds.setdefault("init_array_start", addr)
            bounds.setdefault("init_array_end", addr)
        bounds[c] = (start, addr)
    image_end = align(addr, PAGE)

    special = {
        "__kernel_start": args.base, "__image_start": args.base,
        "__text_start": bounds["text"][0], "__text_end": bounds["text"][1],
        "__rodata_start": bounds["rodata"][0], "__rodata_end": bounds["rodata"][1],
        "__data_start": bounds["data"][0], "__data_end": bounds["data"][1],
        "__bss_start": bounds["bss"][0], "__bss_end": bounds["bss"][1],
        "__init_array_start": bounds["init_array_start"],
        "__init_array_end": bounds["init_array_end"],
    }

    # function symbol table to embed (.ksyms)
    funcs = []
    for o in objs:
        for sym in o.symbols:
            if sym.type != STT_FUNC or sym.shndx in (SHN_UNDEF, SHN_ABS, SHN_COMMON):
                continue
            sec = o.sections[sym.shndx]
            if sec.discarded or sec.addr is None:
                continue
            if sym.bind != STB_LOCAL and globs.get(sym.name) is not sym:
                continue
            funcs.append((sec.addr + sym.value, sym.size, sym.name))
    funcs.sort()
    ksyms = b""
    ksyms_start = image_end
    if args.ksyms:
        names = demangle([f[2] for f in funcs])
        strtab = bytearray()
        entries = bytearray()
        for (a, sz, _), nm in zip(funcs, names):
            entries += struct.pack("<III", a, sz, len(strtab))
            strtab += nm.encode()[:120] + b"\0"
        ksyms = b"KSYM" + struct.pack("<I", len(funcs)) + bytes(entries) + bytes(strtab)
        image_end = align(ksyms_start + len(ksyms), PAGE)
    special["__ksyms_start"] = ksyms_start
    special["__ksyms_end"] = ksyms_start + len(ksyms)
    special["__kernel_end"] = image_end
    special["__image_end"] = image_end
    special["_end"] = image_end

    def sym_addr(o, sym):
        if sym.bind == STB_LOCAL and sym.shndx != SHN_UNDEF:
            if sym.shndx == SHN_ABS:
                return sym.value
            sec = o.sections[sym.shndx]
            if sec.discarded:
                return None
            return sec.addr + sym.value
        g = globs.get(sym.name)
        if g is not None:
            if g.shndx == SHN_ABS:
                return g.value
            return g.obj.sections[g.shndx].addr + g.value
        if sym.name in special:
            return special[sym.name]
        if sym.bind == STB_WEAK:
            return 0
        return None

    # relocation
    undefined = {}
    for o in objs:
        for rs in o.sections:
            if rs.type == SHT_RELA:
                die(f"{o.path}: RELA relocations are not supported")
            if rs.type != SHT_REL:
                continue
            target = o.sections[rs.info]
            if target.discarded or target.addr is None:
                continue
            for j in range(rs.size // 8):
                off, info = struct.unpack_from("<II", rs.data, j * 8)
                rtype, si = info & 0xFF, info >> 8
                if rtype == R_386_NONE:
                    continue
                sym = o.symbols[si]
                S = sym_addr(o, sym)
                if S is None:
                    undefined.setdefault(sym.name, set()).add(o.path)
                    continue
                P = target.addr + off
                d = target.data
                if rtype == R_386_32:
                    A = struct.unpack_from("<I", d, off)[0]
                    struct.pack_into("<I", d, off, (S + A) & 0xFFFFFFFF)
                elif rtype in (R_386_PC32, R_386_PLT32):
                    A = struct.unpack_from("<i", d, off)[0]
                    struct.pack_into("<I", d, off, (S + A - P) & 0xFFFFFFFF)
                elif rtype == R_386_16:
                    A = struct.unpack_from("<H", d, off)[0]
                    struct.pack_into("<H", d, off, (S + A) & 0xFFFF)
                elif rtype == R_386_PC16:
                    A = struct.unpack_from("<h", d, off)[0]
                    struct.pack_into("<H", d, off, (S + A - P) & 0xFFFF)
                elif rtype == R_386_8:
                    struct.pack_into("<B", d, off, (S + d[off]) & 0xFF)
                elif rtype == R_386_PC8:
                    A = struct.unpack_from("<b", d, off)[0]
                    struct.pack_into("<B", d, off, (S + A - P) & 0xFF)
                else:
                    die(f"{o.path}: unsupported relocation type {rtype} in {target.name}")
    if undefined:
        for n, where in sorted(undefined.items()):
            sys.stderr.write(f"ld.py: undefined symbol: {n} (referenced from {', '.join(sorted(where))})\n")
        sys.exit(1)

    entry_sym = globs.get(args.entry)
    if entry_sym is None:
        die(f"entry symbol {args.entry} not defined")
    entry = entry_sym.obj.sections[entry_sym.shndx].addr + entry_sym.value

    # build segment images
    def image(c):
        start, end = bounds[c]
        buf = bytearray(end - start)
        for s in chosen[c]:
            if s.data is not None:
                buf[s.addr - start:s.addr - start + s.size] = s.data
        return buf

    segs = []  # (vaddr, filedata, memsz, flags)
    for c, flags in (("text", 5), ("rodata", 4), ("data", 6)):
        start, end = bounds[c]
        if end > start:
            data = image(c)
            memsz = len(data)
            if c == "data":
                bstart, bend = bounds["bss"]
                if bend > bstart:
                    memsz = bend - start
            segs.append((start, bytes(data), memsz, flags))
    if not any(s[0] == bounds["data"][0] for s in segs) and bounds["bss"][1] > bounds["bss"][0]:
        segs.append((bounds["bss"][0], b"", bounds["bss"][1] - bounds["bss"][0], 6))
    if ksyms:
        segs.append((ksyms_start, ksyms, len(ksyms), 4))

    write_elf(args, segs, entry - args.phys_offset if args.phys_entry else entry,
              bounds, objs, globs, special, chosen, ksyms_start, len(ksyms))

    if args.map:
        with open(args.map, "w") as m:
            for c in CLASSES:
                m.write(f"{c:8s} {bounds[c][0]:08x}-{bounds[c][1]:08x}\n")
            for a, sz, n in sorted(zip([f[0] for f in funcs], [f[1] for f in funcs],
                                       demangle([f[2] for f in funcs]))):
                m.write(f"{a:08x} {sz:6d} {n}\n")


_demangle_cache = {}


def demangle(names):
    todo = [n for n in names if n not in _demangle_cache]
    if todo:
        try:
            out = subprocess.run(["c++filt"], input="\n".join(todo) + "\n",
                                 capture_output=True, text=True, check=True).stdout.split("\n")
            for a, b in zip(todo, out):
                _demangle_cache[a] = b
        except (OSError, subprocess.CalledProcessError):
            for a in todo:
                _demangle_cache[a] = a
    return [_demangle_cache[n] for n in names]


def write_elf(args, segs, entry, bounds, objs, globs, special, chosen, ksyms_start, ksyms_len):
    phnum = len(segs)
    out = bytearray(PAGE)
    phdrs = []
    for vaddr, data, memsz, flags in segs:
        off = align(len(out), PAGE)
        out += b"\0" * (off - len(out))
        out += data
        phdrs.append(struct.pack("<IIIIIIII", 1, off, vaddr, vaddr - args.phys_offset,
                                 len(data), memsz, flags, PAGE))

    # Section headers + symbol table for objdump / nm convenience.
    shstr = bytearray(b"\0")

    def sname(n):
        i = len(shstr)
        shstr.extend(n.encode() + b"\0")
        return i

    shdrs = [struct.pack("<IIIIIIIIII", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)]
    sec_index = {}
    seg_off = {}
    for (vaddr, data, memsz, flags), ph in zip(segs, phdrs):
        seg_off[vaddr] = struct.unpack_from("<I", ph, 4)[0]
    for c, shtype, shflags in (("text", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR),
                               ("rodata", SHT_PROGBITS, SHF_ALLOC),
                               ("data", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE),
                               ("bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE)):
        start, end = bounds[c]
        if end == start:
            continue
        if c == "bss":
            dstart = bounds["data"][0]
            off = seg_off.get(dstart, seg_off.get(start, 0)) + (start - dstart if dstart in seg_off else 0)
        else:
            off = seg_off[start]
        sec_index[c] = len(shdrs)
        shdrs.append(struct.pack("<IIIIIIIIII", sname("." + c), shtype, shflags, start, off,
                                 end - start, 0, 0, 16, 0))
    if ksyms_len:
        shdrs.append(struct.pack("<IIIIIIIIII", sname(".ksyms"), SHT_PROGBITS, SHF_ALLOC,
                                 ksyms_start, seg_off[ksyms_start], ksyms_len, 0, 0, 4, 0))

    def which(addr):
        for c, i in sec_index.items():
            if bounds[c][0] <= addr < bounds[c][1]:
                return i
        return SHN_ABS

    strtab = bytearray(b"\0")
    syms = [struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0)]
    locals_, globals_ = [], []
    for o in objs:
        for sym in o.symbols:
            if sym.type not in (STT_FUNC, STT_OBJECT, STT_NOTYPE) or not sym.name:
                continue
            if sym.shndx in (SHN_UNDEF, SHN_ABS, SHN_COMMON):
                continue
            sec = o.sections[sym.shndx]
            if sec.discarded or sec.addr is None:
                continue
            if sym.bind != STB_LOCAL and globs.get(sym.name) is not sym:
                continue
            a = sec.addr + sym.value
            ent = (sym.name, a, sym.size, sym.bind, sym.type, which(a))
            (locals_ if sym.bind == STB_LOCAL else globals_).append(ent)
    for n, a in special.items():
        globals_.append((n, a, 0, STB_GLOBAL, STT_NOTYPE, SHN_ABS))
    for n, a, sz, b, t, shn in locals_ + globals_:
        i = len(strtab)
        strtab += n.encode() + b"\0"
        syms.append(struct.pack("<IIIBBH", i, a, sz, (b << 4) | t, 0, shn))

    symoff = align(len(out), 4)
    out += b"\0" * (symoff - len(out))
    symdata = b"".join(syms)
    out += symdata
    stroff = len(out)
    out += strtab
    symtab_idx = len(shdrs)
    shdrs.append(struct.pack("<IIIIIIIIII", sname(".symtab"), SHT_SYMTAB, 0, 0, symoff,
                             len(symdata), symtab_idx + 1, len(locals_) + 1, 4, 16))
    shdrs.append(struct.pack("<IIIIIIIIII", sname(".strtab"), SHT_STRTAB, 0, 0, stroff,
                             len(strtab), 0, 0, 1, 0))
    shstr_idx = len(shdrs)
    name_off = sname(".shstrtab")
    shstroff = len(out)
    out += shstr
    shdrs.append(struct.pack("<IIIIIIIIII", name_off, SHT_STRTAB, 0, 0, shstroff,
                             len(shstr), 0, 0, 1, 0))
    shoff = align(len(out), 4)
    out += b"\0" * (shoff - len(out))
    out += b"".join(shdrs)

    ehdr = b"\x7fELF" + bytes([1, 1, 1, 0]) + b"\0" * 8
    ehdr += struct.pack("<HHIIIIIHHHHHH", 2, 3, 1, entry, 52, shoff, 0, 52, 32, phnum,
                        40, len(shdrs), shstr_idx)
    out[0:52] = ehdr
    for i, ph in enumerate(phdrs):
        out[52 + 32 * i:52 + 32 * (i + 1)] = ph
    with open(args.output, "wb") as f:
        f.write(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("-o", dest="output", required=True)
    ap.add_argument("--base", type=lambda x: int(x, 0), default=0x400000)
    ap.add_argument("--phys-offset", type=lambda x: int(x, 0), default=0)
    ap.add_argument("--phys-entry", action="store_true",
                    help="write the entry point as a physical address")
    ap.add_argument("--entry", default="_start")
    ap.add_argument("--ksyms", action="store_true")
    ap.add_argument("--map")
    ap.add_argument("inputs", nargs="+")
    link(ap.parse_args())


if __name__ == "__main__":
    main()
