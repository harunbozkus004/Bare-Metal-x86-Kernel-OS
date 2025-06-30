#!/usr/bin/env python3
"""
Fetch prebuilt QEMU (and e2fsprogs) from Homebrew's bottle registry into
./tools/brew without installing anything system-wide.

Homebrew bottles for Apple Silicon hard-code /opt/homebrew in their Mach-O
load commands, so after extracting we rewrite every reference to point into
this folder and ad-hoc re-sign the binaries.

Usage:  python3 tools/fetch_tools.py [formula ...]   (default: qemu e2fsprogs)
"""
import json
import os
import platform
import subprocess
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
PREFIX = os.path.join(HERE, "brew")
CELLAR = os.path.join(PREFIX, "Cellar")
OPT = os.path.join(PREFIX, "opt")
CACHE = os.path.join(PREFIX, "cache")
API = "https://formulae.brew.sh/api/formula/{}.json"
TAGS = ["arm64_sequoia", "arm64_sonoma", "arm64_ventura", "all"]


def fetch_json(name):
    with urllib.request.urlopen(API.format(name), timeout=60) as r:
        return json.load(r)


def resolve(roots):
    order, seen = [], set()

    def visit(name):
        if name in seen:
            return
        seen.add(name)
        info = fetch_json(name)
        for dep in info.get("dependencies", []):
            visit(dep)
        order.append(info)

    for r in roots:
        visit(r)
    return order


def download(info):
    files = info["bottle"]["stable"]["files"]
    tag = next((t for t in TAGS if t in files), None)
    if tag is None:
        raise SystemExit(f"no arm64 macOS bottle for {info['name']}")
    f = files[tag]
    os.makedirs(CACHE, exist_ok=True)
    dest = os.path.join(CACHE, f"{info['name']}--{f['sha256'][:12]}.tar.gz")
    if not os.path.exists(dest):
        print(f"  downloading {info['name']} ({tag})", flush=True)
        req = urllib.request.Request(f["url"], headers={"Authorization": "Bearer QQ=="})
        with urllib.request.urlopen(req, timeout=600) as r, open(dest + ".part", "wb") as out:
            while True:
                chunk = r.read(1 << 20)
                if not chunk:
                    break
                out.write(chunk)
        os.rename(dest + ".part", dest)
    return dest


def extract(info, tarball):
    os.makedirs(CELLAR, exist_ok=True)
    subprocess.check_call(["tar", "-xzf", tarball, "-C", CELLAR])
    name = info["name"]
    versions = sorted(os.listdir(os.path.join(CELLAR, name)))
    os.makedirs(OPT, exist_ok=True)
    link = os.path.join(OPT, name)
    if os.path.islink(link):
        os.unlink(link)
    os.symlink(os.path.join("..", "Cellar", name, versions[-1]), link)


def is_macho(path):
    try:
        with open(path, "rb") as f:
            magic = f.read(4)
    except OSError:
        return False
    return magic in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")


def relocate_path(p):
    for old in ("@@HOMEBREW_PREFIX@@", "@@HOMEBREW_CELLAR@@", "/opt/homebrew/Cellar", "/opt/homebrew"):
        if p.startswith(old):
            base = CELLAR if "CELLAR" in old or old.endswith("Cellar") else PREFIX
            return base + p[len(old):]
    return None


def relink(path):
    out = subprocess.run(["otool", "-L", path], capture_output=True, text=True).stdout
    deps = [ln.strip().split(" (")[0] for ln in out.splitlines()[1:]]
    args = []
    lid = subprocess.run(["otool", "-D", path], capture_output=True, text=True).stdout.splitlines()
    if len(lid) > 1:
        new = relocate_path(lid[1].strip())
        if new:
            args += ["-id", new]
    for d in deps:
        new = relocate_path(d)
        if new:
            args += ["-change", d, new]
    rp = subprocess.run(["otool", "-l", path], capture_output=True, text=True).stdout.splitlines()
    for i, ln in enumerate(rp):
        if "cmd LC_RPATH" in ln:
            p = rp[i + 2].strip().split(" ", 1)[1].split(" (")[0]
            new = relocate_path(p)
            if new:
                args += ["-rpath", p, new]
    if args:
        os.chmod(path, os.stat(path).st_mode | 0o200)
        subprocess.run(["install_name_tool", *args, path], check=True,
                       stderr=subprocess.DEVNULL)
    subprocess.run(["codesign", "-f", "-s", "-", path], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    if platform.machine() != "arm64" or sys.platform != "darwin":
        raise SystemExit("this helper only handles Apple Silicon macOS")
    roots = sys.argv[1:] or ["qemu", "e2fsprogs"]
    print("resolving", " ".join(roots), flush=True)
    formulas = resolve(roots)
    print("packages:", " ".join(f["name"] for f in formulas), flush=True)
    for info in formulas:
        extract(info, download(info))
    print("relinking Mach-O files", flush=True)
    for root, _, files in os.walk(CELLAR):
        for fn in files:
            p = os.path.join(root, fn)
            if not os.path.islink(p) and is_macho(p):
                relink(p)
    bindir = os.path.join(PREFIX, "bin")
    os.makedirs(bindir, exist_ok=True)
    for name in ("qemu-system-i386", "qemu-img"):
        _link(os.path.join(OPT, "qemu", "bin", name), os.path.join(bindir, name))
    for name in ("e2fsck", "debugfs", "mke2fs", "dumpe2fs"):
        _link(os.path.join(OPT, "e2fsprogs", "sbin", name), os.path.join(bindir, name))
    prune()
    print("done: tools in", bindir)


def prune():
    """Drop what this project never uses: downloaded tarballs and the QEMU
    system emulators for other architectures."""
    import glob
    import shutil
    shutil.rmtree(CACHE, ignore_errors=True)
    for path in glob.glob(os.path.join(CELLAR, "qemu", "*", "bin", "qemu-system-*")):
        if os.path.basename(path) not in ("qemu-system-i386", "qemu-system-x86_64"):
            os.unlink(path)


def _link(src, dst):
    if os.path.exists(src):
        if os.path.lexists(dst):
            os.unlink(dst)
        os.symlink(os.path.relpath(src, os.path.dirname(dst)), dst)


if __name__ == "__main__":
    main()
