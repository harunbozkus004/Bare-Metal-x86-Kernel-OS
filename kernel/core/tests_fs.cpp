// ext2 / VFS tests.  The disk image built with `mkext2.py --test-files`
// contains /test/{hello.txt,small.bin,medium.bin,large.bin}; the .bin files
// hold a deterministic pattern that crosses direct, single- and
// double-indirect blocks.  After the run, `make test` checks the modified
// image with e2fsck.
#include "arch/pit.h"
#include "fs/vfs.h"
#include "lib/printf.h"
#include "lib/random.h"
#include "lib/string.h"
#include "mm/heap.h"
#include "sched/thread.h"

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            kprintf("\n    \x1b[31mcheck failed:\x1b[0m %s (%s:%d)", #cond, __FILE__, __LINE__); \
            return false;                                                                \
        }                                                                                \
    } while (0)

int run_test_list(const char* group, const void* list, int count);

namespace {

uint8_t pattern(uint32_t i, uint32_t seed) { return (uint8_t)((i ^ (i >> 8) ^ (i >> 16) ^ seed) & 0xFF); }

struct OpenFile {
    File* f = nullptr;
    int err = 0;
    OpenFile(const char* path, int flags) { f = vfs_open(path, flags, &err); }
    ~OpenFile() {
        if (f) f->unref();
    }
};

bool test_read_small() {
    OpenFile of("/test/hello.txt", O_RDONLY);
    CHECK(of.f);
    char buf[64] = {};
    ssize_t n = of.f->read(buf, sizeof(buf) - 1);
    CHECK(n == 32);
    CHECK(strcmp(buf, "Hello from an ext2 file system!\n") == 0);
    CHECK(of.f->read(buf, 10) == 0);  // EOF
    return true;
}

bool verify_pattern_file(const char* path, uint32_t size, uint32_t seed, uint32_t chunk) {
    OpenFile of(path, O_RDONLY);
    CHECK(of.f);
    Stat st;
    CHECK(of.f->stat(&st) == 0 && st.size == size && st.type == FT_REGULAR);
    auto* buf = static_cast<uint8_t*>(kmalloc(chunk));
    uint32_t off = 0;
    bool ok = true;
    while (ok) {
        ssize_t n = of.f->read(buf, chunk);
        if (n <= 0) break;
        for (ssize_t i = 0; i < n && ok; i++) ok = buf[i] == pattern(off + i, seed);
        off += n;
    }
    kfree(buf);
    CHECK(ok);
    CHECK(off == size);
    return true;
}

bool test_read_patterns() {
    CHECK(verify_pattern_file("/test/small.bin", 5000, 1, 777)); // direct blocks
    CHECK(verify_pattern_file("/test/medium.bin", 200 * 1024, 2, 4096)); // single indirect
    CHECK(verify_pattern_file("/test/large.bin", 1100 * 1024, 3, 65536)); // double indirect
    return true;
}

bool test_seek() {
    OpenFile of("/test/large.bin", O_RDONLY);
    CHECK(of.f);
    Random rng(7);
    for (int i = 0; i < 50; i++) {
        uint32_t pos = rng.below(1100 * 1024 - 16);
        CHECK(of.f->seek(pos, SEEK_SET) == pos);
        uint8_t b[16];
        CHECK(of.f->read(b, 16) == 16);
        for (int j = 0; j < 16; j++) CHECK(b[j] == pattern(pos + j, 3));
    }
    CHECK(of.f->seek(-10, SEEK_END) == 1100 * 1024 - 10);
    return true;
}

bool test_readdir() {
    OpenFile of("/test", O_RDONLY | O_DIRECTORY);
    CHECK(of.f);
    DirEntry e;
    int count = 0, files = 0;
    while (of.f->readdir(&e) == 1) {
        count++;
        if (e.type == FT_REGULAR) files++;
    }
    CHECK(count == 6);  // . .. + 4 files
    CHECK(files == 4);
    return true;
}

bool test_errors() {
    int err;
    CHECK(vfs_open("/no/such/file", O_RDONLY, &err) == nullptr && err == -ENOENT);
    CHECK(vfs_open("/test/hello.txt/x", O_RDONLY, &err) == nullptr && err == -ENOTDIR);
    CHECK(vfs_open("/test", O_WRONLY, &err) == nullptr && err == -EISDIR);
    CHECK(vfs_mkdir("/test") == -EEXIST);
    CHECK(vfs_rmdir("/test") == -ENOTEMPTY);
    CHECK(vfs_unlink("/test") == -EISDIR);
    CHECK(vfs_rmdir("/test/hello.txt") == -ENOTDIR);
    return true;
}

bool test_create_write_read() {
    FsStats before;
    CHECK(vfs_statfs(&before) == 0);
    CHECK(vfs_mkdir("/scratch") == 0);
    {
        OpenFile of("/scratch/data.bin", O_RDWR | O_CREAT | O_TRUNC);
        CHECK(of.f);
        // ~300 KiB written in odd-sized pieces: spans direct, single and
        // double indirect blocks (1 KiB blocks).
        auto* buf = static_cast<uint8_t*>(kmalloc(5000));
        uint32_t off = 0, total = 300 * 1024 + 123;
        Random rng(99);
        while (off < total) {
            uint32_t n = min<uint32_t>(1 + rng.below(5000), total - off);
            for (uint32_t i = 0; i < n; i++) buf[i] = pattern(off + i, 9);
            CHECK(of.f->write(buf, n) == (ssize_t)n);
            off += n;
        }
        kfree(buf);
        Stat st;
        CHECK(of.f->stat(&st) == 0 && st.size == total);
    }
    CHECK(verify_pattern_file("/scratch/data.bin", 300 * 1024 + 123, 9, 3000));

    // Overwrite in the middle and append.
    {
        OpenFile of("/scratch/data.bin", O_RDWR);
        CHECK(of.f);
        CHECK(of.f->seek(1000, SEEK_SET) == 1000);
        CHECK(of.f->write("XYZ", 3) == 3);
        OpenFile ap("/scratch/data.bin", O_WRONLY | O_APPEND);
        CHECK(ap.f->write("END", 3) == 3);
        char b[3];
        CHECK(of.f->seek(1000, SEEK_SET) == 1000 && of.f->read(b, 3) == 3 && memcmp(b, "XYZ", 3) == 0);
        CHECK(of.f->seek(-3, SEEK_END) > 0 && of.f->read(b, 3) == 3 && memcmp(b, "END", 3) == 0);
    }
    // O_TRUNC releases the blocks again.
    {
        OpenFile of("/scratch/data.bin", O_WRONLY | O_TRUNC);
        CHECK(of.f);
        Stat st;
        CHECK(of.f->stat(&st) == 0 && st.size == 0 && st.blocks == 0);
    }
    CHECK(vfs_unlink("/scratch/data.bin") == 0);
    CHECK(vfs_rmdir("/scratch") == 0);
    FsStats after;
    CHECK(vfs_statfs(&after) == 0);
    CHECK(after.blocks_free == before.blocks_free); // no leaked blocks
    CHECK(after.inodes_free == before.inodes_free); // no leaked inodes
    return true;
}

bool test_many_files() {
    FsStats before;
    vfs_statfs(&before);
    CHECK(vfs_mkdir("/many") == 0);
    char path[64];
    for (int i = 0; i < 120; i++) {  // forces the directory to grow past one block
        snprintf(path, sizeof(path), "/many/file-with-a-longish-name-%03d.txt", i);
        OpenFile of(path, O_WRONLY | O_CREAT);
        CHECK(of.f);
        CHECK(of.f->write(path, strlen(path)) == (ssize_t)strlen(path));
    }
    Stat st;
    CHECK(vfs_stat("/many", &st) == 0 && st.size > 1024);
    for (int i = 0; i < 120; i += 2) {
        snprintf(path, sizeof(path), "/many/file-with-a-longish-name-%03d.txt", i);
        CHECK(vfs_unlink(path) == 0);
    }
    {
        OpenFile dir("/many", O_RDONLY);
        DirEntry e;
        int n = 0;
        while (dir.f->readdir(&e) == 1) n++;
        CHECK(n == 60 + 2);
    }
    for (int i = 1; i < 120; i += 2) {
        snprintf(path, sizeof(path), "/many/file-with-a-longish-name-%03d.txt", i);
        char buf[64] = {};
        OpenFile of(path, O_RDONLY);
        CHECK(of.f && of.f->read(buf, sizeof(buf)) == (ssize_t)strlen(path) && strcmp(buf, path) == 0);
        CHECK(vfs_unlink(path) == 0);
    }
    CHECK(vfs_rmdir("/many") == 0);
    FsStats after;
    vfs_statfs(&after);
    CHECK(after.blocks_free == before.blocks_free && after.inodes_free == before.inodes_free);
    return true;
}

bool test_rename() {
    CHECK(vfs_mkdir("/a") == 0);
    CHECK(vfs_mkdir("/a/sub") == 0);
    CHECK(vfs_mkdir("/b") == 0);
    {
        OpenFile of("/a/sub/f.txt", O_WRONLY | O_CREAT);
        CHECK(of.f && of.f->write("moved", 5) == 5);
    }
    CHECK(vfs_rename("/a/sub", "/b/sub2") == 0); // directory to another parent
    CHECK(vfs_rename("/b/sub2/f.txt", "/b/g.txt") == 0); // file up one level
    CHECK(vfs_rename("/b", "/b/sub2/inside") == -EINVAL);  // into its own subtree
    Stat st;
    CHECK(vfs_stat("/a/sub", &st) == -ENOENT);
    CHECK(vfs_stat("/b/g.txt", &st) == 0 && st.size == 5);
    CHECK(vfs_stat("/a", &st) == 0 && st.nlink == 2);
    CHECK(vfs_stat("/b", &st) == 0 && st.nlink == 3);
    // ".." of the moved directory points at its new parent.
    char resolved[MAX_PATH_LEN];
    CHECK(path_join("/b/sub2", "../g.txt", resolved, sizeof(resolved)) == 0 && strcmp(resolved, "/b/g.txt") == 0);
    {
        OpenFile d("/b/sub2", O_RDONLY);
        DirEntry e;
        bool found = false;
        uint32_t b_ino = 0;
        Stat bst;
        vfs_stat("/b", &bst);
        b_ino = bst.ino;
        while (d.f->readdir(&e) == 1)
            if (strcmp(e.name, "..") == 0) found = e.ino == b_ino;
        CHECK(found);
    }
    CHECK(vfs_unlink("/b/g.txt") == 0);
    CHECK(vfs_rmdir("/b/sub2") == 0);
    CHECK(vfs_rmdir("/b") == 0);
    CHECK(vfs_rmdir("/a") == 0);
    return true;
}

// Several threads write different files at the same time: exercises the
// ext2 mutex, the block cache mutex and the ATA driver's IRQ semaphore.
struct WriterArgs {
    int id;
    bool ok;
};

void writer_thread(void* p) {
    auto* a = static_cast<WriterArgs*>(p);
    char path[32];
    snprintf(path, sizeof(path), "/conc-%d.bin", a->id);
    int err;
    File* f = vfs_open(path, O_RDWR | O_CREAT | O_TRUNC, &err);
    a->ok = f != nullptr;
    if (!f) return;
    uint8_t buf[700];
    for (uint32_t off = 0; off < 40000; off += sizeof(buf)) {
        for (uint32_t i = 0; i < sizeof(buf); i++) buf[i] = pattern(off + i, a->id);
        if (f->write(buf, sizeof(buf)) != (ssize_t)sizeof(buf)) a->ok = false;
    }
    f->unref();
}

bool test_concurrent_writers() {
    WriterArgs args[4];
    Thread* t[4];
    for (int i = 0; i < 4; i++) {
        args[i] = {10 + i, false};
        t[i] = thread_create("fs-writer", writer_thread, &args[i]);
    }
    for (auto* th : t) thread_join(th);
    for (int i = 0; i < 4; i++) {
        CHECK(args[i].ok);
        char path[32];
        snprintf(path, sizeof(path), "/conc-%d.bin", args[i].id);
        uint32_t size = (40000 / 700 + 1) * 700;
        CHECK(verify_pattern_file(path, size, args[i].id, 1024));
        if (i % 2 == 0) CHECK(vfs_unlink(path) == 0);  // leave two behind for fsck
    }
    return true;
}

bool test_leave_files() {
    // Left on the disk on purpose so e2fsck validates a modified image.
    CHECK(vfs_mkdir("/test/kernel-made") == 0);
    OpenFile of("/test/kernel-made/note.txt", O_WRONLY | O_CREAT | O_TRUNC);
    CHECK(of.f);
    const char* msg = "written by the x86 OS ext2 driver during `make test`\n";
    CHECK(of.f->write(msg, strlen(msg)) == (ssize_t)strlen(msg));
    return true;
}

bool test_paths() {
    char out[MAX_PATH_LEN];
    CHECK(path_join("/usr/bin", "../lib/./x", out, sizeof(out)) == 0 && strcmp(out, "/usr/lib/x") == 0);
    CHECK(path_join("/", "..", out, sizeof(out)) == 0 && strcmp(out, "/") == 0);
    CHECK(path_join("/a", "/b//c/", out, sizeof(out)) == 0 && strcmp(out, "/b/c") == 0);
    return true;
}

struct TestCase {
    const char* name;
    bool (*fn)();
};

const TestCase fs_tests[] = {
    {"path normalization", test_paths},
    {"read small file", test_read_small},
    {"read direct/indirect/double-indirect", test_read_patterns},
    {"random seeks", test_seek},
    {"readdir", test_readdir},
    {"error codes", test_errors},
    {"create/write/overwrite/append/truncate", test_create_write_read},
    {"120 files: directory growth + unlink", test_many_files},
    {"rename files and directories", test_rename},
    {"4 threads writing concurrently", test_concurrent_writers},
    {"leave files for e2fsck", test_leave_files},
};

}  // namespace

int run_fs_tests() {
    if (!vfs_root_mounted()) {
        kprintf("\x1b[33mskipping file system tests: no disk\x1b[0m\n");
        return 1;
    }
    return run_test_list("ext2 file system", fs_tests, ARRAY_SIZE(fs_tests));
}
