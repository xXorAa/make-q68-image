#include "image-disk.h"
#include "diskio.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include "windows-files.h"

#include <io.h>
typedef wchar_t host_char;
#else
#include <ftw.h>
#include <sys/stat.h>
#include <unistd.h>
typedef char host_char;
#endif

enum {
    FIRST_SECTOR = 2048,
    TAIL_SECTORS = 387072,
    MBR_TABLE = 446,
    MBR_ENTRY_SIZE = 16,
    UNFORMATTED_PARTITION_TYPE = 0x07
};

struct partition {
    LBA_t start;
    LBA_t length;
};

PARTITION VolToPart[FF_VOLUMES] = {{0, 1}, {0, 2}};

#ifndef _WIN32
static struct {
    size_t root_length;
    char drive;
    struct stat temporary;
    struct stat previous;
    int has_previous;
} copy_context;
#endif

static int parse_size(const char *input, uint64_t *size)
{
    if (*input < '0' || *input > '9')
        return -1;

    char *suffix;
    errno = 0;
    unsigned long long value = strtoull(input, &suffix, 10);
    if (errno || !value)
        return -1;

    uint64_t factor = 1;
    if (*suffix) {
        const char *units = "KMGTPEZY";
        const char *unit = strchr(units, *suffix);
        if (!unit && *suffix == 'k')
            unit = units;
        if (!unit)
            return -1;

        const char *ending = suffix + 1;
        unsigned base = 1024;
        if (!strcmp(ending, "B"))
            base = 1000;
        else if (*ending && strcmp(ending, "iB"))
            return -1;

        for (const char *power = units; power <= unit; ++power) {
            if (factor > UINT64_MAX / base)
                return -1;
            factor *= base;
        }
    }

    if (value > UINT64_MAX / factor)
        return -1;
    *size = value * factor;
    return 0;
}

static void store_le32(BYTE *dest, uint32_t value)
{
    for (unsigned byte = 0; byte < 4; ++byte)
        dest[byte] = (BYTE)(value >> (8 * byte));
}

static void store_chs(BYTE *dest, LBA_t lba)
{
    unsigned cylinder = lba / (255 * 63);
    if (cylinder > 1023) {
        dest[0] = 254;
        dest[1] = 255;
        dest[2] = 255;
        return;
    }
    dest[0] = lba / 63 % 255;
    dest[1] = (lba % 63 + 1) | ((cylinder >> 2) & 0xc0);
    dest[2] = cylinder & 0xff;
}

static int write_mbr(const struct partition *partitions, int count)
{
    BYTE mbr[SECTOR_SIZE] = {0};
    for (int index = 0; index < count; ++index) {
        const struct partition *part = &partitions[index];
        BYTE *entry = mbr + MBR_TABLE + index * MBR_ENTRY_SIZE;
        store_chs(entry + 1, part->start);
        entry[4] = UNFORMATTED_PARTITION_TYPE;
        store_chs(entry + 5, part->start + part->length - 1);
        store_le32(entry + 8, part->start);
        store_le32(entry + 12, part->length);
    }
    mbr[510] = 0x55;
    mbr[511] = 0xaa;
    if (disk_write(0, mbr, 0, 1) == RES_OK)
        return 0;

    fprintf(stderr, "Cannot write the partition table\n");
    return -1;
}

static int check_fat(FRESULT result, const char *operation, const char *path)
{
    if (result == FR_OK)
        return 0;

    fprintf(stderr, "%s %s failed (FatFs error %d)\n", operation, path, result);
    return -1;
}

static int copy_file(FILE *input, const char *destination)
{
    FIL output;
    int status = check_fat(f_open(&output, destination, FA_WRITE | FA_CREATE_NEW),
                           "Creating", destination);
    if (status == 0) {
        BYTE buffer[64 * 1024];
        size_t length;
        while ((length = fread(buffer, 1, sizeof buffer, input)) != 0) {
            UINT written;
            status = check_fat(f_write(&output, buffer, (UINT)length, &written),
                               "Writing", destination);
            if (status < 0)
                break;
            if (written != length) {
                fprintf(stderr, "Volume is full while writing %s\n", destination);
                status = -1;
                break;
            }
        }
        if (ferror(input)) {
            fprintf(stderr, "Cannot read source for %s: %s\n", destination, strerror(errno));
            status = -1;
        }
        if (check_fat(f_close(&output), "Closing", destination) < 0)
            status = -1;
    }
    return status;
}

