CC ?= cc
CPPFLAGS += -D_XOPEN_SOURCE=700 -D_FILE_OFFSET_BITS=64 -Iinclude -Iinclude/fatfs
CFLAGS ?= -O2 -Wall -Wextra

objects = src/make-q68-image.o src/image-disk.o src/fatfs/ff.o src/fatfs/ffunicode.o

compiler_target := $(shell $(CC) -dumpmachine)
ifneq ($(filter %mingw32 %windows-gnu,$(compiler_target)),)
EXEEXT ?= .exe
objects += src/windows-files.o
unicode_startup = -municode
endif

all: make-q68-image$(EXEEXT)

make-q68-image$(EXEEXT): $(objects)
	$(CC) $(LDFLAGS) $(unicode_startup) -o $@ $(objects) $(LDLIBS)

$(objects): include/fatfs/ff.h include/fatfs/ffconf.h
src/make-q68-image.o src/image-disk.o: include/image-disk.h
src/make-q68-image.o src/image-disk.o src/fatfs/ff.o: include/fatfs/diskio.h
src/make-q68-image.o src/windows-files.o: include/windows-files.h

clean:
	$(RM) make-q68-image make-q68-image.exe $(sort $(objects) src/windows-files.o)

.PHONY: all clean
