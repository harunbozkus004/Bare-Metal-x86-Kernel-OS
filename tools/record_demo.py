#!/usr/bin/env python3
"""
record_demo.py - record an animated GIF of x86 OS running in QEMU.

QEMU is started paused with its monitor on a local TCP port.  The script
resumes it, then "types" a scripted session on the emulated PS/2 keyboard
with the monitor's `sendkey` command -- so every keystroke goes through the
OS's real keyboard IRQ handler -- and grabs the VGA screen with `screendump`
after each key and while commands run.  Frames are replayed at the speed they
were captured.

The GIF encoder is pure Python (no Pillow / numpy): VGA text-mode colors are
quantized to a 64-entry palette, only the rectangle that changed since the
previous frame is stored, and frames are LZW-compressed.  `--verify` decodes
the finished GIF again and checks every frame against the captures.

Usage: record_demo.py --qemu QEMU --kernel kernel.elf --disk disk.img --out demo.gif
"""
import argparse
import os
import socket
import struct
import subprocess
import sys
import time
import zlib

# the session

CAPTION_DELAY = 0.6
SESSION = [
    ("boot", 0.5),  # slow motion: the boot itself takes ~0.1 s
    ("wait", 4.0),  # welcome message
    ("type", "clear"),
    ("type", "# 1/5 preemptive multithreading: 2 CPU-bound programs share the CPU"),
    ("type", "spin A 2 & spin B 2"),
    ("wait", 3.2),
    ("type", "ps"),
    ("wait", 2.5),
    ("type", "clear"),
    ("type", "# 2/5 sync primitives: lost updates without a lock vs a mutex"),
    ("type", "race 4 30000"),
    ("wait", 2.5),
    ("type", "# semaphores + mutex: bounded-buffer producer/consumer threads"),
    ("type", "prodcons 2 2 400"),
    ("wait", 3.0),
    ("type", "clear"),
    ("type", "# 3/5 two-level paging: heap and stack pages mapped on first touch"),
    ("type", "memtest 16"),
    ("wait", 3.0),
    ("type", "# 4/5 interrupts + faults: the process dies, the kernel doesn't"),
    ("type", "segv null"),
    ("wait", 1.5),
    ("type", "segv divzero; echo exit status $?"),
    ("wait", 2.5),
    ("type", "clear"),
    ("type", "# 5/5 ext2: write a file, read it back, list multi-block files"),
    ("type", "echo hello ext2 > /home/x.txt; cat /home/x.txt"),
    ("wait", 1.5),
    ("type", "ls -l /test; cat /etc/motd | grep Try | wc"),
    ("wait", 3.0),
    ("type", "clear; sysinfo"),
    ("wait", 5.0),
]

# keyboard

SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7', '*': '8', '(': '9',
           ')': '0', '_': 'minus', '+': 'equal', ':': 'semicolon', '"': 'apostrophe', '<': 'comma',
           '>': 'dot', '?': 'slash', '|': 'backslash', '~': 'grave_accent', '{': 'bracket_left',
           '}': 'bracket_right'}
PLAIN = {' ': 'spc', '\n': 'ret', '-': 'minus', '=': 'equal', '[': 'bracket_left',
         ']': 'bracket_right', ';': 'semicolon', "'": 'apostrophe', '`': 'grave_accent',
         '\\': 'backslash', ',': 'comma', '.': 'dot', '/': 'slash'}


def key_name(ch):
    if ch.isalpha() and ch.isascii():
        return ("shift-" + ch.lower()) if ch.isupper() else ch
    if ch.isdigit():
        return ch
    if ch in SHIFTED:
        return "shift-" + SHIFTED[ch]
    if ch in PLAIN:
        return PLAIN[ch]
    raise ValueError(f"no key for {ch!r}")


# QEMU monitor

class Monitor:
    def __init__(self, port):
        deadline = time.time() + 10
        while True:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.05)
        self._read_prompt()

    def _read_prompt(self):
        buf = b""
        while not buf.rstrip().endswith(b"(qemu)"):
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError("QEMU monitor closed")
            buf += chunk
        return buf

    def cmd(self, text):
        self.sock.sendall(text.encode() + b"\n")
        return self._read_prompt()


