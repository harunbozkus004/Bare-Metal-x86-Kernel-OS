#pragma once
#include "lib/types.h"

extern "C" {
void* memcpy(void* dst, const void* src, size_t n);
void* memmove(void* dst, const void* src, size_t n);
void* memset(void* dst, int c, size_t n);
int memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
size_t strnlen(const char* s, size_t max);
int strcmp(const char* a, const char* b);
int strncmp(const char* a, const char* b, size_t n);
char* strcpy(char* dst, const char* src);
char* strchr(const char* s, int c);
char* strrchr(const char* s, int c);
}

// Copies at most size-1 characters and always NUL-terminates. Returns strlen(src).
size_t strlcpy(char* dst, const char* src, size_t size);
size_t strlcat(char* dst, const char* src, size_t size);
bool str_starts_with(const char* s, const char* prefix);
long strtol(const char* s, const char** end, int base);
