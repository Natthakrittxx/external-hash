# External Hash

Disk-based key-value hash index for datasets larger than 10 GB, using at most 500 MB peak RAM.

Two programs:

- `createHash` builds a persistent hash index from `Key<TAB>Value` files.
- `queryHash` looks up one key in that index.

## Build

```sh
make
```

Produces `createHash` and `queryHash`.

## Usage

```sh
createHash [-o idxdir] file1 [file2 ...]   # default idxdir: current dir
queryHash  [-o idxdir] "Key"               # default idxdir: current dir
```

Example:

```sh
./createHash -o /hashdb data1.txt data2.txt
./queryHash -o /hashdb apple
```

- Duplicate keys: last occurrence wins (files in command-line order, then line order).
- Output (stdout): `1\nValue\n` if the key is present, `0\n` if absent. Errors go to stderr.

## Design

- **Hash function:** 64-bit multiply-xor hash. It reads the key 8 bytes at a time and finishes with murmur3's `fmix64`, which spreads the key's bits evenly into the top bits (`common.h`). The top bits pick the partition and the bucket.
- **Disk organization:** two files in `idxdir`:
  - `hash.idx`: 16-byte header (`EXTHASH1`, `bits`), then `2^bits + 1` little-endian `uint64` offsets. Bucket `b` covers bytes `[off[b], off[b+1])` of `hash.dat`.
  - `hash.dat`: records stored as `key\tvalue\n` and grouped by bucket. `bits` is set so there are about 2 records per bucket.
  - A lookup takes 3 `pread`s: the header, two offsets, then the bucket's bytes.
- **Collision handling:** each bucket is a contiguous chain. Keys that share a bucket (or even a full 64-bit hash) sit next to each other, and `queryHash` compares the full key bytes, so a collision cannot return the wrong value. While building, the in-memory table probes linearly and compares the full hash, then the length, then the key bytes.
- **Duplicates:** inputs are read in order with one thread, so the latest record for a key always replaces the earlier one, both in the partition files and in the dedupe table. Last occurrence wins.
- **Memory bound:** `createHash` makes two passes:
  1. Pass 1 streams every input through an 8 MB read buffer and appends each line to one of `P` temporary partition files, chosen by the top hash bits. `P` is a power of two sized so each partition gets about 8 MB of input; there are at most 4096. The partition write buffers total about 64 MB.
  2. Pass 2 runs up to 4 worker threads. Each takes the next partition, loads it into its own hash table (8 B per slot) and record arena, removes duplicate keys, and counting-sorts the records by bucket. Workers then append to `hash.dat`/`hash.idx` strictly in partition order, so both files are still written sequentially. Because partitions are a prefix of the bucket id, partition order is bucket order.
  - Peak RSS is about 165 MB at any input size. The arenas share a hard limit of 256 MB (64 MB per worker); only extremely skewed distinct data would reach it.
  - The index is written to `*.tmp` and then `rename`d into place. Only `hash.idx`, `hash.dat` and its own temp dir are touched.
- **Output:** a present key prints `1`, then its value on the next line (`1\nValue\n`). An absent key prints `0\n`. Both exit 0. Errors go to stderr with exit code 1 (2 for usage errors). Lines without a TAB are skipped, with a warning on stderr.

Measured (Apple Silicon, 1.8 GB / 40M records): build 5.0 s at 165 MB peak RSS; query < 10 ms at 1.4 MB RSS.

## Test

```sh
make test
```

Large realistic data (emails, URLs, hex ids, Thai keys, phones, long paths; 15% duplicate keys; edge-case file) with an answer key:

```sh
python3 gendata.py --size 12G --files 12 -o data   # ~80 s, writes data/*.txt + data/probes.tsv
sh bench.sh data                                    # build time, peak RSS, checks every probe
```

See `REQUIREMENTS.md` for the full spec.
