#pragma once
#include "lib/types.h"
#include "sched/sync.h"

// Write-through cache of file system blocks on an ATA drive with LRU
// replacement.  Writes go to disk immediately, so the on-disk image is always
// consistent after an operation completes (no sync needed at shutdown).
class BlockCache {
public:
    int init(int drive, uint32_t block_size, uint32_t entries);
    uint32_t block_size() const { return block_size_; }

    int read(uint32_t block, void* buf) { return read_part(block, 0, buf, block_size_); }
    int read_part(uint32_t block, uint32_t offset, void* buf, uint32_t n);
    int write(uint32_t block, const void* buf) { return write_part(block, 0, buf, block_size_); }
    int write_part(uint32_t block, uint32_t offset, const void* buf, uint32_t n);
    int zero(uint32_t block);

    uint32_t hits() const { return hits_; }
    uint32_t misses() const { return misses_; }

private:
    struct Entry {
        uint32_t block;
        uint32_t last_use;
        bool valid;
        uint8_t* data;
    };
    Entry* get(uint32_t block, bool load);  // lock held

    Mutex lock_{"bcache"};
    int drive_ = 0;
    uint32_t block_size_ = 0;
    uint32_t sectors_per_block_ = 0;
    Entry* entries_ = nullptr;
    uint32_t count_ = 0;
    uint32_t clock_ = 0;
    uint32_t hits_ = 0, misses_ = 0;
};
