#pragma once
#include "lib/types.h"

int vsnprintf(char* buf, size_t size, const char* fmt, va_list ap);
int snprintf(char* buf, size_t size, const char* fmt, ...) PRINTF_FMT(3, 4);

// Formatted output to the console (VGA + serial).
int kprintf(const char* fmt, ...) PRINTF_FMT(1, 2);
int vkprintf(const char* fmt, va_list ap);

// Kernel log line with a subsystem tag: klog("ext2", "mounted %s", name).
void klog(const char* tag, const char* fmt, ...) PRINTF_FMT(2, 3);
