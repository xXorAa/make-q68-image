# make-q68-image

Build raw SD card images for the Q68 and QL-SD devices with [FatFs](https://elm-chan.org/fsw/ff/).

## Build

Run `make` on a POSIX system with a C compiler. The bundled FatFs R0.16 source and license are in
`src/fatfs/`. Its headers are in `include/fatfs/`. Creating an image requires only the compiled
program and access to the input directories and output path.

For a native Windows build, run GNU Make in a MinGW-w64 toolchain shell such as
MSYS2 UCRT64. Use the MinGW-w64 compiler from that shell.

```sh
make clean
make CC=gcc EXEEXT=.exe
```

To cross-build from Linux with MinGW-w64 installed, run:

```sh
make clean
make CC=x86_64-w64-mingw32-gcc EXEEXT=.exe
```

Run `make clean` when switching toolchains. The resulting `make-q68-image.exe`
runs from PowerShell or Command Prompt. It accepts Unicode Windows paths and
passes filenames to FatFs as UTF-8.

## Usage

```sh
./make-q68-image <SIZE> <IMAGE> <DIRECTORY> [DIRECTORY2]
```

`SIZE` is the total image size in bytes. Use suffixes such as `1000M` or
`1G` for binary units and `MB` or `GB` for decimal units.

`DIRECTORY` supplies the files and subdirectories for the first partition.
With `DIRECTORY2`, the program adds a FAT16 partition of about 189 MiB at
the end of the image and copies the second directory into it. The first
partition always uses FAT32 and starts at sector 2048. With whole-MiB sizes,
the minimum image size is `34M` for one partition or `223M` for two partitions.
These minimums may need to be increased to fit the input files. The MBR uses
`0x0c` for FAT32 LBA and `0x06` for the second FAT16 partition.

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

```powershell
.\make-q68-image.exe 1G "Q68 image.img" "C:\QL files"
```
