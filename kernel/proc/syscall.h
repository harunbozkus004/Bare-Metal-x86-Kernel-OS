#pragma once
#include "lib/types.h"

struct InterruptFrame;

// int $0x80: eax = number, ebx/ecx/edx/esi/edi = arguments, result in eax.
void syscall_dispatch(InterruptFrame* f);
