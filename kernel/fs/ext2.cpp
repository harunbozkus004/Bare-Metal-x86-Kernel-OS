#include "fs/ext2.h"
#include "drivers/ata.h"
#include "drivers/rtc.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "mm/heap.h"

namespace {

constexpr uint16_t EXT2_MAGIC = 0xEF53;
constexpr uint32_t INCOMPAT_FILETYPE = 0x0002;
constexpr uint32_t RO_COMPAT_SPARSE_SUPER = 0x0001;
constexpr uint32_t RO_COMPAT_LARGE_FILE = 0x0002;
constexpr uint32_t EXT2_INDEX_FL = 0x00001000;  // hashed directory (htree)
constexpr uint8_t DT_REG = 1, DT_DIR = 2;
constexpr size_t NAME_MAX = 255;

inline uint32_t rec_size(uint32_t name_len) { return (8 + name_len + 3) & ~3u; }
inline bool is_dir(const Ext2Inode& in) { return (in.mode & EXT2_S_IFMT) == EXT2_S_IFDIR; }

FileType to_file_type(const Ext2Inode& in) {
    switch (in.mode & EXT2_S_IFMT) {
    case EXT2_S_IFREG: return FT_REGULAR;
    case EXT2_S_IFDIR: return FT_DIRECTORY;
    default: return FT_UNKNOWN;
    }
}

// Split "/a/b/c" into parent "/a/b" handling and last component "c".
const char* last_component(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

}  // namespace

// mount

int Ext2Fs::mount(int drive) {
    if (!ata_present(drive)) return -ENOENT;
    // The superblock is always 1024 bytes at byte offset 1024.
    if (ata_read(drive, 2, 2, &sb_) != 0) return -EIO;
    if (sb_.magic != EXT2_MAGIC) return -EINVAL;
    if (sb_.rev_level >= 1) {
        if (sb_.feature_incompat & ~INCOMPAT_FILETYPE) {
            klog("ext2", "unsupported incompatible features %x", sb_.feature_incompat);
            return -EINVAL;
        }
        if (sb_.feature_ro_compat & ~(RO_COMPAT_SPARSE_SUPER | RO_COMPAT_LARGE_FILE)) read_only_ = true;
        inode_size_ = sb_.inode_size;
        filetype_ = sb_.feature_incompat & INCOMPAT_FILETYPE;
    }
    bs_ = 1024u << sb_.log_block_size;
    ptrs_per_block_ = bs_ / 4;
    groups_ = div_round_up(sb_.blocks_count - sb_.first_data_block, sb_.blocks_per_group);
    int err = cache_.init(drive, bs_, 256);
    if (err) return err;
    blockbuf_ = static_cast<uint8_t*>(kmalloc(bs_));
    bitmapbuf_ = static_cast<uint8_t*>(kmalloc(bs_));
    uint32_t gdt_bytes = groups_ * sizeof(Ext2GroupDesc);
    uint32_t gdt_blocks = div_round_up(gdt_bytes, bs_);
    gdt_ = static_cast<Ext2GroupDesc*>(kmalloc(gdt_blocks * bs_));
    if (!blockbuf_ || !bitmapbuf_ || !gdt_) return -ENOMEM;
    for (uint32_t i = 0; i < gdt_blocks; i++)
        if (cache_.read(sb_.first_data_block + 1 + i, reinterpret_cast<uint8_t*>(gdt_) + i * bs_)) return -EIO;

    char label[17] = {};
    memcpy(label, sb_.volume_name, 16);
    klog("ext2", "mounted \"%s\": %u-byte blocks, %u block groups%s", label, bs_, groups_,
         read_only_ ? " (read-only)" : "");
    klog("ext2", "%u/%u blocks and %u/%u inodes free", sb_.free_blocks_count, sb_.blocks_count,
         sb_.free_inodes_count, sb_.inodes_count);
    return 0;
}

void Ext2Fs::flush_metadata() {
    if (sb_dirty_) {
        sb_.wtime = time_now();
        cache_.write_part(1024 / bs_, 1024 % bs_, &sb_, sizeof(sb_));
        sb_dirty_ = false;
    }
    if (gdt_dirty_) {
        uint32_t gdt_blocks = div_round_up<uint32_t>(groups_ * sizeof(Ext2GroupDesc), bs_);
        for (uint32_t i = 0; i < gdt_blocks; i++)
            cache_.write(sb_.first_data_block + 1 + i, reinterpret_cast<uint8_t*>(gdt_) + i * bs_);
        gdt_dirty_ = false;
    }
}

// inodes

int Ext2Fs::read_inode(uint32_t ino, Ext2Inode* out) {
    if (ino == 0 || ino > sb_.inodes_count) return -EINVAL;
    uint32_t group = group_of_inode(ino), index = (ino - 1) % sb_.inodes_per_group;
    uint32_t byte = index * inode_size_;
    return cache_.read_part(gdt_[group].inode_table + byte / bs_, byte % bs_, out, sizeof(*out));
}

int Ext2Fs::write_inode(uint32_t ino, const Ext2Inode* in) {
    if (ino == 0 || ino > sb_.inodes_count) return -EINVAL;
    uint32_t group = group_of_inode(ino), index = (ino - 1) % sb_.inodes_per_group;
    uint32_t byte = index * inode_size_;
    return cache_.write_part(gdt_[group].inode_table + byte / bs_, byte % bs_, in, sizeof(*in));
}

// allocation

uint32_t Ext2Fs::alloc_block(uint32_t hint) {
    if (sb_.free_blocks_count == 0) return 0;
    for (uint32_t n = 0; n < groups_; n++) {
        uint32_t g = (hint + n) % groups_;
        if (gdt_[g].free_blocks_count == 0) continue;
        if (cache_.read(gdt_[g].block_bitmap, bitmapbuf_)) return 0;
        uint32_t first = sb_.first_data_block + g * sb_.blocks_per_group;
        uint32_t count = min(sb_.blocks_per_group, sb_.blocks_count - first);
        for (uint32_t i = 0; i < count; i++) {
            if (bitmapbuf_[i / 8] & (1 << (i % 8))) continue;
            bitmapbuf_[i / 8] |= 1 << (i % 8);
            cache_.write_part(gdt_[g].block_bitmap, i / 8, &bitmapbuf_[i / 8], 1);
            gdt_[g].free_blocks_count--;
            sb_.free_blocks_count--;
            gdt_dirty_ = sb_dirty_ = true;
            return first + i;
        }
    }
    return 0;
}

void Ext2Fs::free_block(uint32_t block) {
    uint32_t rel = block - sb_.first_data_block;
    uint32_t g = rel / sb_.blocks_per_group, i = rel % sb_.blocks_per_group;
    uint8_t byte;
    cache_.read_part(gdt_[g].block_bitmap, i / 8, &byte, 1);
    if (!(byte & (1 << (i % 8)))) {
        klog("ext2", "warning: freeing free block %u", block);
        return;
    }
    byte &= ~(1 << (i % 8));
    cache_.write_part(gdt_[g].block_bitmap, i / 8, &byte, 1);
    gdt_[g].free_blocks_count++;
    sb_.free_blocks_count++;
    gdt_dirty_ = sb_dirty_ = true;
}

uint32_t Ext2Fs::alloc_inode(uint32_t hint, bool directory) {
    if (sb_.free_inodes_count == 0) return 0;
    for (uint32_t n = 0; n < groups_; n++) {
        uint32_t g = (hint + n) % groups_;
        if (gdt_[g].free_inodes_count == 0) continue;
        if (cache_.read(gdt_[g].inode_bitmap, bitmapbuf_)) return 0;
        for (uint32_t i = 0; i < sb_.inodes_per_group; i++) {
            uint32_t ino = g * sb_.inodes_per_group + i + 1;
            if (ino < sb_.first_ino || (bitmapbuf_[i / 8] & (1 << (i % 8)))) continue;
            bitmapbuf_[i / 8] |= 1 << (i % 8);
            cache_.write_part(gdt_[g].inode_bitmap, i / 8, &bitmapbuf_[i / 8], 1);
            gdt_[g].free_inodes_count--;
            if (directory) gdt_[g].used_dirs_count++;
            sb_.free_inodes_count--;
            gdt_dirty_ = sb_dirty_ = true;
            return ino;
        }
    }
    return 0;
}

void Ext2Fs::free_inode(uint32_t ino, bool directory) {
    uint32_t g = group_of_inode(ino), i = (ino - 1) % sb_.inodes_per_group;
    uint8_t byte;
    cache_.read_part(gdt_[g].inode_bitmap, i / 8, &byte, 1);
    byte &= ~(1 << (i % 8));
    cache_.write_part(gdt_[g].inode_bitmap, i / 8, &byte, 1);
    gdt_[g].free_inodes_count++;
    if (directory) gdt_[g].used_dirs_count--;
    sb_.free_inodes_count++;
    gdt_dirty_ = sb_dirty_ = true;
    Ext2Inode dead{};
    dead.dtime = time_now();
    write_inode(ino, &dead);
}

// Map a file-relative block to a disk block, walking (and optionally
// allocating) the direct / single / double / triple indirect pointers.
int Ext2Fs::bmap(Ext2Inode* in, uint32_t fb, bool create, bool zero_new, uint32_t* out) {
    const uint32_t ppb = ptrs_per_block_;
    const uint32_t sectors = bs_ / 512;
    uint32_t idx[3];
    int depth;
    uint32_t* root;
    if (fb < 12) {
        depth = 0;
        root = &in->block[fb];
    } else if ((fb -= 12) < ppb) {
        depth = 1;
        root = &in->block[12];
        idx[0] = fb;
    } else if ((fb -= ppb) < ppb * ppb) {
        depth = 2;
        root = &in->block[13];
        idx[0] = fb / ppb;
        idx[1] = fb % ppb;
    } else {
        fb -= ppb * ppb;
        if (fb / ppb / ppb >= ppb) return -EFBIG;
        depth = 3;
        root = &in->block[14];
        idx[0] = fb / (ppb * ppb);
        idx[1] = (fb / ppb) % ppb;
        idx[2] = fb % ppb;
    }
    uint32_t group_hint = 0;
    uint32_t cur = *root;
    if (!cur) {
        if (!create) {
            *out = 0;
            return 0;
        }
        cur = alloc_block(group_hint);
        if (!cur) return -ENOSPC;
        if ((depth > 0 || zero_new) && cache_.zero(cur)) return -EIO;
        *root = cur;
        in->blocks += sectors;
    }
    for (int level = 0; level < depth; level++) {
        uint32_t next;
        if (cache_.read_part(cur, idx[level] * 4, &next, 4)) return -EIO;
        if (!next) {
            if (!create) {
                *out = 0;
                return 0;
            }
            next = alloc_block(group_hint);
            if (!next) return -ENOSPC;
            bool is_data = level == depth - 1;
            if ((!is_data || zero_new) && cache_.zero(next)) return -EIO;
            in->blocks += sectors;
            if (cache_.write_part(cur, idx[level] * 4, &next, 4)) return -EIO;
        }
        cur = next;
    }
    *out = cur;
    return 0;
}

void Ext2Fs::free_tree(uint32_t block, int depth) {
    if (depth > 0) {
        auto* ptrs = static_cast<uint32_t*>(kmalloc(bs_));
        if (ptrs && cache_.read(block, ptrs) == 0) {
            for (uint32_t i = 0; i < ptrs_per_block_; i++)
                if (ptrs[i]) free_tree(ptrs[i], depth - 1);
        }
        kfree(ptrs);
    }
    free_block(block);
}

void Ext2Fs::free_all_blocks(Ext2Inode* in) {
    for (int i = 0; i < 15; i++) {
        if (in->block[i]) free_tree(in->block[i], i < 12 ? 0 : i - 11);
        in->block[i] = 0;
    }
    in->blocks = 0;
    in->size = 0;
}

// directories

int Ext2Fs::dir_lookup(uint32_t dir, const char* name, uint32_t* ino, uint8_t* type) {
    Ext2Inode d;
    if (int err = read_inode(dir, &d)) return err;
    if (!is_dir(d)) return -ENOTDIR;
    size_t len = strlen(name);
    for (uint32_t fb = 0; fb * bs_ < d.size; fb++) {
        uint32_t b;
        if (bmap(&d, fb, false, false, &b) || !b) continue;
        if (cache_.read(b, blockbuf_)) return -EIO;
        for (uint32_t off = 0; off < bs_;) {
            auto* e = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + off);
            if (e->rec_len < 8 || off + e->rec_len > bs_) return -EIO;
            if (e->inode && e->name_len == len && memcmp(e->name, name, len) == 0) {
                *ino = e->inode;
                if (type) *type = e->file_type;
                return 0;
            }
            off += e->rec_len;
        }
    }
    return -ENOENT;
}

