/*
 * createHash [-o idxdir] file1 [file2 ...]
 *
 * Pass 1: hash every key, append the line to partition file (top pbits of hash).
 * Pass 2: NTHREADS workers each take the next partition, dedupe it in their own
 *         in-memory hash table (last occurrence wins), counting-sort records by
 *         bucket (top B bits of hash), then wait their turn and append them to
 *         hash.dat and their bucket start offsets to hash.idx.
 * Partitions are a prefix of the bucket id and are written in order, so both
 * output files are written sequentially.
 */
#include "common.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define PART_TARGET (8ULL << 20)    /* aim for ~8 MB of input per partition */
#define MAX_PBITS   12              /* at most 4096 partitions */
#define READ_BUF    (8u << 20)      /* pass 1 read buffer */
#define PART_BUF    (1u << 20)      /* pass 2 read buffer, per worker */
#define MAX_THREADS 4
#define ARENA_MAX   (64ULL << 20)   /* distinct data held per worker (4 x 64 = 256 MB) */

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
    static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&once);                  /* first failing thread reports and exits */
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

/* ---------- per-thread state ---------- */

/* Arena record, 8-byte aligned: header, key bytes, value bytes (vcap reserved). */
typedef struct { uint64_t h; uint32_t klen, vlen, vcap, pad; } Rec;

typedef struct {
    char *rbuf;                 /* read buffer */
    size_t rcap;
    char *arena;                /* Rec records of the current partition */
    size_t alen, acap;
    uint64_t *tab;              /* slot = (top 32 bits of hash) | (arena offset / 8 + 1); 0 = empty */
    size_t tmask, nlive;
    uint32_t *cnt, *order;      /* counting sort output: cnt[b] = end of bucket b in order[] */
} Ctx;

#define FP(h)       ((h) & 0xFFFFFFFF00000000ULL)
#define REF(s)      ((uint32_t)(s))
#define REC(c, ref) ((Rec *)((c)->arena + ((size_t)(ref) - 1) * 8))

/* ---------- line scanner ---------- */

typedef void (*rec_fn)(Ctx *c, const char *k, size_t kl, const char *v, size_t vl);

static uint64_t bad_lines;      /* pass 1 only (single thread): partition files have no bad lines */

static void one_line(Ctx *c, const char *p, size_t n, rec_fn fn)
{
    if (!n) return;
    const char *t = memchr(p, '\t', n);
    if (!t) { bad_lines++; return; }
    fn(c, p, (size_t)(t - p), t + 1, n - (size_t)(t - p) - 1);
}

static void scan_file(Ctx *c, const char *path, rec_fn fn)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) die("cannot open %s: %s", path, strerror(errno));
    size_t have = 0;
    for (;;) {
        if (have == c->rcap) {                  /* one line longer than the buffer */
            c->rcap *= 2;
            if (!(c->rbuf = realloc(c->rbuf, c->rcap))) die("out of memory: line too long in %s", path);
        }
        ssize_t r = read(fd, c->rbuf + have, c->rcap - have);
        if (r < 0) {
            if (errno == EINTR) continue;
            die("read %s: %s", path, strerror(errno));
        }
        if (r == 0) break;
        have += (size_t)r;
        char *p = c->rbuf, *end = c->rbuf + have, *nl;
        while ((nl = memchr(p, '\n', (size_t)(end - p)))) {
            one_line(c, p, (size_t)(nl - p), fn);
            p = nl + 1;
        }
        have = (size_t)(end - p);
        memmove(c->rbuf, p, have);
    }
    if (have) one_line(c, c->rbuf, have, fn);   /* last line without trailing newline */
    close(fd);
}

/* ---------- pass 1: partitioning ---------- */

static unsigned pbits;
static Writer *parts;
static uint64_t *pcount;

static void to_part(Ctx *c, const char *k, size_t kl, const char *v, size_t vl)
{
    (void)c;
    uint64_t h = hash64(k, kl);
    unsigned p = pbits ? (unsigned)(h >> (64 - pbits)) : 0;
    Writer *w = &parts[p];
    wput(w, k, (size_t)(v - k) + vl);           /* key, TAB, value are contiguous in the read buffer */
    wput(w, "\n", 1);
    pcount[p]++;
}

