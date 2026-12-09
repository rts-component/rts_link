// PikaPython file-system port.
//
// THE STUBS IN PikaPlatform.c ARE WEAK ON PURPOSE: off Linux/Windows they
// expand to `while (1) {}`, so leaving any of them unoverridden turns a script
// that touches a file into a hang. This unit provides the strong definitions.
//
// It lives in the application instead of the rts_link component because the
// card is a board resource; app_main references the command registration below,
// which is what keeps this object in the link (an archive member nobody
// references would be dropped and the weak loops would win).

#include "pika_fs_support.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include <sys/stat.h>
#include <unistd.h>

#include "PikaObj.h"
#include "PikaPlatform.h"

// ---------------------------------------------------------------------------
// pika_platform_* hooks
// ---------------------------------------------------------------------------

FILE *pika_platform_fopen(const char *filename, const char *modes)
{
    if ((filename == NULL) || (modes == NULL)) {
        return NULL;
    }
    return fopen(filename, modes);
}

int pika_platform_fclose(FILE *stream)
{
    return (stream == NULL) ? -1 : fclose(stream);
}

size_t pika_platform_fread(void *ptr, size_t size, size_t n, FILE *stream)
{
    if ((ptr == NULL) || (stream == NULL)) {
        return 0;
    }
    return fread(ptr, size, n, stream);
}

size_t pika_platform_fwrite(const void *ptr, size_t size, size_t n, FILE *stream)
{
    if ((ptr == NULL) || (stream == NULL)) {
        return 0;
    }
    return fwrite(ptr, size, n, stream);
}

int pika_platform_fseek(FILE *stream, long offset, int whence)
{
    return (stream == NULL) ? -1 : fseek(stream, offset, whence);
}

long pika_platform_ftell(FILE *stream)
{
    return (stream == NULL) ? -1 : ftell(stream);
}

int pika_platform_fflush(void *stream)
{
    return fflush((FILE *)stream);
}

int pika_platform_remove(const char *pathname)
{
    return (pathname == NULL) ? -1 : remove(pathname);
}

int pika_platform_rename(const char *oldpath, const char *newpath)
{
    if ((oldpath == NULL) || (newpath == NULL)) {
        return -1;
    }
    return rename(oldpath, newpath);
}

int pika_platform_mkdir(const char *pathname, int mode)
{
    if (pathname == NULL) {
        return -1;
    }
    return mkdir(pathname, (mode_t)mode);
}

int pika_platform_rmdir(const char *pathname)
{
    return (pathname == NULL) ? -1 : rmdir(pathname);
}

int pika_platform_path_exists(const char *path)
{
    struct stat info;

    if ((path == NULL) || (stat(path, &info) != 0)) {
        return 0;
    }
    return 1;
}

int pika_platform_path_isdir(const char *path)
{
    struct stat info;

    if ((path == NULL) || (stat(path, &info) != 0)) {
        return 0;
    }
    return S_ISDIR(info.st_mode) ? 1 : 0;
}