static int copy_time(const char *path, time_t modified)
{
    const struct tm *date = localtime(&modified);
    if (!date || date->tm_year < 80 || date->tm_year > 207)
        return 0;

    FILINFO info = {
        .fdate = (date->tm_year - 80) << 9 | (date->tm_mon + 1) << 5 | date->tm_mday,
        .ftime = date->tm_hour << 11 | date->tm_min << 5 | date->tm_sec / 2
    };
    return check_fat(f_utime(path, &info), "Setting modification time on", path);
}

static int copy_to_fat(const char *relative, char drive, FILE *input, time_t modified)
{
    const char *name = strrchr(relative, '/');
    name = name ? name + 1 : relative;
    char last = name[strlen(name) - 1];
    if (last == '.' || last == ' ' || strchr(name, '\\')) {
        fprintf(stderr, "Filename cannot be represented on FAT: %s\n", relative);
        return -1;
    }

    char *destination = malloc(strlen(relative) + sizeof "0:/");
    if (!destination) {
        perror("Allocating destination path");
        return -1;
    }
    sprintf(destination, "%c:/%s", drive, relative);

    int status = input
        ? copy_file(input, destination)
        : check_fat(f_mkdir(destination), "Creating directory", destination);
    if (status == 0)
        status = copy_time(destination, modified);

    free(destination);
    return status;
}

#ifndef _WIN32
static int same_file(const struct stat *left, const struct stat *right)
{
    return left->st_dev == right->st_dev && left->st_ino == right->st_ino;
}

static int copy_entry(const char *path, const struct stat *info, int type,
                      struct FTW *entry)
{
    if (type != FTW_D && type != FTW_F) {
        fprintf(stderr, "Cannot copy %s (unreadable entry or unsupported file type)\n",
                path);
        return -1;
    }
    if (entry->level == 0)
        return 0;

    if (same_file(info, &copy_context.temporary)
        || (copy_context.has_previous && same_file(info, &copy_context.previous)))
        return 0;

    if (type == FTW_F && (!S_ISREG(info->st_mode) || info->st_size > UINT32_MAX)) {
        fprintf(stderr, "Cannot copy %s (requires a regular file smaller than 4 GiB)\n",
                path);
        return -1;
    }

    const char *relative = path + copy_context.root_length;
    if (*relative == '/')
        ++relative;

    FILE *input = NULL;
    if (type == FTW_F) {
        input = fopen(path, "rb");
        if (!input) {
            perror(path);
            return -1;
        }
    }
    int status = copy_to_fat(relative, copy_context.drive, input, info->st_mtime);
    if (input)
        fclose(input);
    return status;
}
#endif

static int populate(int index, const struct partition *part, const host_char *source)
{
    char volume[] = {(char)('0' + index), ':', '\0'};
    MKFS_PARM options = {
        .fmt = index == 0 ? FM_FAT32 : FM_FAT,
        .n_fat = 2,
        .au_size = 4096
    };
    if (index == 0) {
        for (LBA_t limit = 8 * 1024 * 2048; part->length >= limit; limit *= 2) {
            options.au_size *= 2;
            if (options.au_size == 32768)
                break;
        }
    }

    BYTE work[64 * 1024];
    FRESULT result;
    for (;;) {
        result = f_mkfs(volume, &options, work, sizeof work);
        if (index != 0 || result != FR_MKFS_ABORTED || options.au_size == SECTOR_SIZE)
            break;
        /* Smaller clusters let smaller volumes meet the FAT32 cluster minimum. */
        options.au_size /= 2;
    }
    if (index == 0 && result == FR_MKFS_ABORTED) {
        fprintf(stderr, "Partition 1 is too small for FAT32. Increase the image size.\n");
        return -1;
    }
    if (check_fat(result, "Formatting", volume) < 0)
        return -1;

    FATFS filesystem;
    int status = check_fat(f_mount(&filesystem, volume, 1), "Mounting", volume);
    if (status == 0) {
#ifdef _WIN32
        status = windows_copy_directory(source, volume[0], copy_to_fat);
        if (status != 0)
            fprintf(stderr, "Could not finish copying to partition %d\n", index + 1);
#else
        copy_context.root_length = strlen(source);
        copy_context.drive = volume[0];
        errno = 0;
        status = nftw(source, copy_entry, 16, FTW_PHYS);
        if (status != 0)
            fprintf(stderr, "Could not finish copying %s to partition %d\n",
                    source, index + 1);
#endif
    }
    if (check_fat(f_unmount(volume), "Unmounting", volume) < 0)
        status = -1;
    return status;
}

