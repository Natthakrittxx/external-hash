/* Shared by createHash and queryHash: file names, index header, hash function. */
#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>
#include <string.h>

#define IDX_NAME  "hash.idx"
#define DAT_NAME  "hash.dat"
#define MAGIC     "EXTHASH1"
#define NOT_FOUND "NA"

/* hash.idx = header + (2^bits + 1) uint64 offsets into hash.dat */
struct idx_header {
    char     magic[8];
    uint32_t bits;      /* number of buckets = 2^bits, bucket = top `bits` bits of hash */
    uint32_t pad;
};

static inline uint64_t hash64(const char *p, size_t n)
{
    const uint64_t m = 0x9E3779B97F4A7C15ULL;
    uint64_t h = (uint64_t)n * m, w;
    while (n >= 8) {
        memcpy(&w, p, 8);
        w *= 0xff51afd7ed558ccdULL;
        w ^= w >> 32;
        h = (h ^ w) * m;
        h ^= h >> 29;
        p += 8;
        n -= 8;
    }
    w = 0;
    memcpy(&w, p, n);
    h = (h ^ w) * m;
    /* murmur3 fmix64 finalizer: spreads entropy into the top bits used for bucketing */
    h ^= h >> 33; h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return h;
}

#endif
