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
queryHash  [-i idxdir] "Key"               # default idxdir: current dir
```

Example:

```sh
./createHash -o /hashdb data1.txt data2.txt
./queryHash -i /hashdb apple
```

- Duplicate keys: last occurrence wins (files in command-line order, then line order).
- Value is printed to stdout. Errors go to stderr.

## Design

- **Hash function:** 64-bit multiply-xor hash. It reads the key 8 bytes at a time and finishes with murmur3's `fmix64`, which spreads the key's bits evenly into the top bits (`common.h`). The top bits pick the partition and the bucket.
- **Disk organization:** two files in `idxdir`:
  - `hash.idx`: 16-byte header (`EXTHASH1`, `bits`), then `2^bits + 1` little-endian `uint64` offsets. Bucket `b` covers bytes `[off[b], off[b+1])` of `hash.dat`.
  - `hash.dat`: records stored as `key\tvalue\n` and grouped by bucket. `bits` is set so there are about 2 records per bucket.
  - A lookup takes 3 `pread`s: the header, two offsets, then the bucket's bytes.
- **Collision handling:** each bucket is a contiguous chain. Keys that share a bucket (or even a full 64-bit hash) sit next to each other, and `queryHash` compares the full key bytes, so a collision cannot return the wrong value. While building, the in-memory table probes linearly and compares the full hash, then the length, then the key bytes.
- **Duplicates:** inputs are read in order with one thread, so the latest record for a key always replaces the earlier one, both in the partition files and in the dedupe table. Last occurrence wins.
- **Memory bound:** `createHash` makes two passes:
  1. Pass 1 streams every input through an 8 MB read buffer and appends each line to one of `P` temporary partition files, chosen by the top hash bits. `P` is a power of two sized so each partition gets about 32 MB of input; there are at most 4096. The partition write buffers total about 64 MB.
  2. Pass 2 loads one partition at a time into a hash table (8 B per slot) and a record arena, removes duplicate keys, counting-sorts the records by bucket, and appends them to `hash.dat`/`hash.idx`. Because partitions are a prefix of the bucket id, both files are written sequentially.
  - Peak RSS is about 150 MB at any input size. The arena has a hard limit of 256 MB per partition; only extremely skewed distinct data would reach it.
  - The index is written to `*.tmp` and then `rename`d into place. Only `hash.idx`, `hash.dat` and its own temp dir are touched.
- **Output:** a present key prints its value. An absent key prints `NA`. Both exit 0. Errors go to stderr with exit code 1 (2 for usage errors). Lines without a TAB are skipped, with a warning on stderr.

Measured (Apple Silicon, 1.8 GB / 40M records): build 7.3 s at 151 MB peak RSS; query < 10 ms at 1.4 MB RSS.

## Test

```sh
make test
```

See `REQUIREMENTS.md` for the full spec.