int Ext2Fs::dir_add(uint32_t dir, const char* name, uint32_t ino, uint8_t type) {
    Ext2Inode d;
    if (int err = read_inode(dir, &d)) return err;
    size_t len = strlen(name);
    uint32_t need = rec_size(len);
    if (!filetype_) type = 0;
    auto place = [&](uint8_t* buf, uint32_t off, uint32_t rec_len) {
        auto* e = reinterpret_cast<Ext2DirEntry*>(buf + off);
        e->inode = ino;
        e->rec_len = (uint16_t)rec_len;
        e->name_len = (uint8_t)len;
        e->file_type = type;
        memcpy(e->name, name, len);
    };
    uint32_t nblocks = d.size / bs_;
    for (uint32_t fb = 0; fb < nblocks; fb++) {
        uint32_t b;
        if (bmap(&d, fb, false, false, &b) || !b) continue;
        if (cache_.read(b, blockbuf_)) return -EIO;
        for (uint32_t off = 0; off < bs_;) {
            auto* e = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + off);
            if (e->rec_len < 8 || off + e->rec_len > bs_) return -EIO;
            uint32_t used = e->inode ? rec_size(e->name_len) : 0;
            if (e->rec_len - used >= need) {
                uint32_t rec = e->rec_len;
                if (e->inode) {  // split the entry's slack space
                    e->rec_len = (uint16_t)used;
                    place(blockbuf_, off + used, rec - used);
                } else {
                    place(blockbuf_, off, rec);
                }
                if (cache_.write(b, blockbuf_)) return -EIO;
                d.mtime = d.ctime = time_now();
                d.flags &= ~EXT2_INDEX_FL;  // we don't maintain htree indexes
                return write_inode(dir, &d);
            }
            off += e->rec_len;
        }
    }
    // No room: grow the directory by one block.
    uint32_t b;
    if (int err = bmap(&d, nblocks, true, true, &b)) return err;
    memset(blockbuf_, 0, bs_);
    place(blockbuf_, 0, bs_);
    if (cache_.write(b, blockbuf_)) return -EIO;
    d.size += bs_;
    d.mtime = d.ctime = time_now();
    d.flags &= ~EXT2_INDEX_FL;
    return write_inode(dir, &d);
}