/* ---------- pass 2: in-memory dedupe table ---------- */

static uint64_t arena_add(Ctx *c, uint64_t h, const char *k, size_t kl, const char *v, size_t vl)
{
    size_t need = (sizeof(Rec) + kl + vl + 7) & ~(size_t)7;
    if (c->alen + need > c->acap) {
        size_t nc = c->acap ? c->acap : (1u << 20);
        while (nc < c->alen + need) nc *= 2;
        if (nc > ARENA_MAX) nc = ARENA_MAX;
        if (c->alen + need > nc)
            die("a partition holds more than %llu MB of distinct data (extremely skewed input)",
                ARENA_MAX >> 20);
        if (!(c->arena = realloc(c->arena, nc))) die("out of memory (arena)");
        c->acap = nc;
    }
    Rec *r = (Rec *)(c->arena + c->alen);
    r->h = h;
    r->klen = (uint32_t)kl;
    r->vlen = (uint32_t)vl;
    r->vcap = (uint32_t)(need - sizeof(Rec) - kl);
    memcpy(r + 1, k, kl);
    memcpy((char *)(r + 1) + kl, v, vl);
    uint64_t ref = c->alen / 8 + 1;
    c->alen += need;
    return ref;
}

static void table_init(Ctx *c, uint64_t expect)
{
    if (expect > (1u << 22)) expect = 1u << 22;  /* duplicate-heavy partitions start small, grow */
    size_t n = 1024;
    while (n < expect * 2) n *= 2;
    free(c->tab);
    c->tab = xcalloc(n, sizeof *c->tab);
    c->tmask = n - 1;
    c->nlive = 0;
    c->alen = 0;
}

static void table_grow(Ctx *c)
{
    size_t n = (c->tmask + 1) * 2, mask = n - 1;
    uint64_t *t = xcalloc(n, sizeof *t);
    for (size_t i = 0; i <= c->tmask; i++) {
        if (!c->tab[i]) continue;
        size_t j = REC(c, REF(c->tab[i]))->h & mask;
        while (t[j]) j = (j + 1) & mask;
        t[j] = c->tab[i];
    }
    free(c->tab);
    c->tab = t;
    c->tmask = mask;
}

static void insert(Ctx *c, const char *k, size_t kl, const char *v, size_t vl)
{
    uint64_t h = hash64(k, kl);
    for (size_t i = h & c->tmask;; i = (i + 1) & c->tmask) {
        uint64_t s = c->tab[i];
        if (!s) {
            c->tab[i] = FP(h) | arena_add(c, h, k, kl, v, vl);
            if (++c->nlive * 2 > c->tmask + 1) table_grow(c);
            return;
        }
        if (FP(s) != FP(h)) continue;
        Rec *r = REC(c, REF(s));
        if (r->h != h || r->klen != kl || memcmp(r + 1, k, kl)) continue;  /* hash collision */
        if (vl <= r->vcap) {                     /* duplicate key: overwrite in place */
            memcpy((char *)(r + 1) + kl, v, vl);
            r->vlen = (uint32_t)vl;
        } else {                                 /* bigger value: new copy, old one is garbage */
            c->tab[i] = FP(h) | arena_add(c, h, k, kl, v, vl);
        }
        return;
    }
}

/* Order live records by local bucket. Runs in parallel; only write_partition is serialized. */
static void sort_partition(Ctx *c, unsigned B)
{
    size_t nb = (size_t)1 << (B - pbits);
    c->cnt = xcalloc(nb + 1, sizeof *c->cnt);
    c->order = xcalloc(c->nlive, sizeof *c->order);
    for (size_t i = 0; i <= c->tmask; i++)
        if (c->tab[i]) c->cnt[((REC(c, REF(c->tab[i]))->h >> (64 - B)) & (nb - 1)) + 1]++;
    for (size_t b = 1; b <= nb; b++) c->cnt[b] += c->cnt[b - 1];
    for (size_t i = 0; i <= c->tmask; i++)
        if (c->tab[i]) c->order[c->cnt[(REC(c, REF(c->tab[i]))->h >> (64 - B)) & (nb - 1)]++] = REF(c->tab[i]);
    free(c->tab);                               /* not needed for writing: free before waiting */
    c->tab = NULL;
}