static int create_image(const host_char *output, uint64_t bytes, LBA_t sectors,
                        const host_char *sources[], int count)
{
    struct partition partitions[2] = {{FIRST_SECTOR, sectors - FIRST_SECTOR}};
    if (count == 2) {
        LBA_t last_first = sectors - TAIL_SECTORS;
        partitions[0].length = last_first - FIRST_SECTOR + 1;
        partitions[1] = (struct partition){last_first + 1, TAIL_SECTORS - 1};
    }

#ifdef _WIN32
    wchar_t *temporary;
    int fd = windows_create_temporary(output, bytes, &temporary);
    if (fd < 0)
        return -1;
    int status = -1;
#else
    const char *separator = strrchr(output, '/');
    size_t directory_length = separator ? (size_t)(separator - output) + 1 : 0;
    static const char template[] = ".q68-image.XXXXXX";
    char *temporary = malloc(directory_length + sizeof template);
    if (!temporary) {
        perror("Allocating temporary path");
        return -1;
    }
    memcpy(temporary, output, directory_length);
    memcpy(temporary + directory_length, template, sizeof template);

    int fd = mkstemp(temporary);
    if (fd < 0) {
        perror(temporary);
        free(temporary);
        return -1;
    }

    int status = -1;
    copy_context.has_previous = stat(output, &copy_context.previous) == 0;
    if (fstat(fd, &copy_context.temporary) < 0 || ftruncate(fd, (off_t)bytes) < 0) {
        perror(temporary);
        goto finish;
    }

#endif
    image_disk_attach(fd, sectors);
    if (write_mbr(partitions, count) < 0)
        goto finish;
    for (int index = 0; index < count; ++index) {
        if (populate(index, &partitions[index], sources[index]) != 0)
            goto finish;
    }

    if (disk_ioctl(0, CTRL_SYNC, NULL) != RES_OK || image_disk_error())
        goto finish;

    status = 0;
finish:
    if (image_disk_error())
        fprintf(stderr, "Image I/O failed: %s\n", strerror(image_disk_error()));
#ifdef _WIN32
    if (_close(fd) < 0) {
        perror("Closing temporary image");
        status = -1;
    }
    status = windows_finish_image(temporary, output, status);
#else
    if (close(fd) < 0) {
        perror(temporary);
        status = -1;
    }
    if (status == 0 && rename(temporary, output) < 0) {
        perror(output);
        status = -1;
    }
    if (status != 0)
        unlink(temporary);
#endif
    free(temporary);
    return status;
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
    if (argc != 4 && argc != 5) {
#ifdef _WIN32
        fprintf(stderr, "Usage: make-q68-image <SIZE> <IMAGE> <DIRECTORY> [DIRECTORY2]\n");
#else
        fprintf(stderr, "Usage: %s <SIZE> <IMAGE> <DIRECTORY> [DIRECTORY2]\n", argv[0]);
#endif
        return EXIT_FAILURE;
    }

#ifdef _WIN32
    char *size = windows_utf8(argv[1]);
    if (!size)
        return EXIT_FAILURE;
#else
    const char *size = argv[1];
#endif
    uint64_t bytes;
    int count = argc - 3;
    uint64_t minimum = FIRST_SECTOR + 128 + (count == 2 ? TAIL_SECTORS : 0);
    int valid_size = parse_size(size, &bytes) == 0 && bytes / SECTOR_SIZE >= minimum
        && bytes / SECTOR_SIZE <= UINT32_MAX;
    if (!valid_size)
        fprintf(stderr, "Invalid image size for %d partition(s): %s\n", count, size);
#ifdef _WIN32
    free(size);
#endif
    if (!valid_size)
        return EXIT_FAILURE;

    host_char *directories[2] = {NULL};
    const host_char *sources[2];
    int status = EXIT_FAILURE;
#ifdef _WIN32
    wchar_t *output = windows_absolute_path(argv[2]);
    if (!output)
        goto finish;
#else
    const char *output = argv[2];
#endif
    for (int index = 0; index < count; ++index) {
#ifdef _WIN32
        directories[index] = windows_source_directory(argv[index + 3]);
        if (!directories[index])
            goto finish;
#else
        directories[index] = realpath(argv[index + 3], NULL);
        if (!directories[index]) {
            perror(argv[index + 3]);
            goto finish;
        }
        struct stat info;
        if (stat(directories[index], &info) < 0) {
            perror(directories[index]);
            goto finish;
        }
        if (!S_ISDIR(info.st_mode)) {
            fprintf(stderr, "Source is not a directory: %s\n", directories[index]);
            goto finish;
        }
#endif
        sources[index] = directories[index];
    }

    if (create_image(output, bytes, (LBA_t)(bytes / SECTOR_SIZE), sources, count) == 0)
        status = EXIT_SUCCESS;
finish:
#ifdef _WIN32
    free(output);
#endif
    for (int index = 0; index < count; ++index)
        free(directories[index]);
    return status;
}