int Ext2Fs::dir_remove(uint32_t dir, const char* name) {
    Ext2Inode d;
    if (int err = read_inode(dir, &d)) return err;
    size_t len = strlen(name);
    for (uint32_t fb = 0; fb * bs_ < d.size; fb++) {
        uint32_t b;
        if (bmap(&d, fb, false, false, &b) || !b) continue;
        if (cache_.read(b, blockbuf_)) return -EIO;
        Ext2DirEntry* prev = nullptr;
        for (uint32_t off = 0; off < bs_;) {
            auto* e = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + off);
            if (e->rec_len < 8 || off + e->rec_len > bs_) return -EIO;
            if (e->inode && e->name_len == len && memcmp(e->name, name, len) == 0) {
                if (prev) prev->rec_len += e->rec_len;  // merge into previous entry
                else e->inode = 0; // first in block: mark unused
                if (cache_.write(b, blockbuf_)) return -EIO;
                d.mtime = d.ctime = time_now();
                d.flags &= ~EXT2_INDEX_FL;
                return write_inode(dir, &d);
            }
            prev = e;
            off += e->rec_len;
        }
    }
    return -ENOENT;
}

int Ext2Fs::dir_set_dotdot(uint32_t dir, uint32_t parent) {
    Ext2Inode d;
    if (int err = read_inode(dir, &d)) return err;
    uint32_t b;
    if (bmap(&d, 0, false, false, &b) || !b) return -EIO;
    if (cache_.read(b, blockbuf_)) return -EIO;
    auto* dot = reinterpret_cast<Ext2DirEntry*>(blockbuf_);
    auto* dotdot = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + dot->rec_len);
    if (dotdot->name_len != 2 || memcmp(dotdot->name, "..", 2) != 0) return -EIO;
    dotdot->inode = parent;
    return cache_.write(b, blockbuf_);
}

