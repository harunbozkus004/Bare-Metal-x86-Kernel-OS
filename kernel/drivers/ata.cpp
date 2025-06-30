#include "drivers/ata.h"
#include "arch/interrupts.h"
#include "arch/io.h"
#include "lib/printf.h"
#include "lib/string.h"
#include "sched/sync.h"

namespace {

constexpr uint16_t IO = 0x1F0, CTRL = 0x3F6;
enum : uint16_t {
    REG_DATA = 0, REG_ERROR = 1, REG_COUNT = 2, REG_LBA0 = 3, REG_LBA1 = 4, REG_LBA2 = 5,
    REG_DRIVE = 6, REG_STATUS = 7, REG_COMMAND = 7
};
enum : uint8_t { ST_ERR = 0x01, ST_DRQ = 0x08, ST_DF = 0x20, ST_BSY = 0x80 };
enum : uint8_t { CMD_READ = 0x20, CMD_WRITE = 0x30, CMD_FLUSH = 0xE7, CMD_IDENTIFY = 0xEC };

struct Drive {
    bool present;
    uint32_t sectors;
    char model[41];
};

Drive drives[2];
Mutex bus_lock("ata");
Semaphore irq_sem(0, "ata.irq");
bool use_irq = false;
AtaStats stats;

void ata_irq(InterruptFrame*) {
    inb(IO + REG_STATUS);  // reading status acknowledges the interrupt
    stats.irqs++;
    irq_sem.post();
}

// 400ns delay: reading the alternate status register four times.
void delay400() {
    for (int i = 0; i < 4; i++) inb(CTRL);
}

bool wait_not_busy(uint32_t spins = 10000000) {
    while (spins--)
        if (!(inb(CTRL) & ST_BSY)) return true;
    return false;
}

// Wait until the drive has data / wants data (DRQ) or reports an error.
int wait_drq() {
    for (uint32_t i = 0; i < 10000000; i++) {
        uint8_t st = inb(CTRL);
        if (st & ST_BSY) continue;
        if (st & (ST_ERR | ST_DF)) return -EIO;
        if (st & ST_DRQ) return 0;
    }
    return -EIO;
}

// Sleep until the drive raises IRQ 14 (falls back to polling).
int wait_irq() {
    if (use_irq) {
        if (!irq_sem.wait_timeout(2000)) stats.timeouts++;
    }
    if (!wait_not_busy()) return -EIO;
    uint8_t st = inb(IO + REG_STATUS);
    if (st & (ST_ERR | ST_DF)) return -EIO;
    return 0;
}

void select(int drive, uint32_t lba, uint8_t count) {
    outb(IO + REG_DRIVE, 0xE0 | (drive << 4) | ((lba >> 24) & 0x0F));
    delay400();
    outb(IO + REG_COUNT, count);
    outb(IO + REG_LBA0, lba & 0xFF);
    outb(IO + REG_LBA1, (lba >> 8) & 0xFF);
    outb(IO + REG_LBA2, (lba >> 16) & 0xFF);
}

bool identify(int drive) {
    outb(IO + REG_DRIVE, 0xA0 | (drive << 4));
    delay400();
    outb(IO + REG_COUNT, 0);
    outb(IO + REG_LBA0, 0);
    outb(IO + REG_LBA1, 0);
    outb(IO + REG_LBA2, 0);
    outb(IO + REG_COMMAND, CMD_IDENTIFY);
    if (inb(IO + REG_STATUS) == 0) return false;  // no drive
    if (!wait_not_busy(1000000)) return false;
    if (inb(IO + REG_LBA1) || inb(IO + REG_LBA2)) return false;  // ATAPI / SATA
    if (wait_drq() != 0) return false;
    uint16_t id[256];
    insw(IO + REG_DATA, id, 256);
    Drive& d = drives[drive];
    d.present = true;
    d.sectors = id[60] | ((uint32_t)id[61] << 16);
    for (int i = 0; i < 20; i++) {
        d.model[2 * i] = (char)(id[27 + i] >> 8);
        d.model[2 * i + 1] = (char)(id[27 + i] & 0xFF);
    }
    d.model[40] = 0;
    for (int i = 39; i >= 0 && d.model[i] == ' '; i--) d.model[i] = 0;
    return true;
}

}  // namespace

void ata_init() {
    outb(CTRL, 0);  // nIEN = 0: drive may raise interrupts
    if (inb(IO + REG_STATUS) == 0xFF) {
        klog("ata", "no primary IDE channel");
        return;
    }
    for (int d = 0; d < 2; d++) {
        if (identify(d))
            klog("ata", "drive %d: \"%s\", %u sectors (%u MiB)", d, drives[d].model, drives[d].sectors,
                 drives[d].sectors / 2048);
    }
    irq_install_handler(IRQ_ATA_PRIMARY, ata_irq);
    irq_sem.reset(0);
    use_irq = true;
}

bool ata_present(int drive) { return drive >= 0 && drive < 2 && drives[drive].present; }
uint32_t ata_sector_count(int drive) { return ata_present(drive) ? drives[drive].sectors : 0; }

int ata_read(int drive, uint32_t lba, uint32_t count, void* buf) {
    if (!ata_present(drive) || lba + count > drives[drive].sectors) return -EIO;
    MutexGuard g(bus_lock);
    stats.reads++;
    auto* p = static_cast<uint8_t*>(buf);
    while (count) {
        uint8_t n = (uint8_t)min<uint32_t>(count, 255);
        if (!wait_not_busy()) return -EIO;
        select(drive, lba, n);
        irq_sem.reset(0);
        outb(IO + REG_COMMAND, CMD_READ);
        for (uint8_t i = 0; i < n; i++) {
            // One interrupt per sector: data is ready in the drive's buffer.
            int err = wait_irq();
            if (!err) err = wait_drq();
            if (err) return err;
            insw(IO + REG_DATA, p, ATA_SECTOR_SIZE / 2);
            p += ATA_SECTOR_SIZE;
        }
        stats.sectors_read += n;
        lba += n;
        count -= n;
    }
    return 0;
}

int ata_write(int drive, uint32_t lba, uint32_t count, const void* buf) {
    if (!ata_present(drive) || lba + count > drives[drive].sectors) return -EIO;
    MutexGuard g(bus_lock);
    stats.writes++;
    auto* p = static_cast<const uint8_t*>(buf);
    while (count) {
        uint8_t n = (uint8_t)min<uint32_t>(count, 255);
        if (!wait_not_busy()) return -EIO;
        select(drive, lba, n);
        irq_sem.reset(0);
        outb(IO + REG_COMMAND, CMD_WRITE);
        for (uint8_t i = 0; i < n; i++) {
            int err = wait_drq();  // drive wants the next sector
            if (err) return err;
            outsw(IO + REG_DATA, p, ATA_SECTOR_SIZE / 2);
            p += ATA_SECTOR_SIZE;
            err = wait_irq(); // sector written
            if (err) return err;
        }
        stats.sectors_written += n;
        lba += n;
        count -= n;
    }
    outb(IO + REG_DRIVE, 0xE0 | (drive << 4));
    irq_sem.reset(0);
    outb(IO + REG_COMMAND, CMD_FLUSH);
    return wait_irq();
}

AtaStats ata_stats() { return stats; }
