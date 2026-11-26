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

> TODO: fill in once implemented.

- **Hash function:** _TBD_
- **Disk organization:** _TBD_ (index/data file layout, bucket format)
- **Collision handling:** _TBD_
- **Memory bound:** _TBD_ (how createHash stays under 500 MB)

See `REQUIREMENTS.md` for the full spec.
