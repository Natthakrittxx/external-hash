/*
 * gen_file.c - Generate a large text file (e.g. 10 GB) for testing esort,
 * while using very little RAM (~4 MB buffer, far below 500 MB).
 *
 * Each line = key<TAB>value<NEWLINE>
 *   key   = random lowercase word (3-12 chars)
 *   value = random lowercase word (3-12 chars)
 *
 * Build:  gcc -O2 -o gen_file gen_file.c
 * Usage:  ./gen_file <output.txt> <size_in_GB> [seed]
 * Example: ./gen_file data_10gb.txt 10
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUF_SIZE (4 * 1024 * 1024)   /* 4 MB write buffer */

static unsigned long long rng_state;

static inline unsigned long long xorshift64(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}

int main(int argc, char *argv[]) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <output.txt> <size_in_GB> [seed]\n", argv[0]);
        return 1;
    }

    const char *out_name = argv[1];
    double gb = atof(argv[2]);
    if (gb <= 0) {
        fprintf(stderr, "size_in_GB must be > 0\n");
        return 1;
    }
    rng_state = (argc >= 4) ? strtoull(argv[3], NULL, 10) : 88172645463325252ULL;
    if (rng_state == 0) rng_state = 1;

    unsigned long long target = (unsigned long long)(gb * 1024.0 * 1024.0 * 1024.0);

    FILE *fp = fopen(out_name, "wb");
    if (!fp) { perror("fopen"); return 1; }

    char *buf = malloc(BUF_SIZE);
    if (!buf) { perror("malloc"); fclose(fp); return 1; }

    unsigned long long written = 0, lines = 0;
    size_t pos = 0;
    int last_pct = -1;

    while (written < target) {
        unsigned long long r = xorshift64();
        int klen = 3 + (int)(r % 10);            /* key length 3..12 */
        int vlen = 3 + (int)((r >> 8) % 10);     /* value length 3..12 */
        int total = klen + 1 + vlen + 1;         /* key \t value \n */

        /* stop before exceeding target; file ends on a full key\tvalue line */
        if ((unsigned long long)total > target - written) break;

        if (pos + total > BUF_SIZE) {             /* flush buffer to disk */
            if (fwrite(buf, 1, pos, fp) != pos) { perror("fwrite"); return 1; }
            pos = 0;
        }

        for (int i = 0; i < klen; i++) buf[pos++] = 'a' + (char)(xorshift64() % 26);
        buf[pos++] = '\t';
        for (int i = 0; i < vlen; i++) buf[pos++] = 'a' + (char)(xorshift64() % 26);
        buf[pos++] = '\n';
        written += total;
        lines++;

        int pct = (int)(written * 100 / target);
        if (pct != last_pct && pct % 5 == 0) {
            fprintf(stderr, "\r%3d%%  (%.2f GB)", pct, written / 1073741824.0);
            last_pct = pct;
        }
    }

    if (pos > 0 && fwrite(buf, 1, pos, fp) != pos) { perror("fwrite"); return 1; }

    free(buf);
    fclose(fp);
    fprintf(stderr, "\nDone: %s  %llu bytes, %llu lines\n", out_name, written, lines);
    return 0;
}
