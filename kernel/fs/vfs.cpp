#include "fs/vfs.h"
#include "drivers/console.h"
#include "fs/ext2.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "sched/sync.h"

namespace {

Ext2Fs* root_fs = nullptr;

// An open ext2 file or directory.
class Ext2File : public File {
public:
    Ext2File(uint32_t ino, bool dir) : ino_(ino), dir_(dir) {}

    ssize_t read(void* buf, size_t n) override {
        if (dir_) return -EISDIR;
        if ((flags & O_ACCMODE) == O_WRONLY) return -EBADF;
        MutexGuard g(pos_lock_);
        ssize_t r = root_fs->read(ino_, pos_, buf, n);
        if (r > 0) pos_ += r;
        return r;
    }

    ssize_t write(const void* buf, size_t n) override {
        if (dir_) return -EISDIR;
        if ((flags & O_ACCMODE) == O_RDONLY) return -EBADF;
        MutexGuard g(pos_lock_);
        uint32_t end = pos_;
        ssize_t r = root_fs->write(ino_, pos_, buf, n, flags & O_APPEND, &end);
        if (r > 0) pos_ = end;
        return r;
    }

    int readdir(DirEntry* out) override {
        if (!dir_) return -ENOTDIR;
        MutexGuard g(pos_lock_);
        return root_fs->readdir(ino_, &pos_, out);
    }

    int64_t seek(int64_t offset, int whence) override {
        MutexGuard g(pos_lock_);
        int64_t base = 0;
        if (whence == SEEK_CUR) base = pos_;
        else if (whence == SEEK_END) {
            Stat st;
            if (int err = root_fs->stat(ino_, &st)) return err;
            base = st.size;
        } else if (whence != SEEK_SET) {
            return -EINVAL;
        }
        int64_t np = base + offset;
        if (np < 0 || np > 0x7FFFFFFF) return -EINVAL;
        pos_ = (uint32_t)np;
        return np;
    }

    int stat(Stat* st) override { return root_fs->stat(ino_, st); }

private:
    uint32_t ino_;
    bool dir_;
    uint32_t pos_ = 0;
    Mutex pos_lock_{"file.pos"};
};

class ConsoleFile : public File {
public:
    ssize_t read(void* buf, size_t n) override { return console_read(static_cast<char*>(buf), n); }
    ssize_t write(const void* buf, size_t n) override {
        console_write(static_cast<const char*>(buf), n);
        return (ssize_t)n;
    }
    int stat(Stat* st) override {
        memset(st, 0, sizeof(*st));
        st->type = FT_CHARDEV;
        st->mode = 0620;
        st->nlink = 1;
        return 0;
    }
};

}  // namespace

// File defaults

ssize_t File::read(void*, size_t) { return -EINVAL; }
ssize_t File::write(const void*, size_t) { return -EINVAL; }
int File::readdir(DirEntry*) { return -ENOTDIR; }
int64_t File::seek(int64_t, int) { return -ESPIPE; }
int File::stat(Stat*) { return -EINVAL; }

void File::unref() {
    if (__atomic_sub_fetch(&refs_, 1, __ATOMIC_SEQ_CST) == 0) delete this;
}

// VFS

int vfs_mount_root() {
    auto* fs = new Ext2Fs();
    int err = fs->mount(0);
    if (err) {
        delete fs;
        return err;
    }
    root_fs = fs;
    return 0;
}

bool vfs_root_mounted() { return root_fs != nullptr; }

void vfs_sync() {
    // The block cache is write-through; nothing is buffered.
}

File* vfs_open(const char* path, int flags, int* err) {
    *err = 0;
    if (!root_fs) {
        *err = -ENOENT;
        return nullptr;
    }
    uint32_t ino;
    int r = root_fs->lookup(path, &ino);
    if (r == -ENOENT && (flags & O_CREAT)) r = root_fs->create(path, false, 0644, &ino);
    if (r) {
        *err = r;
        return nullptr;
    }
    Stat st;
    if ((r = root_fs->stat(ino, &st))) {
        *err = r;
        return nullptr;
    }
    bool dir = st.type == FT_DIRECTORY;
    bool writable = (flags & O_ACCMODE) != O_RDONLY;
    if ((flags & O_DIRECTORY) && !dir) {
        *err = -ENOTDIR;
        return nullptr;
    }
    if (dir && writable) {
        *err = -EISDIR;
        return nullptr;
    }
    if ((flags & O_TRUNC) && writable && (r = root_fs->truncate(ino))) {
        *err = r;
        return nullptr;
    }
    File* f = new Ext2File(ino, dir);
    f->flags = flags;
    return f;
}

int vfs_stat(const char* path, Stat* st) {
    if (!root_fs) return -ENOENT;
    uint32_t ino;
    if (int err = root_fs->lookup(path, &ino)) return err;
    return root_fs->stat(ino, st);
}

int vfs_mkdir(const char* path) {
    if (!root_fs) return -ENOENT;
    return root_fs->create(path, true, 0755, nullptr);
}

int vfs_unlink(const char* path) { return root_fs ? root_fs->unlink(path) : -ENOENT; }
int vfs_rmdir(const char* path) { return root_fs ? root_fs->rmdir(path) : -ENOENT; }
int vfs_rename(const char* from, const char* to) { return root_fs ? root_fs->rename(from, to) : -ENOENT; }
int vfs_statfs(FsStats* out) { return root_fs ? root_fs->statfs(out) : -ENOENT; }

File* console_file_open() { return new ConsoleFile(); }

int path_join(const char* cwd, const char* path, char* out, size_t out_size) {
    if (!path || !*path) return -ENOENT;
    char buf[MAX_PATH_LEN * 2];
    if (path[0] == '/') {
        if (strlcpy(buf, path, sizeof(buf)) >= sizeof(buf)) return -ENAMETOOLONG;
    } else {
        if (snprintf(buf, sizeof(buf), "%s/%s", cwd, path) >= (int)sizeof(buf)) return -ENAMETOOLONG;
    }
    // Normalize component by component into out.
    size_t len = 0;
    out[0] = 0;
    for (char* p = buf; *p;) {
        while (*p == '/') p++;
        if (!*p) break;
        char* start = p;
        while (*p && *p != '/') p++;
        size_t n = p - start;
        if (n == 1 && start[0] == '.') continue;
        if (n == 2 && start[0] == '.' && start[1] == '.') {
            while (len > 0 && out[len - 1] != '/') len--;
            if (len > 0) len--;  // drop the slash too
            out[len] = 0;
            continue;
        }
        if (len + 1 + n + 1 > out_size) return -ENAMETOOLONG;
        out[len++] = '/';
        memcpy(out + len, start, n);
        len += n;
        out[len] = 0;
    }
    if (len == 0) {
        if (out_size < 2) return -ENAMETOOLONG;
        out[0] = '/';
        out[1] = 0;
    }
    return 0;
}