int Ext2Fs::dir_is_empty(uint32_t dir) {
    Ext2Inode d;
    if (int err = read_inode(dir, &d)) return err;
    for (uint32_t fb = 0; fb * bs_ < d.size; fb++) {
        uint32_t b;
        if (bmap(&d, fb, false, false, &b) || !b) continue;
        if (cache_.read(b, blockbuf_)) return -EIO;
        for (uint32_t off = 0; off < bs_;) {
            auto* e = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + off);
            if (e->rec_len < 8) return -EIO;
            bool dot = (e->name_len == 1 && e->name[0] == '.') ||
                       (e->name_len == 2 && e->name[0] == '.' && e->name[1] == '.');
            if (e->inode && !dot) return 0;
            off += e->rec_len;
        }
    }
    return 1;
}

// paths

int Ext2Fs::resolve(const char* path, uint32_t* out) {
    if (path[0] != '/') return -EINVAL;
    uint32_t ino = EXT2_ROOT_INO;
    char name[NAME_MAX + 1];
    for (const char* p = path; *p;) {
        while (*p == '/') p++;
        if (!*p) break;
        size_t n = 0;
        while (p[n] && p[n] != '/') n++;
        if (n > NAME_MAX) return -ENAMETOOLONG;
        memcpy(name, p, n);
        name[n] = 0;
        p += n;
        uint32_t next;
        if (int err = dir_lookup(ino, name, &next, nullptr)) return err;
        ino = next;
    }
    *out = ino;
    return 0;
}