/* Write this partition's buckets: dir gets each bucket's start offset, dat gets its records. */
static void write_partition(Ctx *c, Writer *dat, Writer *dir, uint64_t *datoff, unsigned B)
{
    size_t nb = (size_t)1 << (B - pbits), j = 0;
    for (size_t b = 0; b < nb; b++) {
        wput(dir, datoff, sizeof *datoff);
        for (; j < c->cnt[b]; j++) {
            Rec *r = REC(c, c->order[j]);
            const char *k = (const char *)(r + 1);
            wput(dat, k, r->klen);
            wput(dat, "\t", 1);
            wput(dat, k + r->klen, r->vlen);
            wput(dat, "\n", 1);
            *datoff += (uint64_t)r->klen + r->vlen + 2;
        }
    }
    free(c->cnt);
    free(c->order);
}

/* Buckets ~ records/2 so a lookup reads a couple of lines; never fewer than the partitions. */
static unsigned pick_bits(uint64_t nrec)
{
    unsigned B = 1;
    while (B < 40 && ((uint64_t)1 << B) < nrec / 2) B++;
    return B < pbits ? pbits : B;
}

/* ---------- pass 2 workers ---------- */

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t turn_cv = PTHREAD_COND_INITIALIZER;
static unsigned next_part, turn, out_bits;
static Writer dat, dir;
static uint64_t datoff;

static void *worker(void *arg)
{
    Ctx *c = arg;
    char path[PATH_MAX];
    for (;;) {
        pthread_mutex_lock(&mu);
        unsigned p = next_part++;
        pthread_mutex_unlock(&mu);
        if (p >= 1u << pbits) return NULL;

        part_path(path, p);
        table_init(c, pcount[p]);
        scan_file(c, path, insert);
        unlink(path);                           /* free disk space as we go */
        sort_partition(c, out_bits);

        /* Partitions are handed out in order, so partition `turn` is always being worked on. */
        pthread_mutex_lock(&mu);
        while (turn != p) pthread_cond_wait(&turn_cv, &mu);
        pthread_mutex_unlock(&mu);
        write_partition(c, &dat, &dir, &datoff, out_bits);
        pthread_mutex_lock(&mu);
        turn++;
        pthread_cond_broadcast(&turn_cv);
        pthread_mutex_unlock(&mu);
    }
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

    snprintf(idx_tmp, PATH_MAX, "%s/" IDX_NAME ".tmp", out);
    snprintf(dat_tmp, PATH_MAX, "%s/" DAT_NAME ".tmp", out);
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

    /* pass 1 */
    Ctx in = { .rbuf = xcalloc(READ_BUF, 1), .rcap = READ_BUF };
    size_t bufsz = (64u << 20) / P;              /* ~64 MB of partition buffers in total */
    parts = xcalloc(P, sizeof *parts);
    pcount = xcalloc(P, sizeof *pcount);
    char path[PATH_MAX];
    for (unsigned p = 0; p < P; p++) {
        part_path(path, p);
        nparts_made = p + 1;
        wopen(&parts[p], path, bufsz);
    }
    for (int i = optind; i < argc; i++) scan_file(&in, argv[i], to_part);
    uint64_t nrec = 0;
    for (unsigned p = 0; p < P; p++) { wclose(&parts[p]); nrec += pcount[p]; }
    free(parts);
    free(in.rbuf);

    /* pass 2 */
    unsigned T = MAX_THREADS;                    /* spare workers exit when partitions run out */
    out_bits = pick_bits(nrec);
    pthread_t th[MAX_THREADS];
    Ctx ctx[MAX_THREADS] = {{0}};
    for (unsigned t = 0; t < T; t++) {
        ctx[t].rbuf = xcalloc(PART_BUF, 1);
        ctx[t].rcap = PART_BUF;
        if (pthread_create(&th[t], NULL, worker, &ctx[t])) die("cannot start thread");
    }
    for (unsigned t = 0; t < T; t++) pthread_join(th[t], NULL);

    wput(&dir, &datoff, sizeof datoff);          /* end of last bucket */
    wclose(&dat);
    wflush(&dir);
    hd.bits = out_bits;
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
