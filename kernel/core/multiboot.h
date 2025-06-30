#pragma once
#include "lib/types.h"

constexpr uint32_t MULTIBOOT_BOOTLOADER_MAGIC = 0x2BADB002;

struct PACKED MultibootInfo {
    uint32_t flags;
    uint32_t mem_lower, mem_upper;
    uint32_t boot_device;
    uint32_t cmdline;
    uint32_t mods_count, mods_addr;
    uint32_t syms[4];
    uint32_t mmap_length, mmap_addr;
    uint32_t drives_length, drives_addr;
    uint32_t config_table;
    uint32_t boot_loader_name;
};

struct PACKED MultibootMmapEntry {
    uint32_t size;  // size of the rest of the entry
    uint64_t addr;
    uint64_t len;
    uint32_t type;  // 1 = available RAM
};

constexpr uint32_t MB_INFO_MEMORY = 1u << 0;
constexpr uint32_t MB_INFO_CMDLINE = 1u << 2;
constexpr uint32_t MB_INFO_MMAP = 1u << 6;
constexpr uint32_t MB_INFO_LOADER_NAME = 1u << 9;