# palette

# VGA's DAC produces channel levels near 0x00 / 0x55 / 0xAA / 0xFF; map each
# channel to 2 bits so a pixel becomes one byte 0..63 (r<<4 | g<<2 | b).
LEVEL = bytes(0 if v < 0x2B else 1 if v < 0x80 else 2 if v < 0xD4 else 3 for v in range(256))
PALETTE = b"".join(bytes([(i >> 4) * 0x55, ((i >> 2) & 3) * 0x55, (i & 3) * 0x55]) for i in range(64))


def quantize(rgb, npix):
    """RGB bytes -> palette index bytes using big-integer arithmetic (no
    per-pixel Python loop): each channel byte is <= 3, so the shifted sums
    never carry into the neighboring byte."""
    r = int.from_bytes(rgb[0::3].translate(LEVEL), "big")
    g = int.from_bytes(rgb[1::3].translate(LEVEL), "big")
    b = int.from_bytes(rgb[2::3].translate(LEVEL), "big")
    return ((r << 4) + (g << 2) + b).to_bytes(npix, "big")


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    # P6\n<w> <h>\n<max>\n<data>
    fields, pos = [], 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        start = pos
        while not data[pos:pos + 1].isspace():
            pos += 1
        fields.append(data[start:pos])
    pos += 1
    w, h = int(fields[1]), int(fields[2])
    return w, h, data[pos:pos + w * h * 3]


# recorder

class Recorder:
    def __init__(self, mon, ppm_path):
        self.mon = mon
        self.ppm = ppm_path
        self.size = None
        self.prev = None
        self.prev_t = None
        self.frames = []  # [x, y, w, h, pixels, seconds]
        self.full = []  # every distinct full frame (for --verify)

    def grab(self):
        """Screen as palette indices, or None while not in 80x25 text mode."""
        self.mon.cmd(f"screendump {self.ppm}")
        w, h, rgb = read_ppm(self.ppm)
        if self.size is None and (w, h) == (720, 400):
            self.size = (w, h)
        if (w, h) != self.size:
            return None
        return quantize(rgb, w * h)

    def record(self, cur, elapsed=None):
        """Append a frame.  `elapsed` overrides how long the previous frame is
        shown (used for the slow-motion boot)."""
        now = time.monotonic()
        w, h = self.size
        if self.prev is not None:
            self.frames[-1][5] += now - self.prev_t if elapsed is None else elapsed
        self.prev_t = now
        if self.prev is None:
            self.frames.append([0, 0, w, h, cur, 0.0])
        elif cur != self.prev:
            x0, y0, x1, y1 = changed_box(self.prev, cur, w, h)
            rows = [cur[y * w + x0:y * w + x1] for y in range(y0, y1)]
            self.frames.append([x0, y0, x1 - x0, y1 - y0, b"".join(rows), 0.0])
        else:
            return
        self.full.append(cur)
        self.prev = cur

    def snap(self, elapsed=None):
        cur = self.grab()
        if cur is not None:
            self.record(cur, elapsed)

    def is_scroll(self, cur):
        """True if text moved up: the new top row matches a lower row of the
        previous frame."""
        if self.prev is None:
            return False
        line = self.size[0] * 16  # one 16-pixel text row
        top = cur[:line]
        if not top.strip(b"\x00"):
            return False
        return any(self.prev[k * line:(k + 1) * line] == top for k in range(1, 25))

    def boot_slow_motion(self, guest_seconds, slice_s=0.004, shown_s=0.08, hold_s=1.5):
        """The whole boot takes well under 0.1 s.  Run the VM in short slices
        (cont / sleep / stop) and show each slice's screen for `shown_s`.
        The guest's PIT clock is virtual and pauses with the VM, so the boot
        itself runs exactly as usual -- only the playback is slowed down.
        The slow motion ends at the first scroll: a VM paused in the middle of
        the VGA driver's scroll loop would show a half-moved screen.  The last
        slow-motion frame (logo + kernel boot log) is held for `hold_s`."""
        ran = 0.0
        while ran < guest_seconds:
            self.mon.cmd("cont")
            time.sleep(slice_s)
            self.mon.cmd("stop")
            ran += slice_s
            cur = self.grab()
            if cur is None:
                continue
            if self.is_scroll(cur):
                break
            self.record(cur, elapsed=shown_s)
        if self.frames:
            self.frames[-1][5] += hold_s
        self.mon.cmd("cont")
        self.prev_t = time.monotonic()

    def poll(self, seconds, interval=0.06):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            t = time.monotonic()
            self.snap()
            time.sleep(max(0.0, interval - (time.monotonic() - t)))

    def type_line(self, text):
        for ch in text + "\n":
            self.mon.cmd(f"sendkey {key_name(ch)} 20")
            time.sleep(0.04)
            self.snap()