int Ext2Fs::resolve_parent(const char* path, uint32_t* parent, char* name) {
    const char* last = last_component(path);
    size_t n = strlen(last);
    if (n == 0 || strcmp(last, ".") == 0 || strcmp(last, "..") == 0) return -EINVAL;
    if (n > NAME_MAX) return -ENAMETOOLONG;
    strlcpy(name, last, NAME_MAX + 1);
    char dir[MAX_PATH_LEN];
    size_t dlen = last - path;
    if (dlen >= sizeof(dir)) return -ENAMETOOLONG;
    memcpy(dir, path, dlen);
    dir[dlen] = 0;
    if (dlen == 0) strlcpy(dir, "/", sizeof(dir));
    if (int err = resolve(dir, parent)) return err;
    Ext2Inode p;
    if (int err = read_inode(*parent, &p)) return err;
    return is_dir(p) ? 0 : -ENOTDIR;
}

// public: paths

int Ext2Fs::lookup(const char* path, uint32_t* ino) {
    MutexGuard g(lock_);
    return resolve(path, ino);
}

int Ext2Fs::create(const char* path, bool directory, uint16_t perms, uint32_t* out) {
    MutexGuard g(lock_);
    if (read_only_) return -EROFS;
    uint32_t parent, existing;
    char name[NAME_MAX + 1];
    if (int err = resolve_parent(path, &parent, name)) return err;
    if (dir_lookup(parent, name, &existing, nullptr) == 0) return -EEXIST;

    uint32_t ino = alloc_inode(group_of_inode(parent), directory);
    if (!ino) return -ENOSPC;
    Ext2Inode in{};
    uint32_t now = time_now();
    in.mode = (directory ? EXT2_S_IFDIR : EXT2_S_IFREG) | (perms & 0x1FF);
    in.atime = in.ctime = in.mtime = now;
    in.links_count = directory ? 2 : 1;
    if (directory) {
        uint32_t b;
        if (int err = bmap(&in, 0, true, true, &b)) {
            free_inode(ino, true);
            flush_metadata();
            return err;
        }
        memset(blockbuf_, 0, bs_);
        auto* dot = reinterpret_cast<Ext2DirEntry*>(blockbuf_);
        dot->inode = ino;
        dot->rec_len = 12;
        dot->name_len = 1;
        dot->file_type = filetype_ ? DT_DIR : 0;
        dot->name[0] = '.';
        auto* dotdot = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + 12);
        dotdot->inode = parent;
        dotdot->rec_len = (uint16_t)(bs_ - 12);
        dotdot->name_len = 2;
        dotdot->file_type = filetype_ ? DT_DIR : 0;
        dotdot->name[0] = dotdot->name[1] = '.';
        cache_.write(b, blockbuf_);
        in.size = bs_;
        Ext2Inode p;
        read_inode(parent, &p);
        p.links_count++;
        write_inode(parent, &p);
    }
    write_inode(ino, &in);
    int err = dir_add(parent, name, ino, directory ? DT_DIR : DT_REG);
    if (err) {
        free_all_blocks(&in);
        free_inode(ino, directory);
        if (directory) {
            Ext2Inode p;
            read_inode(parent, &p);
            p.links_count--;
            write_inode(parent, &p);
        }
    } else if (out) {
        *out = ino;
    }
    flush_metadata();
    return err;
}

