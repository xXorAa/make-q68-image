#include "image-disk.h"
#include "diskio.h"

#include <errno.h>
#include <stdio.h>
#include <time.h>
#ifdef _WIN32
#include <io.h>
#include <limits.h>
#else
#include <unistd.h>
#endif

static int image_fd = -1;
static LBA_t image_sectors;
static int io_error;

void image_disk_attach(int fd, LBA_t sectors)
{
    image_fd = fd;
    image_sectors = sectors;
    io_error = 0;
}

int image_disk_error(void)
{
    return io_error;
}

DSTATUS disk_status(BYTE drive)
{
    return drive == 0 && image_fd >= 0 ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE drive)
{
    return disk_status(drive);
}

static DRESULT transfer(BYTE drive, BYTE *read_buffer, const BYTE *write_buffer,
                        LBA_t sector, UINT count)
{
    if (disk_status(drive))
        return RES_NOTRDY;
    if (!count || sector >= image_sectors || count > image_sectors - sector)
        return RES_PARERR;

#ifdef _WIN32
    if (_lseeki64(image_fd, (__int64)sector * SECTOR_SIZE, SEEK_SET) < 0) {
        io_error = errno;
        return RES_ERROR;
    }
#else
    off_t offset = (off_t)sector * SECTOR_SIZE;
#endif
    size_t length = (size_t)count * SECTOR_SIZE;
    size_t done = 0;
    while (done < length) {
#ifdef _WIN32
        unsigned chunk = length - done > INT_MAX ? INT_MAX : (unsigned)(length - done);
        int bytes = read_buffer
            ? _read(image_fd, read_buffer + done, chunk)
            : _write(image_fd, write_buffer + done, chunk);
#else
        ssize_t bytes = read_buffer
            ? pread(image_fd, read_buffer + done, length - done, offset + done)
            : pwrite(image_fd, write_buffer + done, length - done, offset + done);
#endif
        if (bytes < 0 && errno == EINTR)
            continue;
        if (bytes <= 0) {
            io_error = bytes < 0 ? errno : EIO;
            return RES_ERROR;
        }
        done += bytes;
    }
    return RES_OK;
}

DRESULT disk_read(BYTE drive, BYTE *buffer, LBA_t sector, UINT count)
{
    return transfer(drive, buffer, NULL, sector, count);
}

DRESULT disk_write(BYTE drive, const BYTE *buffer, LBA_t sector, UINT count)
{
    return transfer(drive, NULL, buffer, sector, count);
}

DRESULT disk_ioctl(BYTE drive, BYTE command, void *buffer)
{
    if (disk_status(drive))
        return RES_NOTRDY;

    switch (command) {
    case CTRL_SYNC:
#ifdef _WIN32
        if (_commit(image_fd) < 0) {
            io_error = errno;
            return RES_ERROR;
        }
#else
        while (fsync(image_fd) < 0) {
            if (errno == EINTR)
                continue;
            io_error = errno;
            return RES_ERROR;
        }
#endif
        return RES_OK;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buffer = image_sectors;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buffer = SECTOR_SIZE;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buffer = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

DWORD get_fattime(void)
{
    time_t now = time(NULL);
    const struct tm *date = localtime(&now);
    if (!date || date->tm_year < 80 || date->tm_year > 207)
        return 1U << 21 | 1U << 16;

    return (DWORD)(date->tm_year - 80) << 25 | (DWORD)(date->tm_mon + 1) << 21
        | (DWORD)date->tm_mday << 16 | (DWORD)date->tm_hour << 11
        | (DWORD)date->tm_min << 5 | (DWORD)date->tm_sec / 2;
}
