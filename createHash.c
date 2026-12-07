/*
 * createHash [-o idxdir] file1 [file2 ...]
 *
 * Pass 1: hash every key, append the line to partition file (top pbits of hash).
 * Pass 2: per partition, dedupe in an in-memory hash table (last occurrence wins),
 *         counting-sort records by bucket (top B bits of hash), append them to
 *         hash.dat and their bucket start offsets to hash.idx.
 * Partitions are a prefix of the bucket id, so both output files are written sequentially.
 */
#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define PART_TARGET (32ULL << 20)   /* aim for ~32 MB of input per partition */
#define MAX_PBITS   12              /* at most 4096 partitions */
#define READ_BUF    (8u << 20)
#define ARENA_MAX   (256ULL << 20)  /* hard cap on distinct data held for one partition */

/* ---------- errors & cleanup ---------- */

static char tmpdir[PATH_MAX], idx_tmp[PATH_MAX], dat_tmp[PATH_MAX];
static unsigned nparts_made;

static void part_path(char *buf, unsigned p) { snprintf(buf, PATH_MAX, "%s/p%04u", tmpdir, p); }

static void cleanup(void)
{
    char path[PATH_MAX];
    for (unsigned p = 0; p < nparts_made; p++) { part_path(path, p); unlink(path); }
    if (tmpdir[0]) rmdir(tmpdir);
    if (idx_tmp[0]) unlink(idx_tmp);
    if (dat_tmp[0]) unlink(dat_tmp);
}

static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("createHash: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    cleanup();
    exit(1);
}

static void *xcalloc(size_t n, size_t sz)
{
    void *p = calloc(n ? n : 1, sz);
    if (!p) die("out of memory (%zu bytes)", n * sz);
    return p;
}

/* ---------- buffered writer ---------- */

typedef struct { int fd; char *buf; size_t len, cap; } Writer;

static void write_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t r = write(fd, p, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            die("write failed: %s", strerror(errno));
        }
        p += r;
        n -= (size_t)r;
    }
}

static void wopen(Writer *w, const char *path, size_t cap)
{
    w->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (w->fd < 0) die("cannot create %s: %s", path, strerror(errno));
    w->buf = xcalloc(cap, 1);
    w->len = 0;
    w->cap = cap;
}

static void wflush(Writer *w) { write_all(w->fd, w->buf, w->len); w->len = 0; }

static void wput(Writer *w, const void *p, size_t n)
{
    if (w->len + n > w->cap) {
        wflush(w);
        if (n > w->cap) { write_all(w->fd, p, n); return; }
    }
    memcpy(w->buf + w->len, p, n);
    w->len += n;
}

static void wclose(Writer *w)
{
    wflush(w);
    if (close(w->fd) < 0) die("close failed: %s", strerror(errno));
    free(w->buf);
    w->buf = NULL;
}

/* ---------- line scanner ---------- */

typedef void (*rec_fn)(const char *k, size_t kl, const char *v, size_t vl);

static char *rbuf;
static size_t rcap = READ_BUF;
static uint64_t bad_lines;

static void one_line(const char *p, size_t n, rec_fn fn)
{
    if (!n) return;
    const char *t = memchr(p, '\t', n);
    if (!t) { bad_lines++; return; }
    fn(p, (size_t)(t - p), t + 1, n - (size_t)(t - p) - 1);
}

static void scan_file(const char *path, rec_fn fn)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) die("cannot open %s: %s", path, strerror(errno));
    size_t have = 0;
    for (;;) {
        if (have == rcap) {                     /* one line longer than the buffer */
            rcap *= 2;
            if (!(rbuf = realloc(rbuf, rcap))) die("out of memory: line too long in %s", path);
        }
        ssize_t r = read(fd, rbuf + have, rcap - have);
        if (r < 0) {
            if (errno == EINTR) continue;
            die("read %s: %s", path, strerror(errno));
        }
        if (r == 0) break;
        have += (size_t)r;
        char *p = rbuf, *end = rbuf + have, *nl;
        while ((nl = memchr(p, '\n', (size_t)(end - p)))) {
            one_line(p, (size_t)(nl - p), fn);
            p = nl + 1;
        }
        have = (size_t)(end - p);
        memmove(rbuf, p, have);
    }
    if (have) one_line(rbuf, have, fn);         /* last line without trailing newline */
    close(fd);
}

/* ---------- pass 1: partitioning ---------- */

static unsigned pbits;
static Writer *parts;
static uint64_t *pcount;

static void to_part(const char *k, size_t kl, const char *v, size_t vl)
{
    uint64_t h = hash64(k, kl);
    unsigned p = pbits ? (unsigned)(h >> (64 - pbits)) : 0;
    Writer *w = &parts[p];
    wput(w, k, kl);
    wput(w, "\t", 1);
    wput(w, v, vl);
    wput(w, "\n", 1);
    pcount[p]++;
}

