CC ?= cc
CPPFLAGS += -D_XOPEN_SOURCE=700 -D_FILE_OFFSET_BITS=64 -Iinclude -Iinclude/fatfs
CFLAGS ?= -O2 -Wall -Wextra

objects = src/make-q68-image.o src/image-disk.o src/fatfs/ff.o src/fatfs/ffunicode.o

all: make-q68-image

make-q68-image: $(objects)
	$(CC) $(LDFLAGS) -o $@ $(objects) $(LDLIBS)

$(objects): include/fatfs/ff.h include/fatfs/ffconf.h
src/make-q68-image.o src/image-disk.o: include/image-disk.h
src/make-q68-image.o src/image-disk.o src/fatfs/ff.o: include/fatfs/diskio.h

clean:
	$(RM) make-q68-image $(objects)

.PHONY: all clean
