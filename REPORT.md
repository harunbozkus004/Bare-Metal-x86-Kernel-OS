# x86 OS: Project Report

![x86 OS running in QEMU](demo.gif)

*An 84-second session recorded with `make demo-gif`. Every keystroke goes to
the emulated PS/2 keyboard and is handled by the OS's own IRQ 1 driver. The
recording is real time except for the boot, which takes under 0.1 s and is
shown in slow motion (the VM is paused every 4 ms for a screenshot).*

## 1. Summary

This is a 32-bit operating system I wrote from scratch in C++ and x86
assembly. It boots through the Multiboot protocol, switches to a higher-half
kernel with paging enabled, and starts a user-space shell from an ext2 disk.
It has:

- a preemptive, multithreaded kernel: timer-driven round-robin
  scheduling, context switching in assembly, and kernel and user threads;
- thread synchronization primitives: spinlocks, wait queues, mutexes,
  counting semaphores and condition variables;
- dynamic virtual memory: two-level paging, a separate address space per
  process, demand paging and guard pages;
- low-level interrupt handling: a 256-entry IDT, assembly entry stubs,
  the 8259 PIC, a double-fault task gate, and drivers for the PIT, keyboard,
  serial port and IDE disk;
- an ext2 file system driver with full read/write support, on top of an
  IRQ-driven ATA disk driver and a block cache;
- user mode to exercise all of the above: an ELF loader, 41 system calls,
  pipes, a shell and 32 programs.

| Result | Value |
|---|---|
| Kernel tests | 30 / 30 passing (12 core, 11 ext2, 7 process) |
| User-space test groups (run inside the kernel suite) | 12 / 12 passing |
| `e2fsck -fn` on the disk after the kernel wrote to it | clean (0 errors) |
| Disk images tested | 1, 2 and 4 KiB blocks from `mkext2.py`; a 1 KiB image from the real `mke2fs` |
| Boot to shell prompt (QEMU, BIOS included) | < 0.1 s |
| Kernel code size | 71 KiB `.text`, 141 KiB ELF file |
| Source size | 7,435 lines of kernel C++/assembly, 2,258 lines of user space, 1,551 lines of Python tools |

### 1.1 Motivation

I got interested in building an OS during my operating systems class at
university, but the course project was restrictive. It ran in a prebuilt
environment, banned the C++ standard library, and had other rules about how
things had to be implemented. I wanted to start from nothing, make my own
design decisions, and use what I'd learned to see how the pieces of an
operating system actually fit together.

## 2. Objectives and evidence