/* ---------- pass 2: in-memory dedupe table ---------- */

/* Arena record, 8-byte aligned: header, key bytes, value bytes (vcap reserved). */
typedef struct { uint64_t h; uint32_t klen, vlen, vcap, pad; } Rec;

static char *arena;
static size_t alen, acap;
/* slot = (top 32 bits of hash) | (arena offset / 8 + 1); 0 = empty. Linear probing. */
static uint64_t *tab;
static size_t tmask, nlive;

#define FP(h)      ((h) & 0xFFFFFFFF00000000ULL)
#define REF(s)     ((uint32_t)(s))
#define REC(ref)   ((Rec *)(arena + ((size_t)(ref) - 1) * 8))

static uint64_t arena_add(uint64_t h, const char *k, size_t kl, const char *v, size_t vl)
{
    size_t need = (sizeof(Rec) + kl + vl + 7) & ~(size_t)7;
    if (alen + need > acap) {
        size_t nc = acap ? acap : (1u << 20);
        while (nc < alen + need) nc *= 2;
        if (nc > ARENA_MAX) nc = ARENA_MAX;
        if (alen + need > nc)
            die("a partition holds more than %llu MB of distinct data (extremely skewed input)",
                ARENA_MAX >> 20);
        if (!(arena = realloc(arena, nc))) die("out of memory (arena)");
        acap = nc;
    }
    Rec *r = (Rec *)(arena + alen);
    r->h = h;
    r->klen = (uint32_t)kl;
    r->vlen = (uint32_t)vl;
    r->vcap = (uint32_t)(need - sizeof(Rec) - kl);
    memcpy(r + 1, k, kl);
    memcpy((char *)(r + 1) + kl, v, vl);
    uint64_t ref = alen / 8 + 1;
    alen += need;
    return ref;
}

static void table_init(uint64_t expect)
{
    if (expect > (1u << 22)) expect = 1u << 22;  /* duplicate-heavy partitions start small, grow */
    size_t n = 1024;
    while (n < expect * 2) n *= 2;
    free(tab);
    tab = xcalloc(n, sizeof *tab);
    tmask = n - 1;
    nlive = 0;
    alen = 0;
}

static void table_grow(void)
{
    size_t n = (tmask + 1) * 2, mask = n - 1;
    uint64_t *t = xcalloc(n, sizeof *t);
    for (size_t i = 0; i <= tmask; i++) {
        if (!tab[i]) continue;
        size_t j = REC(REF(tab[i]))->h & mask;
        while (t[j]) j = (j + 1) & mask;
        t[j] = tab[i];
    }
    free(tab);
    tab = t;
    tmask = mask;
}

static void insert(const char *k, size_t kl, const char *v, size_t vl)
{
    uint64_t h = hash64(k, kl);
    for (size_t i = h & tmask;; i = (i + 1) & tmask) {
        uint64_t s = tab[i];
        if (!s) {
            tab[i] = FP(h) | arena_add(h, k, kl, v, vl);
            if (++nlive * 2 > tmask + 1) table_grow();
            return;
        }
        if (FP(s) != FP(h)) continue;
        Rec *r = REC(REF(s));
        if (r->h != h || r->klen != kl || memcmp(r + 1, k, kl)) continue;  /* hash collision */
        if (vl <= r->vcap) {                     /* duplicate key: overwrite in place */
            memcpy((char *)(r + 1) + kl, v, vl);
            r->vlen = (uint32_t)vl;
        } else {                                 /* bigger value: new copy, old one is garbage */
            tab[i] = FP(h) | arena_add(h, k, kl, v, vl);
        }
        return;
    }
}

/* Write this partition's buckets: dir gets each bucket's start offset, dat gets its records. */
static void emit_partition(Writer *dat, Writer *dir, uint64_t *datoff, unsigned B)
{
    size_t nb = (size_t)1 << (B - pbits);
    uint32_t *cnt = xcalloc(nb + 1, sizeof *cnt);
    uint32_t *order = xcalloc(nlive, sizeof *order);

    for (size_t i = 0; i <= tmask; i++)
        if (tab[i]) cnt[((REC(REF(tab[i]))->h >> (64 - B)) & (nb - 1)) + 1]++;
    for (size_t b = 1; b <= nb; b++) cnt[b] += cnt[b - 1];
    for (size_t i = 0; i <= tmask; i++)
        if (tab[i]) order[cnt[(REC(REF(tab[i]))->h >> (64 - B)) & (nb - 1)]++] = REF(tab[i]);
    /* now cnt[b] = end of bucket b in order[] */

    size_t j = 0;
    for (size_t b = 0; b < nb; b++) {
        wput(dir, datoff, sizeof *datoff);
        for (; j < cnt[b]; j++) {
            Rec *r = REC(order[j]);
            const char *k = (const char *)(r + 1);
            wput(dat, k, r->klen);
            wput(dat, "\t", 1);
            wput(dat, k + r->klen, r->vlen);
            wput(dat, "\n", 1);
            *datoff += (uint64_t)r->klen + r->vlen + 2;
        }
    }
    free(cnt);
    free(order);
}

