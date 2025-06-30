#include "fs/blockcache.h"
#include "drivers/ata.h"
#include "lib/string.h"
#include "mm/heap.h"

int BlockCache::init(int drive, uint32_t block_size, uint32_t entries) {
    drive_ = drive;
    block_size_ = block_size;
    sectors_per_block_ = block_size / ATA_SECTOR_SIZE;
    count_ = entries;
    entries_ = static_cast<Entry*>(kzalloc(sizeof(Entry) * entries));
    if (!entries_) return -ENOMEM;
    for (uint32_t i = 0; i < entries; i++) {
        entries_[i].data = static_cast<uint8_t*>(kmalloc(block_size));
        if (!entries_[i].data) return -ENOMEM;
    }
    return 0;
}

BlockCache::Entry* BlockCache::get(uint32_t block, bool load) {
    Entry* victim = nullptr;
    for (uint32_t i = 0; i < count_; i++) {
        Entry& e = entries_[i];
        if (e.valid && e.block == block) {
            e.last_use = ++clock_;
            hits_++;
            return &e;
        }
        if (!victim || !e.valid || (victim->valid && e.last_use < victim->last_use)) victim = &e;
    }
    // Write-through keeps eviction cheap.
    misses_++;
    victim->valid = false;
    if (load && ata_read(drive_, block * sectors_per_block_, sectors_per_block_, victim->data) != 0)
        return nullptr;
    victim->block = block;
    victim->valid = true;
    victim->last_use = ++clock_;
    return victim;
}

int BlockCache::read_part(uint32_t block, uint32_t offset, void* buf, uint32_t n) {
    MutexGuard g(lock_);
    Entry* e = get(block, true);
    if (!e) return -EIO;
    memcpy(buf, e->data + offset, n);
    return 0;
}

int BlockCache::write_part(uint32_t block, uint32_t offset, const void* buf, uint32_t n) {
    MutexGuard g(lock_);
    // Skip the read for a full block.
    Entry* e = get(block, !(offset == 0 && n == block_size_));
    if (!e) return -EIO;
    memcpy(e->data + offset, buf, n);
    if (ata_write(drive_, block * sectors_per_block_, sectors_per_block_, e->data) != 0) {
        e->valid = false;
        return -EIO;
    }
    return 0;
}

int BlockCache::zero(uint32_t block) {
    MutexGuard g(lock_);
    Entry* e = get(block, false);
    if (!e) return -EIO;
    memset(e->data, 0, block_size_);
    if (ata_write(drive_, block * sectors_per_block_, sectors_per_block_, e->data) != 0) {
        e->valid = false;
        return -EIO;
    }
    return 0;
}
