# make-q68-image

Build raw SD card images for the Q68 and QL-SD devices with [FatFs](https://elm-chan.org/fsw/ff/).

## Build

Run `make` on a POSIX system with a C compiler. The bundled FatFs R0.16 source and license are in
`src/fatfs/`. Its headers are in `include/fatfs/`. Creating an image requires only the compiled
program and access to the input directories and output path.

## Usage

```sh
./make-q68-image <SIZE> <IMAGE> <DIRECTORY> [DIRECTORY2]
```

`SIZE` is the total image size in bytes. Use suffixes such as `1000M` or
`1G` for binary units and `MB` or `GB` for decimal units.

`DIRECTORY` supplies the files and subdirectories for the first partition.
With `DIRECTORY2`, the program adds a FAT16 partition of about 189 MiB at
the end of the image and copies the second directory into it. The first
partition uses FAT32 at volumes of 512 MiB or larger and FAT12 or FAT16
for smaller volumes. The first partition starts at sector 2048. FatFs sets
each MBR partition type to match its filesystem, including `0x0c` for FAT32 LBA
and `0x06` for the second FAT16 partition.

Use FAT-compatible names and regular files, typically `QXL.WIN` or
`QWLA.WIN`. The builder preserves file contents and supports UTF-8 long
filenames. It reports an error for symbolic links or special files. It
replaces an existing output only after the new image has been built
successfully.

## Examples

```sh
./make-q68-image 1G qlsd-blank.img qlsd-blank/
./make-q68-image 1G q68-dual.img image/ image2/
```