/* Buckets ~ records/2 so a lookup reads a couple of lines; never fewer than the partitions. */
static unsigned pick_bits(uint64_t nrec)
{
    unsigned B = 1;
    while (B < 40 && ((uint64_t)1 << B) < nrec / 2) B++;
    return B < pbits ? pbits : B;
}

/* ---------- main ---------- */

int main(int argc, char **argv)
{
    const char *out = ".";
    int c;
    while ((c = getopt(argc, argv, "o:")) != -1) {
        if (c == 'o') out = optarg;
        else goto usage;
    }
    if (optind >= argc) {
usage:
        fprintf(stderr, "usage: createHash [-o idxdir] file1 [file2 ...]\n");
        return 2;
    }

    struct stat st;
    if (mkdir(out, 0777) < 0 && errno != EEXIST) die("cannot create %s: %s", out, strerror(errno));
    if (stat(out, &st) < 0 || !S_ISDIR(st.st_mode)) die("%s is not a directory", out);

    /* Validate every input up front so a typo fails before hours of work. */
    uint64_t total = 0;
    for (int i = optind; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        if (fd < 0) die("cannot open %s: %s", argv[i], strerror(errno));
        if (fstat(fd, &st) < 0 || S_ISDIR(st.st_mode)) die("%s is not a readable file", argv[i]);
        total += (uint64_t)st.st_size;
        close(fd);
    }
    while (pbits < MAX_PBITS && ((uint64_t)PART_TARGET << pbits) < total) pbits++;
    unsigned P = 1u << pbits;

    rbuf = xcalloc(rcap, 1);
    snprintf(idx_tmp, PATH_MAX, "%s/" IDX_NAME ".tmp", out);
    snprintf(dat_tmp, PATH_MAX, "%s/" DAT_NAME ".tmp", out);
    Writer dat, dir;
    wopen(&dat, dat_tmp, 4u << 20);
    wopen(&dir, idx_tmp, 1u << 20);
    struct idx_header hd = { .bits = 0 };
    memcpy(hd.magic, MAGIC, 8);
    wput(&dir, &hd, sizeof hd);                  /* placeholder, rewritten at the end */

    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < P + 32) {
        rl.rlim_cur = rl.rlim_max == RLIM_INFINITY || rl.rlim_max > P + 32 ? P + 32 : rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
    snprintf(tmpdir, PATH_MAX, "%s/.createHash.XXXXXX", out);
    if (!mkdtemp(tmpdir)) { tmpdir[0] = 0; die("cannot create temp dir in %s: %s", out, strerror(errno)); }

    size_t bufsz = (64u << 20) / P;              /* ~64 MB of partition buffers in total */
    parts = xcalloc(P, sizeof *parts);
    pcount = xcalloc(P, sizeof *pcount);
    char path[PATH_MAX];
    for (unsigned p = 0; p < P; p++) {
        part_path(path, p);
        nparts_made = p + 1;
        wopen(&parts[p], path, bufsz);
    }
    for (int i = optind; i < argc; i++) scan_file(argv[i], to_part);
    uint64_t nrec = 0;
    for (unsigned p = 0; p < P; p++) { wclose(&parts[p]); nrec += pcount[p]; }
    free(parts);

    uint64_t datoff = 0;
    unsigned B = pick_bits(nrec);
    for (unsigned p = 0; p < P; p++) {
        part_path(path, p);
        table_init(pcount[p]);
        scan_file(path, insert);
        unlink(path);                            /* free disk space as we go */
        emit_partition(&dat, &dir, &datoff, B);
    }
    wput(&dir, &datoff, sizeof datoff);          /* end of last bucket */
    wclose(&dat);
    wflush(&dir);
    hd.bits = B;
    if (pwrite(dir.fd, &hd, sizeof hd, 0) != (ssize_t)sizeof hd) die("write header: %s", strerror(errno));
    wclose(&dir);

    char final[PATH_MAX];
    snprintf(final, PATH_MAX, "%s/" DAT_NAME, out);
    if (rename(dat_tmp, final) < 0) die("rename %s: %s", final, strerror(errno));
    dat_tmp[0] = 0;
    snprintf(final, PATH_MAX, "%s/" IDX_NAME, out);
    if (rename(idx_tmp, final) < 0) die("rename %s: %s", final, strerror(errno));
    idx_tmp[0] = 0;
    cleanup();                                   /* removes the (now empty) temp dir */

    if (bad_lines)
        fprintf(stderr, "createHash: warning: skipped %llu line(s) without a TAB\n",
                (unsigned long long)bad_lines);
    return 0;
}
