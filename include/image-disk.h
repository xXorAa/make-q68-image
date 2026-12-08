#ifndef IMAGE_DISK_H
#define IMAGE_DISK_H

#include "ff.h"

enum { SECTOR_SIZE = 512 };

void image_disk_attach(int fd, LBA_t sectors);
int image_disk_error(void);

#endif