int Ext2Fs::unlink(const char* path) {
    MutexGuard g(lock_);
    if (read_only_) return -EROFS;
    uint32_t parent, ino;
    char name[NAME_MAX + 1];
    if (int err = resolve_parent(path, &parent, name)) return err;
    if (int err = dir_lookup(parent, name, &ino, nullptr)) return err;
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    if (is_dir(in)) return -EISDIR;
    if (int err = dir_remove(parent, name)) return err;
    if (--in.links_count == 0) {
        free_all_blocks(&in);
        free_inode(ino, false);
    } else {
        in.ctime = time_now();
        write_inode(ino, &in);
    }
    flush_metadata();
    return 0;
}

int Ext2Fs::rmdir(const char* path) {
    MutexGuard g(lock_);
    if (read_only_) return -EROFS;
    uint32_t parent, ino;
    char name[NAME_MAX + 1];
    if (int err = resolve_parent(path, &parent, name)) return err;
    if (int err = dir_lookup(parent, name, &ino, nullptr)) return err;
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    if (!is_dir(in)) return -ENOTDIR;
    int empty = dir_is_empty(ino);
    if (empty < 0) return empty;
    if (!empty) return -ENOTEMPTY;
    if (int err = dir_remove(parent, name)) return err;
    free_all_blocks(&in);
    free_inode(ino, true);
    Ext2Inode p;
    read_inode(parent, &p);
    p.links_count--;
    write_inode(parent, &p);
    flush_metadata();
    return 0;
}

int Ext2Fs::rename(const char* from, const char* to) {
    MutexGuard g(lock_);
    if (read_only_) return -EROFS;
    size_t flen = strlen(from);
    // Moving a directory into its own subtree would disconnect it.
    if (strncmp(to, from, flen) == 0 && to[flen] == '/') return -EINVAL;
    uint32_t src_parent, dst_parent, ino, existing;
    char src_name[NAME_MAX + 1], dst_name[NAME_MAX + 1];
    if (int err = resolve_parent(from, &src_parent, src_name)) return err;
    if (int err = resolve_parent(to, &dst_parent, dst_name)) return err;
    uint8_t type = 0;
    if (int err = dir_lookup(src_parent, src_name, &ino, &type)) return err;
    if (dir_lookup(dst_parent, dst_name, &existing, nullptr) == 0) return -EEXIST;
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    if (int err = dir_add(dst_parent, dst_name, ino, is_dir(in) ? DT_DIR : DT_REG)) return err;
    if (int err = dir_remove(src_parent, src_name)) return err;
    if (is_dir(in) && src_parent != dst_parent) {
        dir_set_dotdot(ino, dst_parent);
        Ext2Inode p;
        read_inode(src_parent, &p);
        p.links_count--;
        write_inode(src_parent, &p);
        read_inode(dst_parent, &p);
        p.links_count++;
        write_inode(dst_parent, &p);
    }
    flush_metadata();
    return 0;
}

// public: inodes

int Ext2Fs::stat(uint32_t ino, Stat* st) {
    MutexGuard g(lock_);
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    st->ino = ino;
    st->type = to_file_type(in);
    st->mode = in.mode & 0xFFF;
    st->size = in.size;
    st->nlink = in.links_count;
    st->blocks = in.blocks;
    st->mtime = in.mtime;
    return 0;
}

