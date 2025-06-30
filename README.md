# x86 OS

A bare-metal, 32-bit x86 operating system I wrote from scratch in C++ and x86
assembly. It boots in QEMU and has:

- a preemptive, multithreaded kernel with context switching and the usual
  thread synchronization primitives (spinlocks, mutexes, semaphores, condition
  variables);
- two-level paging with per-process address spaces, a demand-paged user
  heap and stacks, and guard-paged kernel stacks;
- interrupt handling through the IDT and the 8259 PIC (PIT timer,
  keyboard, serial, IDE disk);
- an ext2 file system driver with read and write support over an ATA
  (IDE) disk driver;
- user processes in ring 3: an ELF loader, 41 system calls, user threads,
  pipes, a shell, and 32 programs.

Developed in June 2025.

![x86 OS running in QEMU](demo.gif)

*Recorded with `make demo-gif`. The design, test results and measurements are
in the [project report](REPORT.md).*

```
x86os:/$ prodcons 3 2 2000 # threads and semaphores
x86os:/$ spin A 2 & spin B 2  # timer preemption
x86os:/$ cat /etc/motd | grep Try | wc # kernel pipes
x86os:/$ segv null # only the process dies
Segmentation fault
```

## Motivation

I got interested in building an OS during my operating systems class at
university, but the course project was restrictive. It ran in a prebuilt
environment, banned the C++ standard library, and had other rules about how
things had to be implemented. I wanted to start from nothing, make my own
design decisions, and use what I'd learned to see how the pieces of an
operating system actually fit together.

## Quick start

