/*
 * Multiboot entry point.
 *
 * QEMU (or GRUB) loads the kernel at physical 1 MiB and jumps to _start with
 * paging disabled.  The kernel is linked at 0xC0100000, so until paging is on
 * every absolute address must be converted with V2P().  We build a temporary
 * page directory that maps the first 16 MiB twice -- identity (so the next
 * instruction after enabling paging still exists) and at 0xC0000000 -- then
 * jump to the higher half and call kmain().  The VMM later replaces this
 * directory with the real one.
 */

#define KERNEL_VMA 0xC0000000
#define V2P(x) ((x) - KERNEL_VMA)
#define BOOT_TABLES 4 /* 4 page tables = 16 MiB */

    .set MB_MAGIC, 0x1BADB002
    .set MB_FLAGS, 0x00000003 /* page-aligned modules + memory map */

    .section .multiboot, "a"
    .align 4
    .long MB_MAGIC
    .long MB_FLAGS
    .long -(MB_MAGIC + MB_FLAGS)

    .section .bss
    .align 4096
boot_page_directory:
    .skip 4096
boot_page_tables:
    .skip 4096 * BOOT_TABLES
    .align 16
    .global boot_stack_bottom
boot_stack_bottom:
    .skip 16384
    .global boot_stack_top
boot_stack_top:

    .section .text
    .global _start
    .type _start, @function
_start:
    cli
    cld
    movl %eax, %edi /* multiboot magic */
    movl %ebx, %esi /* physical address of multiboot info */

    /* Start with an identity map. */
    movl $V2P(boot_page_tables), %edx
    xorl %ecx, %ecx
1:  movl %ecx, %eax
    shll $12, %eax
    orl $0x003, %eax /* present | writable */
    movl %eax, (%edx,%ecx,4)
    incl %ecx
    cmpl $(1024 * BOOT_TABLES), %ecx
    jb 1b

    /* Clear the page directory, then install the tables twice. */
    movl $V2P(boot_page_directory), %ebx
    xorl %ecx, %ecx
2:  movl $0, (%ebx,%ecx,4)
    incl %ecx
    cmpl $1024, %ecx
    jb 2b

    xorl %ecx, %ecx
3:  movl %ecx, %eax
    shll $12, %eax
    addl $V2P(boot_page_tables), %eax
    orl $0x003, %eax
    movl %eax, (%ebx,%ecx,4) /* identity map */
    movl %eax, (768 * 4)(%ebx,%ecx,4) /* 0xC0000000 + ... */
    incl %ecx
    cmpl $BOOT_TABLES, %ecx
    jb 3b

    movl %ebx, %cr3
    movl %cr0, %eax
    orl $0x80010000, %eax /* PG | WP */
    movl %eax, %cr0

    movl $higher_half, %eax
    jmp *%eax

higher_half:
    movl $boot_stack_top, %esp /* switch to the high stack */
    xorl %ebp, %ebp /* terminates backtraces */
    pushl %esi
    pushl %edi
    call kmain
4:  cli
    hlt
    jmp 4b
    .size _start, . - _start