int pika_platform_path_isfile(const char *path)
{
    struct stat info;

    if ((path == NULL) || (stat(path, &info) != 0)) {
        return 0;
    }
    return S_ISREG(info.st_mode) ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Script commands
//
// Every command returns 0 on success and -1 on failure, except the predicates
// which return 1/0.
// ---------------------------------------------------------------------------

static void fs_remove(PikaObj *self, Args *args)
{
    (void)self;
    char *path = args_getStr(args, "path");
    method_returnInt(args, (path == NULL) ? -1 : remove(path));
}

static void fs_rename(PikaObj *self, Args *args)
{
    (void)self;
    char *from = args_getStr(args, "from");
    char *to = args_getStr(args, "to");

    if ((from == NULL) || (to == NULL)) {
        method_returnInt(args, -1);
        return;
    }
    method_returnInt(args, rename(from, to));
}

static void fs_mkdir(PikaObj *self, Args *args)
{
    (void)self;
    char *path = args_getStr(args, "path");
    method_returnInt(args, (path == NULL) ? -1 : mkdir(path, 0777));
}

static void fs_rmdir(PikaObj *self, Args *args)
{
    (void)self;
    char *path = args_getStr(args, "path");
    method_returnInt(args, (path == NULL) ? -1 : rmdir(path));
}

static void fs_exists(PikaObj *self, Args *args)
{
    struct stat info;

    (void)self;
    char *path = args_getStr(args, "path");
    method_returnInt(args, ((path != NULL) && (stat(path, &info) == 0)) ? 1 : 0);
}

static void fs_isdir(PikaObj *self, Args *args)
{
    struct stat info;
    int is_dir;

    (void)self;
    char *path = args_getStr(args, "path");
    is_dir = (path != NULL) && (stat(path, &info) == 0) && S_ISDIR(info.st_mode);
    method_returnInt(args, is_dir ? 1 : 0);
}

static void fs_isfile(PikaObj *self, Args *args)
{
    struct stat info;
    int is_file;

    (void)self;
    char *path = args_getStr(args, "path");
    is_file = (path != NULL) && (stat(path, &info) == 0) && S_ISREG(info.st_mode);
    method_returnInt(args, is_file ? 1 : 0);
}

// Lists a directory on the console: one entry per line, directories with a
// trailing slash, files with their size. Returns the entry count, -1 when the
// directory cannot be opened.
static void fs_ls(PikaObj *self, Args *args)
{
    char full[384];
    struct dirent *entry;
    uint64_t file_bytes = 0;
    int count = 0;

    (void)self;
    char *path = args_getStr(args, "path");
    if (path == NULL) {
        method_returnInt(args, -1);
        return;
    }

    DIR *dir = opendir(path);
    if (dir == NULL) {
        pika_platform_printf((char *)"ls: cannot open %s\n", path);
        method_returnInt(args, -1);
        return;
    }

    while ((entry = readdir(dir)) != NULL) {
        struct stat info;
        const char *name = entry->d_name;

        if ((strcmp(name, ".") == 0) || (strcmp(name, "..") == 0)) {
            continue;
        }

        // FAT reports DT_UNKNOWN, so the type has to come from stat().
        snprintf(full, sizeof(full), "%s/%s", path, name);
        if (stat(full, &info) != 0) {
            pika_platform_printf((char *)"  %-40s ?\n", name);
            ++count;
            continue;
        }
        if (S_ISDIR(info.st_mode)) {
            pika_platform_printf((char *)"  %-40s <dir>\n", name);
        } else {
            pika_platform_printf((char *)"  %-40s %u B\n", name,
                                 (unsigned)info.st_size);
            file_bytes += (uint64_t)info.st_size;
        }
        ++count;
    }
    closedir(dir);

    pika_platform_printf((char *)"ls: %d entr%s, %u B total\n", count,
                         (count == 1) ? "y" : "ies", (unsigned)file_bytes);
    method_returnInt(args, count);
}

void pika_fs_register_commands(void *root_ptr)
{
    PikaObj *root = (PikaObj *)root_ptr;

    static char path_args[] = "path";

    static char remove_name[] = "remove";
    static char rename_name[] = "rename";
    static char rename_args[] = "from,to";
    static char mkdir_name[] = "mkdir";
    static char rmdir_name[] = "rmdir";
    static char exists_name[] = "exists";
    static char isdir_name[] = "isdir";
    static char isfile_name[] = "isfile";
    static char ls_name[] = "ls";

    if (root == NULL) {
        return;
    }

    class_defineMethod(root, remove_name, path_args, fs_remove);
    class_defineMethod(root, rename_name, rename_args, fs_rename);
    class_defineMethod(root, mkdir_name, path_args, fs_mkdir);
    class_defineMethod(root, rmdir_name, path_args, fs_rmdir);
    class_defineMethod(root, exists_name, path_args, fs_exists);
    class_defineMethod(root, isdir_name, path_args, fs_isdir);
    class_defineMethod(root, isfile_name, path_args, fs_isfile);
    class_defineMethod(root, ls_name, path_args, fs_ls);
}