Requirements: `clang` (Apple's Xcode command-line tools clang works), `python3`,
`make`, and `qemu-system-i386`. You don't need a cross-compiler or GNU binutils,
because the repository has its own ELF linker (`tools/ld.py`) and ext2 image
builder (`tools/mkext2.py`).

```bash
make tools # fetch QEMU and e2fsprogs on Apple Silicon
make  # builds the kernel, programs, and disk
# Ctrl-C goes to the guest. Quit with `poweroff`.
make run # QEMU window and serial console
make run-nographic # Ctrl-A X to quit
make test  # headless tests and disk check
make demo-gif # ~80 s
```

`make tools` downloads Homebrew's prebuilt QEMU and e2fsprogs bottles and
relinks them to run from `tools/brew`, so nothing is installed system-wide.
If QEMU is already on your `PATH`, the Makefile uses that instead.

Kernel command line options (`make run APPEND=...`): `test` (run the self tests
and exit), `crash=null` (kernel null dereference: shows a symbolized panic
backtrace), `crash=stack` (kernel stack overflow: caught by the guard page and
the double-fault task).

## What I built

| Area | Implementation |
|---|---|
| Boot | Multiboot header; `boot.S` builds a temporary page directory, enables paging and jumps to the higher-half kernel at `0xC0100000` |
| CPU setup | GDT with ring 0/3 segments, a TSS for ring transitions, and a second TSS + task gate for double faults (so stack overflows are reported instead of triple-faulting) |
| Interrupts | 256-entry IDT, assembly stubs that build a uniform `InterruptFrame`, 8259 PIC remapped to vectors 32-47 with EOI and spurious-IRQ handling, `int 0x80` syscall gate (DPL 3) |
| Timer | PIT at 1000 Hz drives preemption, sleeping and timeouts; the CMOS RTC provides wall-clock time |
| Physical memory | Bitmap frame allocator fed by the multiboot memory map |
| Virtual memory | Two-level paging (page directory + page tables, 4 KiB pages). The kernel half (PDEs 768-1023) uses page tables allocated once and shared by every address space. Kernel text/rodata is read-only (CR0.WP). Map/unmap/translate, address space creation and teardown, TLB invalidation |
| Demand paging | Page-fault handler backs the user heap (`sbrk`), the 8 MiB main stack and per-thread user stacks with zeroed frames on first touch; guard pages catch overflows |
| Kernel heap | `kmalloc`/`kfree`: first-fit free list with boundary tags (O(1) coalescing in both directions), grows on demand, double-free and corruption detection |
| Threads | Kernel threads with 16 KiB stacks (each with a guard region), `context_switch` in assembly, join/exit/kill/sleep, zombie reaping after the switch |
| Scheduler | Preemptive round-robin, 10 ms time slice; the timer sets `need_resched` and the interrupt return path switches threads; idle thread uses `sti; hlt` |
| Sync primitives | Spinlock (atomic xchg, test-and-test-and-set, IRQ save/restore, deadlock + recursion detection), wait queues (lost-wakeup-free sleep/wakeup), mutex (blocking, FIFO hand-off), counting semaphore (IRQ-safe `post`, timeouts), condition variable (Mesa semantics); interruptible waits so killed threads wake up |
| Drivers | VGA text console (with an ANSI color/escape parser), 16550 serial (IRQ-driven input), PS/2 keyboard, ATA PIO disk driver (LBA28; requests serialized by a mutex, completion signalled from IRQ 14 through a semaphore) |
| Block cache | 256-entry LRU, write-through, so the on-disk image is always consistent |
| ext2 | Superblock/group descriptors, inode bitmaps, block bitmaps, inode tables; direct, single-, double- and triple-indirect blocks; read, write, append, truncate, create, mkdir, unlink, rmdir, rename (fixes up `..` and link counts); directory entry splitting/merging and directory growth; the `filetype` feature; 1/2/4 KiB blocks. Images modified by the kernel pass `e2fsck -f` |
| VFS | Ref-counted open-file objects for ext2 files and directories, the console and pipes; path normalization; per-process fd tables |
| Processes | ELF32 loader, per-process page directory, argv on the user stack, fd inheritance and redirection, `waitpid`, kill (Ctrl-C or `kill`), orphan reaping, exit-status reporting for CPU exceptions (139 = segfault, 136 = divide error, ...) |
| Syscalls | 41 calls over `int 0x80`; every user pointer is validated against the page tables and demand regions, and data is copied through kernel buffers |
| User space | Small libc (printf, malloc on `sbrk`, strings, threads), crt0, a shell with pipes / redirection / `&` / `;` / `&&` / `\|\|` / `$?` / scripts, and coreutils plus demos |

### Memory layout

```
0x00000000 ┌──────────────────────────┐
           │ unmapped (null guard)    │
0x00400000 ├──────────────────────────┤  user: ELF text / rodata / data+bss
           │ heap (sbrk, on demand) ↓ │
           │           ...            │
           │ thread stacks (32 x 1 MiB, guard page each)
0xBF800000 ├──────────────────────────┤
           │ main stack (8 MiB) ↑     │  demand-paged, guard page at the bottom
0xC0000000 ╞══════════════════════════╡  kernel (shared by every address space)
           │ direct map of RAM 0-256M │  kernel image at 0xC0100000
0xD0000000 ├──────────────────────────┤
           │ kernel heap              │
0xE0000000 ├──────────────────────────┤
           │ kernel thread stacks     │  16 KiB each, unmapped guard region below
0xF0000000 └──────────────────────────┘
```

### How a preemption happens

1. The PIT raises IRQ 0. The CPU pushes `eip/cs/eflags` (and `esp/ss` coming
   from ring 3, after switching to `TSS.esp0`), and the stub in
   `interrupts.S` saves the rest into an `InterruptFrame`.
2. `interrupt_dispatch` runs the timer handler, which decrements the
   thread's time slice, wakes expired sleepers, and sets `need_resched`.
   It then sends the EOI.
3. On the way out, `schedule()` moves the current thread to the back of the run
   queue, picks the next one, loads its page directory into CR3 and its stack
   top into `TSS.esp0`, and calls `context_switch`. That function pushes the
   callee-saved registers, swaps stack pointers, and returns on the other
   thread's stack.
4. The other thread resumes inside its own earlier `schedule()` call and
   unwinds to its `iret`. A new thread instead returns into
   `thread_start_kernel` or `thread_start_user`; the user version `iret`s
   into ring 3.

## Testing

`make test` boots the kernel with `test` on the command line against a fresh
disk image. It runs 30 kernel-side tests, one of which launches a user-space
suite with 12 more groups:

- core (12): frame allocator; paging: two-level mappings, CR3 switch, shared
  kernel half, teardown with no leaks; heap stress with coalescing checks;
  thread create/join; timer preemption of two threads that never yield;
  sleep; spinlock and mutex mutual exclusion; 3x3 bounded buffer on
  semaphores; semaphore timeouts; condition-variable barrier; kill waking a
  blocked thread.
- ext2 (11): reads through direct, indirect and double-indirect blocks
  with a known byte pattern; random seeks; readdir; error codes;
  create/overwrite/append/truncate with exact block and inode accounting;
  120-file directory growth; rename across directories; 4 threads writing
  concurrently.
- ring 3 (7): `/bin/usertest` (12 groups of syscall tests: malloc, sbrk,
  files, `EFAULT` on bad pointers, threads plus kernel mutexes, semaphore
  ping-pong, pipes, spawn and redirect, kill, 7 kinds of user crashes that
  must not take down the kernel, concurrent processes); 4 concurrent
  producer/consumer processes; dining philosophers; a race demo; 8 MiB of
  demand paging; a shell pipeline. Finally, a check that every frame, kernel
  stack and process structure was released.

`tools/run_tests.py` enforces a timeout. It reads the verdict from QEMU's
`isa-debug-exit` device, then runs `e2fsck -fn` on the image the kernel just
modified.

## Shell and programs

`help` lists everything. Highlights:

| Program | Shows |
|---|---|
| `prodcons [P] [C] [N]` | producer/consumer with user threads, kernel semaphores and a mutex |
| `philosophers [n] [meals]` | dining philosophers with mutexes, deadlock-free by resource ordering |
| `race [threads] [n]` | lost updates without a lock vs. an exact count with a mutex |
| `spin A & spin B` | two CPU-bound processes interleaved by the timer |
| `memtest [MiB]` | heap and stack growth by demand paging, with fault counts |
| `segv null\|divzero\|stack\|ud\|kernel\|write-text\|badptr` | fault isolation |
| `ps`, `top`, `sysinfo` | threads, live CPU usage, memory/paging/disk/cache statistics |
| `ls -l`, `cat`, `echo`, `cp`, `mv`, `rm -r`, `mkdir`, `rmdir`, `touch`, `stat`, `wc`, `grep`, `head`, `hexdump` | file tools |
| `kill`, `sleep`, `date`, `uptime`, `poweroff`, `reboot` | the rest |

`sh /home/demo.sh` runs a guided tour. Files you create are saved in
`build/disk.img` across runs; `make disk` resets it.

## Layout

```
kernel/arch     boot.S, interrupts.S (ISR stubs, context switch), GDT/TSS, IDT, PIC, PIT
kernel/mm       physical frame allocator, two-level paging / VMM, kernel heap
kernel/sched    spinlock, wait queues, mutex/semaphore/condvar, threads + scheduler
kernel/drivers  console, VGA, serial, PS/2 keyboard, ATA, RTC
kernel/fs       block cache, ext2, VFS, pipes
kernel/proc     processes + ELF loader, system calls, user-memory validation
kernel/core     kmain, panic + symbolized backtraces, power, kernel shell, tests
include/abi.h   syscall numbers and structures shared with user space
user/lib        libc: syscalls, crt0, printf, malloc, strings
user/bin        sh and the user programs
rootfs/         files copied into the disk image (/etc/motd, /home/...)
tools/          ld.py (ELF linker), mkext2.py (ext2 builder), run_tests.py,
                record_demo.py (demo.gif recorder), fetch_tools.py
docs/           screenshots used by REPORT.md
REPORT.md       project report: design, test results, measurements
```

## Design notes and limitations

- The kernel runs on a single CPU. On a uniprocessor, disabling interrupts is enough to make a
  critical section atomic. Spinlocks therefore always save and restore IF, and
  they still use an atomic flag, which catches recursion and deadlocks. SMP
  would need per-CPU state and IPI-based TLB shootdown.
- The ext2 driver uses one file-system-wide mutex: simple and deadlock-free, at
  the cost of parallelism. The block cache is write-through, so it needs no
  `sync`. There is no journaling (ext3), no htree index maintenance (the
  `INDEX` flag is cleared on directories it modifies), and an unlinked file
  that is still open isn't kept alive.
- `spawn` creates a process directly (like `posix_spawn`); there is no
  `fork`/copy-on-write.
- The kernel only uses physical memory below 256 MiB, the size of its direct
  map.
