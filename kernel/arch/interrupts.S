/*
 * Interrupt entry stubs, GDT reload and the thread context switch.
 *
 * Every vector gets a tiny stub that pushes a uniform frame (dummy error code
 * if the CPU didn't push one, then the vector number) and jumps to
 * isr_common, which saves all registers, switches to kernel data segments and
 * calls interrupt_dispatch(InterruptFrame*).
 */

.macro ISR_NOERR n
    .global isr\n
isr\n:
    pushl $0
    pushl $\n
    jmp isr_common
.endm

.macro ISR_ERR n
    .global isr\n
isr\n:
    pushl $\n
    jmp isr_common
.endm

    .section .text

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31
/* Hardware IRQs 0-15, remapped to vectors 32-47. */
ISR_NOERR 32
ISR_NOERR 33
ISR_NOERR 34
ISR_NOERR 35
ISR_NOERR 36
ISR_NOERR 37
ISR_NOERR 38
ISR_NOERR 39
ISR_NOERR 40
ISR_NOERR 41
ISR_NOERR 42
ISR_NOERR 43
ISR_NOERR 44
ISR_NOERR 45
ISR_NOERR 46
ISR_NOERR 47
/* System call gate (int $0x80). */
ISR_NOERR 128

isr_common:
    pushal
    pushl %ds
    pushl %es
    pushl %fs
    pushl %gs
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    cld
    pushl %esp /* InterruptFrame* */
    call interrupt_dispatch
    addl $4, %esp

    .global interrupt_return
interrupt_return:
    popl %gs
    popl %fs
    popl %es
    popl %ds
    popal
    addl $8, %esp /* vector number + error code */
    iret

/* Table of stub addresses used by idt_init(). */
    .section .rodata
    .align 4
    .global isr_stub_table
isr_stub_table:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .long isr\n
    .endr
    .irp n, 32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    .long isr\n
    .endr
    .global isr_syscall_stub
isr_syscall_stub:
    .long isr128

    .section .text

/* void gdt_flush(GdtPointer*, uint16_t tss_selector) */
    .global gdt_flush
gdt_flush:
    movl 4(%esp), %eax
    lgdt (%eax)
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    ljmp $0x08, $1f
1:  movw 8(%esp), %ax
    ltr %ax
    ret

/*
 * void context_switch(uint32_t* save_esp, uint32_t new_esp)
 *
 * Saves the callee-saved registers on the current stack, stores the stack
 * pointer in *save_esp, switches to new_esp and pops the next thread's
 * registers.  The `ret` returns into wherever that thread last called
 * context_switch -- or into thread_start_* for a brand-new thread.
 */
    .global context_switch
context_switch:
    movl 4(%esp), %eax
    movl 8(%esp), %edx
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl %esp, (%eax)
    movl %edx, %esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret

/* First code run by a new kernel thread. */
    .global thread_start_kernel
thread_start_kernel:
    call thread_bootstrap
    sti
    call thread_run_entry /* never returns */
    ud2

/* First code run by a new user thread: drop to ring 3 via the frame that
 * create_user_thread() built at the top of the kernel stack. */
    .global thread_start_user
thread_start_user:
    call thread_bootstrap
    jmp interrupt_return