def changed_box(a, b, w, h):
    y0 = y1 = None
    for y in range(h):
        if a[y * w:(y + 1) * w] != b[y * w:(y + 1) * w]:
            if y0 is None:
                y0 = y
            y1 = y + 1
    x0, x1 = w, 0
    for y in range(y0, y1):
        ra, rb = a[y * w:(y + 1) * w], b[y * w:(y + 1) * w]
        if ra == rb:
            continue
        lo = 0
        while ra[lo] == rb[lo]:
            lo += 1
        hi = w
        while ra[hi - 1] == rb[hi - 1]:
            hi -= 1
        x0, x1 = min(x0, lo), max(x1, hi)
    return x0, y0, x1, y1


# GIF writer

def lzw_encode(pixels, min_size):
    clear, end = 1 << min_size, (1 << min_size) + 1
    out = bytearray()
    acc = nbits = 0
    size = min_size + 1

    def emit(code):
        nonlocal acc, nbits
        acc |= code << nbits
        nbits += size
        while nbits >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nbits -= 8

    table = {}
    nxt = end + 1
    emit(clear)
    prefix = pixels[0]
    for px in pixels[1:]:
        key = (prefix << 8) | px
        code = table.get(key)
        if code is not None:
            prefix = code
            continue
        emit(prefix)
        if nxt < 4096:
            table[key] = nxt
            nxt += 1
            if nxt > (1 << size) and size < 12:
                size += 1
        else:  # table full: start over
            emit(clear)
            table.clear()
            nxt = end + 1
            size = min_size + 1
        prefix = px
    emit(prefix)
    emit(end)
    if nbits:
        out.append(acc & 0xFF)
    return bytes(out)


def write_gif(path, width, height, frames, final_hold):
    out = bytearray(b"GIF89a")
    out += struct.pack("<HHBBB", width, height, 0xF5, 0, 0)  # global table, 64 colors
    out += PALETTE
    out += b"\x21\xFF\x0BNETSCAPE2.0\x03\x01\x00\x00\x00"  # loop forever
    for i, (x, y, w, h, pixels, seconds) in enumerate(frames):
        if i == len(frames) - 1:
            seconds = final_hold
        delay = max(2, round(seconds * 100))
        out += b"\x21\xF9\x04" + struct.pack("<BHBB", 0x04, delay, 0, 0)  # do not dispose
        out += b"\x2C" + struct.pack("<HHHHB", x, y, w, h, 0)
        data = lzw_encode(pixels, 6)
        out.append(6)
        for j in range(0, len(data), 255):
            block = data[j:j + 255]
            out.append(len(block))
            out += block
        out.append(0)
    out.append(0x3B)
    with open(path, "wb") as f:
        f.write(out)


# GIF verification

def decode_gif(path):
    """Minimal GIF decoder (for frames written above); yields full canvases."""
    data = open(path, "rb").read()
    assert data[:6] == b"GIF89a"
    width, height, flags = struct.unpack_from("<HHB", data, 6)
    pos = 13 + (3 * (2 << (flags & 7)) if flags & 0x80 else 0)
    canvas = bytearray(width * height)
    while True:
        tag = data[pos]
        if tag == 0x3B:
            return
        if tag == 0x21:  # extension
            pos += 2
            while data[pos]:
                pos += data[pos] + 1
            pos += 1
            continue
        x, y, w, h, fl = struct.unpack_from("<HHHHB", data, pos + 1)
        pos += 10
        min_size = data[pos]
        pos += 1
        raw = bytearray()
        while data[pos]:
            raw += data[pos + 1:pos + 1 + data[pos]]
            pos += data[pos] + 1
        pos += 1
        pixels = lzw_decode(raw, min_size, w * h)
        for row in range(h):
            canvas[(y + row) * width + x:(y + row) * width + x + w] = pixels[row * w:(row + 1) * w]
        yield bytes(canvas)


