#include "windows-files.h"

#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define SHARE_FILE (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static BY_HANDLE_FILE_INFORMATION temporary_info;
static BY_HANDLE_FILE_INFORMATION previous_info;
static int has_previous;

static int path_error(const char *operation, const wchar_t *path, DWORD error)
{
    char *name = windows_utf8(path);
    fprintf(stderr, "%s %s failed (Windows error %lu)\n", operation,
            name ? name : "(path)", (unsigned long)error);
    free(name);
    return -1;
}

char *windows_utf8(const wchar_t *value)
{
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
                                     NULL, 0, NULL, NULL);
    if (length != 0) {
        char *utf8 = malloc(length);
        if (!utf8) {
            perror("Allocating UTF-8 string");
            return NULL;
        }
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
                               utf8, length, NULL, NULL))
            return utf8;
        free(utf8);
    }
    fprintf(stderr, "Cannot convert Windows text to UTF-8\n");
    return NULL;
}

wchar_t *windows_absolute_path(const wchar_t *path)
{
    if (!*path || wcsncmp(path, L"\\\\.\\", 4) == 0) {
        path_error("Resolving", path, ERROR_INVALID_NAME);
        return NULL;
    }

    DWORD length = GetFullPathNameW(path, 0, NULL, NULL);
    if (!length) {
        path_error("Resolving", path, GetLastError());
        return NULL;
    }
    /* Reserve room for the extended-length prefix, including the UNC variant. */
    wchar_t *absolute = malloc((length + 8) * sizeof *absolute);
    if (!absolute) {
        perror("Allocating absolute path");
        return NULL;
    }
    DWORD written = GetFullPathNameW(path, length, absolute, NULL);
    if (!written || written >= length) {
        path_error("Resolving", path, written ? ERROR_INSUFFICIENT_BUFFER : GetLastError());
        free(absolute);
        return NULL;
    }
    if (wcsncmp(absolute, L"\\\\?\\", 4) == 0)
        return absolute;
    if (wcsncmp(absolute, L"\\\\.\\", 4) == 0) {
        path_error("Resolving", path, ERROR_INVALID_NAME);
        free(absolute);
        return NULL;
    }
    if (wcsncmp(absolute, L"\\\\", 2) == 0) {
        wmemmove(absolute + 8, absolute + 2, written - 1);
        wmemcpy(absolute, L"\\\\?\\UNC\\", 8);
    } else {
        wmemmove(absolute + 4, absolute, written + 1);
        wmemcpy(absolute, L"\\\\?\\", 4);
    }
    return absolute;
}

wchar_t *windows_source_directory(const wchar_t *path)
{
    wchar_t *absolute = windows_absolute_path(path);
    if (!absolute)
        return NULL;

    DWORD attributes = GetFileAttributesW(absolute);
    if (attributes != INVALID_FILE_ATTRIBUTES
        && (attributes & FILE_ATTRIBUTE_DIRECTORY)
        && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return absolute;

    DWORD error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_DIRECTORY;
    path_error("Opening source directory", path, error);
    free(absolute);
    return NULL;
}

static int same_file(const BY_HANDLE_FILE_INFORMATION *a,
                     const BY_HANDLE_FILE_INFORMATION *b)
{
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber
        && a->nFileIndexHigh == b->nFileIndexHigh && a->nFileIndexLow == b->nFileIndexLow;
}

static time_t modification_time(FILETIME filetime)
{
    uint64_t ticks = (uint64_t)filetime.dwHighDateTime << 32 | filetime.dwLowDateTime;
    /* UTC FILETIME counts 100 ns intervals since 1601. */
    int64_t seconds = (int64_t)(ticks / 10000000) - INT64_C(11644473600);
    time_t modified = (time_t)seconds;
    return (int64_t)modified == seconds ? modified : (time_t)-1;
}

static int copy_regular_file(const wchar_t *path, const char *relative, char drive,
                             windows_copy_entry copy)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, SHARE_FILE, NULL, OPEN_EXISTING,
                              FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return path_error("Opening", path, GetLastError());

    BY_HANDLE_FILE_INFORMATION info;
    int status = -1;
    if (!GetFileInformationByHandle(file, &info)) {
        path_error("Inspecting", path, GetLastError());
    } else if (same_file(&info, &temporary_info)
               || (has_previous && same_file(&info, &previous_info))) {
        status = 0;
    } else if (GetFileType(file) != FILE_TYPE_DISK || info.nFileSizeHigh
               || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
        fprintf(stderr, "Cannot copy %s (requires a regular file smaller than 4 GiB)\n", relative);
    } else {
        int fd = _open_osfhandle((intptr_t)file, _O_RDONLY | _O_BINARY);
        if (fd < 0) {
            perror(relative);
        } else {
            /* The descriptor owns the handle after _open_osfhandle succeeds. */
            FILE *input = _fdopen(fd, "rb");
            if (!input) {
                perror(relative);
                _close(fd);
                return -1;
            }
            status = copy(relative, drive, input, modification_time(info.ftLastWriteTime));
            fclose(input);
            return status;
        }
    }
    CloseHandle(file);
    return status;
}

