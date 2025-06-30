#pragma once
#include "fs/blockcache.h"
#include "fs/vfs.h"
#include "sched/sync.h"

// On-disk structures (little endian, revision 0/1).
struct PACKED Ext2Superblock {
    uint32_t inodes_count, blocks_count, r_blocks_count, free_blocks_count, free_inodes_count;
    uint32_t first_data_block, log_block_size, log_frag_size, blocks_per_group, frags_per_group;
    uint32_t inodes_per_group, mtime, wtime;
    uint16_t mnt_count, max_mnt_count, magic, state, errors, minor_rev_level;
    uint32_t lastcheck, checkinterval, creator_os, rev_level;
    uint16_t def_resuid, def_resgid;
    uint32_t first_ino;
    uint16_t inode_size, block_group_nr;
    uint32_t feature_compat, feature_incompat, feature_ro_compat;
    uint8_t uuid[16];
    char volume_name[16];
    char last_mounted[64];
    uint32_t algo_bitmap;
    uint8_t padding[1024 - 204];
};
static_assert(sizeof(Ext2Superblock) == 1024);

struct PACKED Ext2GroupDesc {
    uint32_t block_bitmap, inode_bitmap, inode_table;
    uint16_t free_blocks_count, free_inodes_count, used_dirs_count, pad;
    uint32_t reserved[3];
};
static_assert(sizeof(Ext2GroupDesc) == 32);

struct PACKED Ext2Inode {
    uint16_t mode, uid;
    uint32_t size, atime, ctime, mtime, dtime;
    uint16_t gid, links_count;
    uint32_t blocks;  // 512-byte sectors, including indirect blocks
    uint32_t flags, osd1;
    uint32_t block[15];  // 12 direct, single, double, triple indirect
    uint32_t generation, file_acl, size_high, faddr;
    uint8_t osd2[12];
};
static_assert(sizeof(Ext2Inode) == 128);

struct PACKED Ext2DirEntry {
    uint32_t inode;
    uint16_t rec_len;
    uint8_t name_len;
    uint8_t file_type;
    char name[];
};

constexpr uint16_t EXT2_S_IFMT = 0xF000, EXT2_S_IFREG = 0x8000, EXT2_S_IFDIR = 0x4000;
constexpr uint32_t EXT2_ROOT_INO = 2;

// ext2 driver.  Every public operation takes a single file-system mutex
// (coarse-grained but simple and deadlock-free); disk I/O goes through the
// write-through block cache.
class Ext2Fs {
public:
    int mount(int drive);
    uint32_t block_size() const { return bs_; }
    bool read_only() const { return read_only_; }

    int lookup(const char* path, uint32_t* ino);
    int create(const char* path, bool directory, uint16_t perms, uint32_t* ino);
    int unlink(const char* path);
    int rmdir(const char* path);
    int rename(const char* from, const char* to);

    int stat(uint32_t ino, Stat* st);
    ssize_t read(uint32_t ino, uint32_t offset, void* buf, size_t n);
    ssize_t write(uint32_t ino, uint32_t offset, const void* buf, size_t n, bool append, uint32_t* new_offset);
    int truncate(uint32_t ino);
    int readdir(uint32_t ino, uint32_t* pos, DirEntry* out);
    int statfs(FsStats* out);

private:
    int read_inode(uint32_t ino, Ext2Inode* out);
    int write_inode(uint32_t ino, const Ext2Inode* in);
    int bmap(Ext2Inode* in, uint32_t file_block, bool create, bool zero_new, uint32_t* out);
    uint32_t alloc_block(uint32_t group_hint);
    void free_block(uint32_t block);
    uint32_t alloc_inode(uint32_t group_hint, bool directory);
    void free_inode(uint32_t ino, bool directory);
    void free_tree(uint32_t block, int depth);
    void free_all_blocks(Ext2Inode* in);

    int resolve(const char* path, uint32_t* ino);
    int resolve_parent(const char* path, uint32_t* parent, char* name);
    int dir_lookup(uint32_t dir, const char* name, uint32_t* ino, uint8_t* type);
    int dir_add(uint32_t dir, const char* name, uint32_t ino, uint8_t type);
    int dir_remove(uint32_t dir, const char* name);
    int dir_set_dotdot(uint32_t dir, uint32_t parent);
    int dir_is_empty(uint32_t dir);
    ssize_t write_locked(uint32_t ino, Ext2Inode* in, uint32_t offset, const void* buf, size_t n);
    void flush_metadata();
    uint32_t group_of_inode(uint32_t ino) const { return (ino - 1) / sb_.inodes_per_group; }

    Mutex lock_{"ext2"};
    BlockCache cache_;
    Ext2Superblock sb_{};
    Ext2GroupDesc* gdt_ = nullptr;
    uint32_t groups_ = 0;
    uint32_t bs_ = 0;
    uint32_t ptrs_per_block_ = 0;
    uint32_t inode_size_ = 128;
    bool filetype_ = false;
    bool read_only_ = false;
    bool sb_dirty_ = false, gdt_dirty_ = false;
    uint8_t* blockbuf_ = nullptr; // scratch for directory blocks
    uint8_t* bitmapbuf_ = nullptr;  // scratch for allocation bitmaps
};
