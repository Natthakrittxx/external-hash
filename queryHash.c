/*
 * queryHash [-o idxdir] "Key"
 *
 * Prints "1\nValue\n" if the key is present, "0\n" if absent.
 *
 * 3 small preads: header, the bucket's [start,end) offsets in hash.idx, then that
 * byte range of hash.dat, which is scanned line by line for an exact key match.
 */
#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int fail(const char *what, const char *path)
{
    fprintf(stderr, "queryHash: %s %s%s%s\n", what, path, errno ? ": " : "", errno ? strerror(errno) : "");
    return 1;
}

int main(int argc, char **argv)
{
    const char *dir = ".";
    int c;
    while ((c = getopt(argc, argv, "o:")) != -1) {
        if (c == 'o') dir = optarg;
        else goto usage;
    }
    if (optind != argc - 1) {
usage:
        fprintf(stderr, "usage: queryHash [-o idxdir] \"Key\"\n");
        return 2;
    }
    const char *key = argv[optind];
    size_t kl = strlen(key);

    char ipath[PATH_MAX], dpath[PATH_MAX];
    snprintf(ipath, sizeof ipath, "%s/" IDX_NAME, dir);
    snprintf(dpath, sizeof dpath, "%s/" DAT_NAME, dir);

    int fi = open(ipath, O_RDONLY);
    if (fi < 0) return fail("cannot open index", ipath);
    struct idx_header hd;
    errno = 0;
    if (pread(fi, &hd, sizeof hd, 0) != (ssize_t)sizeof hd || memcmp(hd.magic, MAGIC, 8) || hd.bits < 1 || hd.bits > 40)
        return fail("not a valid index:", ipath);

    uint64_t b = hash64(key, kl) >> (64 - hd.bits), range[2];
    errno = 0;
    if (pread(fi, range, sizeof range, (off_t)(sizeof hd + b * 8)) != (ssize_t)sizeof range || range[1] < range[0])
        return fail("corrupt index:", ipath);

    size_t n = (size_t)(range[1] - range[0]);
    if (n) {
        int fd = open(dpath, O_RDONLY);
        if (fd < 0) return fail("cannot open data", dpath);
        char *buf = malloc(n);
        errno = 0;
        if (!buf || pread(fd, buf, n, (off_t)range[0]) != (ssize_t)n) return fail("cannot read", dpath);

        /* bucket = lines "key\tvalue\n"; different keys may share it (collisions) */
        for (char *p = buf, *end = buf + n, *nl; p < end; p = nl + 1) {
            if (!(nl = memchr(p, '\n', (size_t)(end - p)))) nl = end;
            char *tab = memchr(p, '\t', (size_t)(nl - p));
            if (tab && (size_t)(tab - p) == kl && !memcmp(p, key, kl)) {
                printf("1\n%.*s\n", (int)(nl - tab - 1), tab + 1);
                return fflush(stdout) ? 1 : 0;
            }
        }
    }
    puts("0");
    return fflush(stdout) ? 1 : 0;
}