static int walk_directory(const wchar_t *path, const char *relative, char drive,
                          windows_copy_entry copy)
{
    size_t prefix = wcslen(path);
    int separator = path[prefix - 1] != L'\\';
    wchar_t *child = malloc((prefix + separator + MAX_PATH) * sizeof *child);
    if (!child) {
        perror("Allocating source path");
        return -1;
    }
    wmemcpy(child, path, prefix);
    if (separator)
        child[prefix++] = L'\\';
    wcscpy(child + prefix, L"*");

    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(child, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        free(child);
        return error == ERROR_FILE_NOT_FOUND ? 0 : path_error("Listing", path, error);
    }

    int status = 0;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0)
            continue;

        char *name = windows_utf8(entry.cFileName);
        if (!name) {
            status = -1;
            break;
        }
        char *destination = malloc(strlen(relative) + strlen(name) + 2);
        if (!destination) {
            perror("Allocating relative path");
            free(name);
            status = -1;
            break;
        }
        sprintf(destination, "%s%s%s", relative, *relative ? "/" : "", name);
        free(name);
        wcscpy(child + prefix, entry.cFileName);

        if (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            fprintf(stderr, "Cannot copy %s (Windows reparse point)\n", destination);
            status = -1;
        } else if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            status = copy(destination, drive, NULL, modification_time(entry.ftLastWriteTime));
            if (status == 0)
                status = walk_directory(child, destination, drive, copy);
        } else {
            status = copy_regular_file(child, destination, drive, copy);
        }
        free(destination);
    } while (status == 0 && FindNextFileW(search, &entry));

    if (status == 0 && GetLastError() != ERROR_NO_MORE_FILES)
        status = path_error("Listing", path, GetLastError());
    FindClose(search);
    free(child);
    return status;
}

int windows_copy_directory(const wchar_t *path, char drive, windows_copy_entry copy)
{
    return walk_directory(path, "", drive, copy);
}

int windows_create_temporary(const wchar_t *output, uint64_t bytes, wchar_t **temporary)
{
    const wchar_t *separator = wcsrchr(output, L'\\');
    if (!separator || !separator[1] || wcschr(separator + 1, L':'))
        return path_error("Opening output", output, ERROR_INVALID_NAME);
    size_t prefix = (size_t)(separator - output) + 1;

    has_previous = 0;
    HANDLE previous = CreateFileW(output, 0, SHARE_FILE, NULL, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (previous != INVALID_HANDLE_VALUE) {
        has_previous = GetFileInformationByHandle(previous, &previous_info);
        DWORD error = GetLastError();
        CloseHandle(previous);
        if (!has_previous)
            return path_error("Inspecting existing output", output, error);
    } else {
        DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            return path_error("Opening existing output", output, error);
    }

    wchar_t *path = malloc((prefix + 13) * sizeof *path);
    if (!path) {
        perror("Allocating temporary path");
        return -1;
    }
    wmemcpy(path, output, prefix);

    HANDLE file = INVALID_HANDLE_VALUE;
    DWORD error = ERROR_FILE_EXISTS;
    DWORD seed = GetCurrentProcessId() ^ GetTickCount();
    for (DWORD attempt = 0; attempt < 256; ++attempt) {
        /* An 8.3 name avoids a separate short alias in the output directory. */
        swprintf(path + prefix, 13, L"Q%07lX.TMP", (unsigned long)((seed + attempt) & 0xfffffff));
        if (_wcsicmp(path, output) == 0)
            continue;
        file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                           NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE)
            break;
        error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS)
            break;
    }

    if (file == INVALID_HANDLE_VALUE) {
        path_error("Creating temporary image beside", output, error);
        free(path);
        return -1;
    }

    LARGE_INTEGER end;
    end.QuadPart = (LONGLONG)bytes;
    if (!GetFileInformationByHandle(file, &temporary_info)
        || !SetFilePointerEx(file, end, NULL, FILE_BEGIN) || !SetEndOfFile(file)) {
        path_error("Preparing temporary image", path, GetLastError());
    } else {
        int fd = _open_osfhandle((intptr_t)file, _O_RDWR | _O_BINARY);
        if (fd >= 0) {
            *temporary = path;
            return fd;
        }
        perror("Opening temporary image descriptor");
    }
    CloseHandle(file);
    windows_finish_image(path, output, -1);
    free(path);
    return -1;
}

int windows_finish_image(const wchar_t *temporary, const wchar_t *output, int status)
{
    if (status == 0) {
        if (MoveFileExW(temporary, output, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return 0;
        status = path_error("Replacing", output, GetLastError());
    }
    if (!DeleteFileW(temporary))
        path_error("Removing temporary image", temporary, GetLastError());
    return status;
}
