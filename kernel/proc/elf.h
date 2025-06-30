#pragma once
#include "lib/types.h"

// ELF32 executable format (just what the loader needs).
struct PACKED Elf32Header {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct PACKED Elf32ProgramHeader {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
};

constexpr uint16_t ET_EXEC = 2;
constexpr uint16_t EM_386 = 3;
constexpr uint32_t PT_LOAD = 1;
constexpr uint32_t PF_X = 1, PF_W = 2, PF_R = 4;