def lzw_decode(data, min_size, count):
    clear, end = 1 << min_size, (1 << min_size) + 1
    size = min_size + 1
    table = [bytes([i]) for i in range(clear)] + [b"", b""]
    out = bytearray()
    acc = nbits = pos = 0
    prev = None
    while len(out) < count:
        while nbits < size:
            acc |= data[pos] << nbits
            pos += 1
            nbits += 8
        code = acc & ((1 << size) - 1)
        acc >>= size
        nbits -= size
        if code == clear:
            table = table[:end + 1]
            size = min_size + 1
            prev = None
            continue
        if code == end:
            break
        if prev is None:
            entry = table[code]
        elif code < len(table):
            entry = table[code]
            table.append(prev + entry[:1])
        else:
            entry = prev + prev[:1]
            table.append(entry)
        out += entry
        prev = entry
        if len(table) == (1 << size) and size < 12:
            size += 1
    return bytes(out)


def write_png(path, width, height, indices):
    rows = b"".join(b"\x00" + b"".join(PALETTE[i * 3:i * 3 + 3] for i in indices[y * width:(y + 1) * width])
                    for y in range(height))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


# main

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--disk", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--workdir", default="build")
    ap.add_argument("--port", type=int, default=45457)
    ap.add_argument("--verify", action="store_true", help="decode the GIF and compare every frame")
    ap.add_argument("--stills", action="store_true", help="also write PNGs of the screens before each clear")
    a = ap.parse_args()

    os.makedirs(a.workdir, exist_ok=True)
    ppm = os.path.join(a.workdir, "demo-frame.ppm")
    qemu = subprocess.Popen(
        [a.qemu, "-m", "128M", "-kernel", a.kernel, "-S",
         "-drive", f"file={a.disk},format=raw,if=ide,index=0,media=disk",
         "-no-reboot", "-rtc", "base=2025-06-08T09:00:00", "-display", "none", "-serial", "null",
         "-monitor", f"tcp:127.0.0.1:{a.port},server,nowait"],
        stdin=subprocess.DEVNULL)
    try:
        mon = Monitor(a.port)
        rec = Recorder(mon, ppm)
        stills = []
        for action, arg in SESSION:
            if action == "boot":
                rec.boot_slow_motion(arg)
            elif action == "wait":
                rec.poll(arg)
            elif action == "type":
                if arg.startswith("clear") and rec.full:
                    stills.append(rec.full[-1])
                rec.type_line(arg)
                rec.poll(CAPTION_DELAY if arg.startswith("#") else 0.3)
        stills.append(rec.full[-1])
        mon.sock.sendall(b"quit\n")  # QEMU exits without printing a prompt
    finally:
        try:
            qemu.wait(timeout=10)
        except subprocess.TimeoutExpired:
            qemu.kill()
        if os.path.exists(ppm):
            os.unlink(ppm)

    w, h = rec.size
    total = sum(f[5] for f in rec.frames[:-1])
    print(f"captured {len(rec.frames)} frames, {total:.1f} s; encoding...", flush=True)
    write_gif(a.out, w, h, rec.frames, final_hold=6.0)
    print(f"wrote {a.out}: {os.path.getsize(a.out) / 1024:.0f} KiB")

    if a.verify:
        n = 0
        for n, canvas in enumerate(decode_gif(a.out), 1):
            if canvas != rec.full[n - 1]:
                raise SystemExit(f"verify: frame {n} differs from the capture")
        if n != len(rec.full):
            raise SystemExit(f"verify: decoded {n} frames, expected {len(rec.full)}")
        print(f"verify: all {n} frames decode to exactly the captured screens")
    if a.stills:
        for i, s in enumerate(stills):
            path = os.path.join(a.workdir, f"demo-still-{i}.png")
            write_png(path, w, h, s)
        print(f"wrote {len(stills)} stills to {a.workdir}/demo-still-*.png")


if __name__ == "__main__":
    main()
