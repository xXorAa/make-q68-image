#ifndef WINDOWS_FILES_H
#define WINDOWS_FILES_H

#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <wchar.h>

typedef int (*windows_copy_entry)(const char *relative, char drive, FILE *input,
                                  time_t modified);

char *windows_utf8(const wchar_t *value);
wchar_t *windows_absolute_path(const wchar_t *path);
wchar_t *windows_source_directory(const wchar_t *path);
int windows_copy_directory(const wchar_t *path, char drive, windows_copy_entry copy);
int windows_create_temporary(const wchar_t *output, uint64_t bytes, wchar_t **temporary);
int windows_finish_image(const wchar_t *temporary, const wchar_t *output, int status);

#endif
