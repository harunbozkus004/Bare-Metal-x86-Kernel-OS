#pragma once
#include "lib/types.h"

// Thin virtual file system layer: an open-file abstraction (File) with
// implementations for ext2 files/directories and the console, plus
// path-based operations that forward to the root ext2 file system.

constexpr size_t MAX_PATH_LEN = 256;

class File {
public:
    virtual ~File() = default;
    virtual ssize_t read(void* buf, size_t n);
    virtual ssize_t write(const void* buf, size_t n);
    // Returns 1 and fills *out for the next entry, 0 at the end, < 0 on error.
    virtual int readdir(DirEntry* out);
    virtual int64_t seek(int64_t offset, int whence);
    virtual int stat(Stat* st);

    void ref() { __atomic_add_fetch(&refs_, 1, __ATOMIC_SEQ_CST); }
    void unref();  // deletes the object when the last reference goes away

    int flags = 0;

private:
    int refs_ = 1;
};

int vfs_mount_root();  // mounts the ext2 file system on ATA drive 0
bool vfs_root_mounted();
void vfs_sync();

File* vfs_open(const char* path, int flags, int* err);
int vfs_stat(const char* path, Stat* st);
int vfs_mkdir(const char* path);
int vfs_unlink(const char* path);
int vfs_rmdir(const char* path);
int vfs_rename(const char* from, const char* to);

File* console_file_open();  // stdin/stdout/stderr

// Builds a normalized absolute path from cwd + path ("." / ".." resolved).
int path_join(const char* cwd, const char* path, char* out, size_t out_size);

struct FsStats {
    uint32_t block_size;
    uint32_t blocks_total, blocks_free;
    uint32_t inodes_total, inodes_free;
    uint32_t cache_hits, cache_misses;
};
int vfs_statfs(FsStats* out);