ssize_t Ext2Fs::read(uint32_t ino, uint32_t offset, void* buf, size_t n) {
    MutexGuard g(lock_);
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    if (offset >= in.size) return 0;
    n = min<size_t>(n, in.size - offset);
    auto* out = static_cast<uint8_t*>(buf);
    size_t done = 0;
    while (done < n) {
        uint32_t pos = offset + done;
        uint32_t fb = pos / bs_, boff = pos % bs_;
        uint32_t chunk = min<uint32_t>(bs_ - boff, n - done);
        uint32_t b;
        if (int err = bmap(&in, fb, false, false, &b)) return done ? (ssize_t)done : err;
        if (!b) memset(out + done, 0, chunk);  // hole
        else if (cache_.read_part(b, boff, out + done, chunk)) return done ? (ssize_t)done : -EIO;
        done += chunk;
    }
    return (ssize_t)done;
}

ssize_t Ext2Fs::write_locked(uint32_t ino, Ext2Inode* in, uint32_t offset, const void* buf, size_t n) {
    auto* src = static_cast<const uint8_t*>(buf);
    size_t done = 0;
    int err = 0;
    while (done < n) {
        uint32_t pos = offset + done;
        uint32_t fb = pos / bs_, boff = pos % bs_;
        uint32_t chunk = min<uint32_t>(bs_ - boff, n - done);
        bool whole = boff == 0 && chunk == bs_;
        uint32_t b;
        if ((err = bmap(in, fb, true, !whole, &b))) break;
        if ((err = cache_.write_part(b, boff, src + done, chunk))) break;
        done += chunk;
    }
    if (offset + done > in->size) in->size = offset + done;
    if (done) in->mtime = in->ctime = time_now();
    write_inode(ino, in);
    flush_metadata();
    return done ? (ssize_t)done : err;
}

ssize_t Ext2Fs::write(uint32_t ino, uint32_t offset, const void* buf, size_t n, bool append,
                      uint32_t* new_offset) {
    MutexGuard g(lock_);
    if (read_only_) return -EROFS;
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    if (is_dir(in)) return -EISDIR;
    if (append) offset = in.size;
    if ((uint64_t)offset + n > 0x7FFFFFFF) return -EFBIG;
    ssize_t r = write_locked(ino, &in, offset, buf, n);
    if (r > 0 && new_offset) *new_offset = offset + r;
    return r;
}

int Ext2Fs::truncate(uint32_t ino) {
    MutexGuard g(lock_);
    if (read_only_) return -EROFS;
    Ext2Inode in;
    if (int err = read_inode(ino, &in)) return err;
    if (is_dir(in)) return -EISDIR;
    free_all_blocks(&in);
    in.mtime = in.ctime = time_now();
    write_inode(ino, &in);
    flush_metadata();
    return 0;
}

int Ext2Fs::readdir(uint32_t ino, uint32_t* pos, DirEntry* out) {
    MutexGuard g(lock_);
    Ext2Inode d;
    if (int err = read_inode(ino, &d)) return err;
    if (!is_dir(d)) return -ENOTDIR;
    while (*pos < d.size) {
        uint32_t fb = *pos / bs_, off = *pos % bs_;
        uint32_t b;
        if (bmap(&d, fb, false, false, &b) || !b) {
            *pos = (fb + 1) * bs_;
            continue;
        }
        if (cache_.read(b, blockbuf_)) return -EIO;
        auto* e = reinterpret_cast<Ext2DirEntry*>(blockbuf_ + off);
        if (e->rec_len < 8 || off + e->rec_len > bs_) return -EIO;
        *pos += e->rec_len;
        if (!e->inode) continue;
        out->ino = e->inode;
        memcpy(out->name, e->name, e->name_len);
        out->name[e->name_len] = 0;
        if (filetype_ && e->file_type) {
            out->type = e->file_type == DT_DIR ? FT_DIRECTORY : e->file_type == DT_REG ? FT_REGULAR : FT_UNKNOWN;
        } else {
            Ext2Inode child;
            out->type = read_inode(e->inode, &child) == 0 ? to_file_type(child) : FT_UNKNOWN;
        }
        return 1;
    }
    return 0;
}

int Ext2Fs::statfs(FsStats* out) {
    MutexGuard g(lock_);
    out->block_size = bs_;
    out->blocks_total = sb_.blocks_count;
    out->blocks_free = sb_.free_blocks_count;
    out->inodes_total = sb_.inodes_count;
    out->inodes_free = sb_.free_inodes_count;
    out->cache_hits = cache_.hits();
    out->cache_misses = cache_.misses();
    return 0;
}
