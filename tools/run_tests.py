#!/usr/bin/env python3
"""
run_tests.py - boot the kernel in QEMU with "test" on the command line, stream
the serial console, enforce a timeout, and check the verdict the kernel
writes to the isa-debug-exit port (QEMU exits with (code << 1) | 1, so 1
means every test passed).  Afterwards the disk image the tests wrote to is
checked with e2fsck when available.

Usage: run_tests.py --qemu QEMU --kernel kernel.elf --disk disk.img [--e2fsck E2FSCK]
"""
import argparse
import os
import shutil
import subprocess
import sys
import threading


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--disk", required=True)
    ap.add_argument("--e2fsck", default="")
    ap.add_argument("--log", default=None)
    ap.add_argument("--timeout", type=int, default=180)
    a = ap.parse_args()

    cmd = [a.qemu, "-m", "128M", "-kernel", a.kernel, "-append", "test",
           "-drive", f"file={a.disk},format=raw,if=ide,index=0,media=disk",
           "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04", "-no-reboot",
           "-display", "none", "-serial", "stdio"]
    log = open(a.log, "wb") if a.log else None
    proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    def pump():
        for chunk in iter(lambda: proc.stdout.read1(4096), b""):
            sys.stdout.buffer.write(chunk)
            sys.stdout.flush()
            if log:
                log.write(chunk)

    t = threading.Thread(target=pump, daemon=True)
    t.start()
    try:
        status = proc.wait(timeout=a.timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        print(f"\nrun_tests: TIMEOUT after {a.timeout}s (kernel hung?)")
        return 1
    t.join(timeout=2)
    if log:
        log.close()
    if status != 1:
        verdict = "a kernel panic" if status == (0x7F << 1) | 1 else f"{(status - 1) // 2} failing test(s)"
        print(f"\nrun_tests: FAILED -- QEMU exit status {status} ({verdict})")
        return 1

    fsck = a.e2fsck or shutil.which("e2fsck") or ""
    if fsck and os.path.exists(fsck):
        print("\nrun_tests: e2fsck -fn on the disk image the tests modified")
        r = subprocess.run([fsck, "-fn", a.disk])
        if r.returncode != 0:
            print("run_tests: FAILED -- file system check found errors")
            return 1
    else:
        print("\nrun_tests: e2fsck not available; skipped the file system check")
    print("run_tests: PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