| Objective | Where it lives | How it is demonstrated |
|---|---|---|
| Preemptive multithreading, context switching | `kernel/sched/scheduler.cpp`, `context_switch` in `kernel/arch/interrupts.S` | Test *timer preemption of CPU-bound threads*: two kernel threads that never yield both make progress. Demo: `spin A & spin B` interleaves `ABAB…` with 290.3 M vs 293.9 M iterations in 2 s each (1.2 % apart) |
| Spinlocks, mutexes, semaphores | `kernel/sched/spinlock.*`, `sync.*`, `waitqueue.h` | Tests for spinlock and mutex mutual exclusion, a 3x3 bounded buffer, semaphore timeouts, a condition-variable barrier, and kill interrupting a waiter. Demo: `race` loses 59,817 of 120,000 updates without a lock and gets exactly 120,000 with a mutex; `prodcons` sums 800 items correctly |
| Two-level paging, dynamic VM | `kernel/mm/vmm.cpp`, `pmm.cpp`, `heap.cpp` | Test *two-level paging + address spaces* switches CR3 and checks that teardown leaks no frames. Demo: `memtest 16` maps 4,101 pages on first touch, and free RAM drops by exactly that amount |
| Interrupt handling (IDT/PIC) | `kernel/arch/idt.cpp`, `interrupts.S`, `pic.cpp`, `pit.cpp` | Every keystroke in the demo is an IRQ 1. `segv null` (#PF) and `segv divzero` (#DE) kill only the faulting process. `crash=stack` is caught by the double-fault task |
| ext2 file system driver | `kernel/fs/ext2.cpp`, `blockcache.cpp`, `drivers/ata.cpp` | 11 ext2 tests, then `e2fsck -fn` on the image the kernel modified. Demo: write, read back and `ls -l` files that use direct, indirect and double-indirect blocks |

## 3. Architecture

### 3.1 Boot sequence

1. QEMU's Multiboot loader puts the ELF at physical 1 MiB and jumps to
   `_start` (`kernel/arch/boot.S`) with paging off.
2. `boot.S` builds a temporary page directory that maps the first 16 MiB
   twice: identity-mapped, and at `0xC0000000`. It then sets CR0.PG|WP, jumps
   to the higher half, and calls `kmain`.
3. `kmain` (`kernel/core/main.cpp`) brings up the system in this order:
   console, global constructors, multiboot parsing, GDT/TSS (including the
   double-fault TSS), IDT, PIC remap, frame allocator, then the VMM. The VMM
   builds the real kernel page directory with read-only kernel text and
   drops the identity map. After that come the heap, the kernel process, the
   scheduler (the boot flow becomes thread `kmain`, plus an idle thread), PIT
   at 1 kHz, RTC, keyboard and serial IRQs, `sti`, the ATA probe, the ext2
   mount, and finally `/bin/sh` as pid 1.

![Boot](docs/1-boot.png)

### 3.2 Memory layout

```
0x00000000  unmapped (null-pointer guard)
0x00400000  user ELF image (text / rodata read-only, data+bss writable)
            user heap (brk), backed on demand
0xBD800000  32 user thread stacks, 1 MiB each, guard page at the bottom
0xBF800000  main user stack, 8 MiB, grows down, guard page at the bottom
0xC0000000  ── kernel half, identical in every address space ──
            direct map of physical RAM 0-256 MiB (kernel image at 0xC0100000)
0xD0000000  kernel heap
0xE0000000  kernel thread stacks (16 KiB each, unmapped guard region below)
```

## 4. Design and implementation

### 4.1 Interrupts and exceptions

The assembly stubs give every vector the same frame: a dummy error code
where the CPU doesn't push one, then the vector number, then `pusha` and the
segment registers. `interrupt_dispatch` handles three cases differently:

- Hardware IRQs run with the interrupt depth counter raised, must never
  block, and send the EOI (spurious IRQ 7/15 is detected via the PIC's ISR
  register).
- System calls (`int 0x80`, a DPL-3 gate) run in the calling thread's
  context with interrupts re-enabled, so they can block and be preempted.
- Exceptions: a page fault first goes to the demand-paging handler. A
  fault from ring 3 kills only that process, with exit status 128 + signal
  (139 SIGSEGV, 136 SIGFPE, 132 SIGILL). A fault in ring 0 panics with a
  register dump and a backtrace whose function names come from a symbol
  table the linker embeds in the kernel.

A double fault cannot be handled on the faulting stack: by then the kernel
stack may have overflowed into its guard page. Vector 8 is therefore a task
gate to a second TSS with its own stack. The `crash=stack` boot
option demonstrates this: it reports the faulting `eip`, `esp` and `cr2`
instead of triple-faulting the machine.

### 4.2 Memory management

- Physical frames: a bitmap built from the Multiboot memory map; the
  first MiB and the kernel image are reserved.
- Two-level paging: the page directory plus 4 KiB page tables, with
  map/unmap/translate, address-space creation and teardown, and `invlpg`. The
  kernel half (PDEs 768-1023) uses 256 page tables allocated once in `.bss`
  and shared by every address space, so a kernel mapping created in one
  process is immediately visible in all others with no synchronization.
  Kernel `.text`/`.rodata` are mapped read-only, and CR0.WP enforces that
  even in ring 0.
- Demand paging: the heap (`sbrk`), the main stack and the thread stacks
  are only reserved ranges. The page-fault handler maps a zeroed frame on
  first touch. `memtest 16` shows 2 faults after `malloc(16 MiB)` and 4,101
  once every page has been touched.
- Kernel heap: first-fit over an explicit free list, with a header and
  footer on every block, so `kfree` merges with both neighbors in O(1). It
  grows by mapping new pages, poisons freed memory, detects double frees and
  corruption, and has a full consistency checker (`heap_check`) that the
  tests run.
- Kernel stacks: 16 KiB each in a dedicated region, with the space below
  every stack left unmapped.

### 4.3 Threads, context switching and scheduling

`context_switch(save_esp, new_esp)` pushes the callee-saved registers, swaps
stack pointers and returns on the other thread's stack. A new thread's stack
is pre-built so that this `ret` lands in `thread_start_kernel` or
`thread_start_user`. The user version `iret`s to ring 3 through a hand-built
interrupt frame.

The scheduler is preemptive round-robin with a 10 ms slice. The PIT handler
charges CPU time, wakes sleepers from a sorted sleep queue, and sets
`need_resched`. The tail of `interrupt_dispatch` then calls `schedule()`,
which switches CR3 (when the next thread is in another process) and
`TSS.esp0` before switching stacks. An exiting thread can't free the stack
it is running on, so the thread switched to next frees it.

### 4.4 Synchronization primitives

| Primitive | Implementation notes |
|---|---|
| Spinlock | `xchg`-based test-and-test-and-set. Saves and disables IF (on one CPU that is what makes it safe against IRQ handlers), panics on recursive acquisition, and reports a lock held too long as a deadlock |
| Wait queue | `wait(lock)` enqueues the thread, marks it blocked, releases the condition lock with interrupts still off, then switches. A wakeup can't slip in between, so no wakeups are lost. Supports timeouts and interruptible waits |
| Mutex | Blocking; `unlock` hands ownership directly to the oldest waiter (FIFO), so waiters can't be starved by a thread that grabs the lock first |
| Semaphore | Counting; `post` is IRQ-safe and hands the unit straight to a waiter. The ATA driver uses one to sleep until IRQ 14 |
| Condition variable | Mesa semantics; the mutex is released while the CV's guard is held, so a signal can't be missed |

User programs get the same objects as handles (`sem_*`,
`mutex_*`), and `prodcons`, `philosophers` and `race` are built on them. Pipes
are a bounded buffer protected by a mutex and two condition variables.

### 4.5 Storage: ATA driver, block cache and ext2

The storage stack has three layers:

- ATA: PIO with LBA28. A mutex serializes the bus, and the requesting
  thread sleeps on a semaphore that the IRQ 14 handler posts (with a timeout
  and a polling fallback).
- Block cache: 256 entries, LRU, write-through. The disk image is
  consistent after every operation, so there is nothing to flush at shutdown.
- ext2 (`kernel/fs/ext2.cpp`, 711 lines): superblock and block-group
  descriptor table, block and inode bitmaps, and inode tables (128- or
  256-byte inodes). Block mapping covers direct, single-, double- and
  triple-indirect blocks, allocating on write. It supports read, write and
  append, sparse holes, truncate, create, mkdir, unlink, rmdir and rename
  (rename rewrites `..` and fixes link counts). Directory entries are split
  and merged in place, and directories grow by appending blocks. It
  implements the `filetype` feature and accepts `sparse_super`/`large_file`.
  It clears the htree `INDEX` flag on directories it modifies, which keeps
  `dir_index` images valid. One file-system mutex serializes operations.

### 4.6 Processes and system calls

`process_spawn` loads an ELF32 executable into a fresh page directory,
lays out `argc`/`argv` on the user stack, and passes on (or redirects)
stdin, stdout and stderr. Every system call validates user pointers page by
page: the page must be mapped with user permission (and write permission
for output buffers), or lie in a demand-paged region. Data is then copied
through kernel buffers. The file system and drivers therefore never touch
user memory, and a bad pointer returns `-EFAULT` instead of crashing the
kernel. The usertest checks this with null, kernel, read-only-text and
wild pointers.

A process can have up to 32 threads besides its main thread. `exit` kills the other threads: a
blocked thread is woken from an interruptible wait, a running one dies on
its way back to user space. The last thread to leave releases the files,
handles and user memory. Orphans are re-parented to the kernel, and `kmain`
reaps them.

### 4.7 Toolchain

I wrote these tools to build and test the OS without a cross-compiler:

- `tools/ld.py` (487 lines): a static ELF32 linker. It handles COMDAT
  group deduplication, weak symbols, `R_386_32/PC32/PLT32/16/8`
  relocations, and separate virtual and physical load addresses for the
  higher-half kernel. It embeds a demangled function symbol table, which the
  kernel uses for panic backtraces.
- `tools/mkext2.py` (328 lines): builds an ext2 revision 1 image (sparse
  superblock backups, bitmaps, inode tables, indirect blocks, `lost+found`)
  that passes `e2fsck -f`.
- `tools/run_tests.py`: boots the test kernel with a timeout, reads the
  verdict from QEMU's `isa-debug-exit` device, then runs `e2fsck`.
- `tools/record_demo.py`: produces the recording above. It types on the
  emulated keyboard through the QEMU monitor, captures the VGA screen, and
  includes a pure-Python GIF encoder and decoder. The decoder checks all 744
  frames against the original captures.

## 5. Verification

### 5.1 Automated tests (`make test`)

The kernel boots with `test` on its command line, using a freshly built disk
image. Results from the final build:

| Suite | Test | Time |
|---|---|---|
| core | physical frame allocator | 0 ms |
| core | two-level paging + address spaces | 0 ms |
| core | kernel heap stress + coalescing | 13 ms |
| core | kernel threads create/join | 1 ms |
| core | timer preemption of CPU-bound threads | 30 ms |
| core | thread sleep | 50 ms |
| core | spinlock mutual exclusion | 2 ms |
| core | mutex mutual exclusion (with yields) | 13 ms |
| core | semaphores: bounded buffer 3x3 | 9 ms |
| core | semaphore wait timeout | 30 ms |
| core | condition variable barrier | 1 ms |
| core | kill interrupts a blocked thread | 10 ms |
| ext2 | path normalization | 0 ms |
| ext2 | read small file | 2 ms |
| ext2 | read direct/indirect/double-indirect | 89 ms |
| ext2 | random seeks | 4 ms |
| ext2 | readdir | 0 ms |
| ext2 | error codes | 0 ms |
| ext2 | create/write/overwrite/append/truncate (no leaked blocks or inodes) | 171 ms |
| ext2 | 120 files: directory growth + unlink | 187 ms |
| ext2 | rename files and directories | 7 ms |
| ext2 | 4 threads writing concurrently | 125 ms |
| ext2 | leave files for e2fsck | 3 ms |
| ring 3 | usertest (12 groups: args, malloc, sbrk, files, EFAULT, threads+mutex, semaphores, pipes, spawn/redirect, kill, 7 crash kinds, 6 concurrent processes) | 201 ms |
| ring 3 | 4 prodcons processes x 4 threads | 43 ms |
| ring 3 | dining philosophers (kernel mutexes) | 107 ms |
| ring 3 | race demo: mutex keeps the count exact | 87 ms |
| ring 3 | memtest: 8 MiB heap via demand paging | 20 ms |
| ring 3 | shell pipeline `cat \| grep \| wc > file` | 11 ms |
| accounting | no leaked frames, stacks or processes | 0 ms |
| **total** | **all passed** | **1.2 s** |

The last test checks that, once every process has exited, every physical
frame used by user space has come back to the allocator (the only
difference is memory the kernel heap kept when it grew), that only the
kernel process remains, and that the heap is consistent.

### 5.2 Robustness and compatibility

- File-system interoperability: I ran the full suite successfully on images
  with 2 KiB and 4 KiB blocks, and on an image created by the real `mke2fs`
  (e2fsprogs 1.47.2, with `ext_attr resize_inode dir_index filetype
  sparse_super large_file` and 256-byte inodes). `e2fsck -fn` reports no
  errors on any image after the kernel has modified it.
- Fault injection: the usertest crashes processes in 7 different ways
  (null write, write to its own read-only code, write to kernel memory,
  divide by zero, `ud2`, stack overflow into the guard page, bad syscall
  pointer). Each gets the expected exit status, and the kernel keeps
  running. The `crash=null` and `crash=stack` boot options exercise the
  kernel's panic and double-fault paths.

### 5.3 Demo measurements

These figures come from the recorded session, on QEMU 9.2.0 (released January 28, 2025; TCG
software emulation on Apple Silicon, macOS Sequoia). Timings are emulator timings, not
hardware timings.

| Command | Result |
|---|---|
| `spin A 2 & spin B 2` | Output interleaves `ABAB…`; 285,736 k vs 289,669 k iterations in 2,000 ms each |
| `race 4 30000` | Without a lock: 60,183 (59,817 updates lost, 97 ms). With a mutex: 120,000 exactly (366 ms) |
| `prodcons 2 2 400` | 800 items through an 8-slot buffer, sum 160,400 = expected |
| `memtest 16` | 2 faults after `malloc`, 4,101 after touching every page; free RAM 128,264 → 111,860 KiB |
| `segv null`, `segv divzero` | "page fault at eip=00401e93 addr=00000000" → status 139; "divide error" → status 136 |
| `sysinfo` after 53 s | 107,020 context switches; 4,113 page faults (4,112 demand-paged); 442 sectors read, 38 written, 500 ATA IRQs; block cache 447 hits / 222 misses; kernel heap 320 KiB mapped |

| Preemption | Synchronization |
|---|---|
| ![Preemption](docs/3-preemption.png) | ![Synchronization](docs/4-sync.png) |
| **Paging and fault isolation** | **ext2** |
| ![Paging and faults](docs/5-paging-faults.png) | ![ext2](docs/6-ext2.png) |

## 6. Limitations and future work

- Single processor. Spinlocks also mask interrupts, which is what makes
  them correct on one CPU. SMP would need per-CPU run queues, APIC/IPI
  support and TLB shootdowns.
- Coarse file-system locking. One mutex for all of ext2 is simple and
  deadlock-free but serializes all file I/O. Per-inode locks would allow
  parallelism.
- No journaling or htree. The driver does not journal (ext3) and does
  not maintain htree directory indexes. An unlinked file that is still open
  is not kept alive.
- No `fork`. Processes are created with `spawn` (`posix_spawn`-style).
  `fork` would need copy-on-write.
- PIO only. The disk driver uses PIO mode; DMA would cut CPU usage on
  large transfers.
- Memory limit. The kernel uses physical memory below 256 MiB, the size
  of its direct map.

## 7. Reproducing the results

```bash
make tools # once on Apple Silicon
make test  # tests and e2fsck
make run # try sh /home/demo.sh
make demo-gif # ~80 s
make run APPEND=crash=stack # double-fault demo
```

## 8. Specifications followed

- Intel 64 and IA-32 Architectures Software Developer's Manual, Volume 3A:
  protected mode, paging, interrupts, TSS and task gates.
- Multiboot Specification 0.6.96: kernel header and boot information.
- D. Poirier, *The Second Extended File System: Internal Layout*: ext2
  on-disk format.
- The 8259A PIC, 8254 PIT, 16550 UART, ATA PIO and PS/2 keyboard
  programming interfaces, as documented on the OSDev Wiki.
