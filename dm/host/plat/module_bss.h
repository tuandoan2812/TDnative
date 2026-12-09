// Replace untouched anonymous BSS with an unlinked, sparse shared mapping.
#ifndef DM_MODULE_BSS_H
#define DM_MODULE_BSS_H
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/statvfs.h>
#include <unistd.h>

static inline int dm_module_bss_file(const char *dir, void *target, size_t size) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    if (!dir || !*dir || !target || !size || !page || (uintptr_t)target % page || size % page) {
        errno = EINVAL;
        return 0;
    }
    char path[4096];
    int n = snprintf(path, sizeof path, "%s/nx-bss-XXXXXX", dir);
    if (n < 0 || (size_t)n >= sizeof path) {
        errno = ENAMETOOLONG;
        return 0;
    }
    int fd = mkstemp(path);
    if (fd < 0) return 0;
    void *mapping = MAP_FAILED;
    struct statvfs space;
    if (!unlink(path) && !fstatvfs(fd, &space)) {
        if (!space.f_frsize || space.f_bavail < size / space.f_frsize + (size % space.f_frsize != 0)) {
            errno = ENOSPC;
        } else if (!ftruncate(fd, (off_t)size)) {
            mapping = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        }
    }
    int saved = errno;
    close(fd);
    if (mapping == MAP_FAILED) {
        errno = saved;
        return 0;
    }
    // Prepare the file and mapping before touching the module's anonymous reservation.
    if (mremap(mapping, size, size, MREMAP_MAYMOVE | MREMAP_FIXED, target) == MAP_FAILED) {
        saved = errno;
        munmap(mapping, size);
        errno = saved;
        return 0;
    }
    return 1;
}
#endif
