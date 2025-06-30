#include "fs/pipe.h"
#include "lib/string.h"
#include "sched/sync.h"

namespace {

// Both pipe ends share this buffer.
struct PipeBuffer {
    static constexpr uint32_t SIZE = 4096;
    Mutex lock{"pipe"};
    CondVar can_read, can_write;
    char data[SIZE];
    uint32_t head = 0, count = 0;
    int readers = 1, writers = 1;
};

class PipeEnd : public File {
public:
    PipeEnd(PipeBuffer* pb, bool write_end) : pb_(pb), write_end_(write_end) {}

    ~PipeEnd() override {
        pb_->lock.lock();
        if (write_end_) {
            pb_->writers--;
            pb_->can_read.broadcast();  // wake readers so they see EOF
        } else {
            pb_->readers--;
            pb_->can_write.broadcast();  // wake writers so they see EPIPE
        }
        bool last = pb_->readers == 0 && pb_->writers == 0;
        pb_->lock.unlock();
        if (last) delete pb_;
    }

    ssize_t read(void* buf, size_t n) override {
        if (write_end_) return -EBADF;
        if (n == 0) return 0;
        MutexGuard g(pb_->lock);
        while (pb_->count == 0) {
            if (pb_->writers == 0) return 0;  // EOF
            if (!pb_->can_read.wait_interruptible(pb_->lock)) return -EINTR;
        }
        size_t got = 0;
        auto* out = static_cast<char*>(buf);
        while (got < n && pb_->count > 0) {
            out[got++] = pb_->data[pb_->head];
            pb_->head = (pb_->head + 1) % PipeBuffer::SIZE;
            pb_->count--;
        }
        pb_->can_write.broadcast();
        return (ssize_t)got;
    }

    ssize_t write(const void* buf, size_t n) override {
        if (!write_end_) return -EBADF;
        MutexGuard g(pb_->lock);
        auto* in = static_cast<const char*>(buf);
        size_t done = 0;
        while (done < n) {
            // Keep any bytes we already wrote.
            if (pb_->readers == 0) return done ? (ssize_t)done : -EPIPE;
            if (pb_->count == PipeBuffer::SIZE) {
                if (!pb_->can_write.wait_interruptible(pb_->lock)) return done ? (ssize_t)done : -EINTR;
                continue;
            }
            while (done < n && pb_->count < PipeBuffer::SIZE) {
                pb_->data[(pb_->head + pb_->count) % PipeBuffer::SIZE] = in[done++];
                pb_->count++;
            }
            pb_->can_read.broadcast();
        }
        return (ssize_t)done;
    }

    int stat(Stat* st) override {
        memset(st, 0, sizeof(*st));
        st->type = FT_PIPE;
        st->mode = 0600;
        st->nlink = 1;
        MutexGuard g(pb_->lock);
        st->size = pb_->count;
        return 0;
    }

private:
    PipeBuffer* pb_;
    bool write_end_;
};

}  // namespace

int pipe_create(File** read_end, File** write_end) {
    auto* pb = new PipeBuffer();
    if (!pb) return -ENOMEM;
    *read_end = new PipeEnd(pb, false);
    *write_end = new PipeEnd(pb, true);
    (*read_end)->flags = O_RDONLY;
    (*write_end)->flags = O_WRONLY;
    return 0;
}
