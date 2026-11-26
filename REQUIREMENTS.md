# External Hash

Programming Assignment Specification | Disk-Based Key-Value Index

> Transcribed from low-resolution screenshots (240px wide). Items marked **[?]** were hard to read — verify against original PDF.

## 1. Objective

Implement two independent command-line programs to construct and query a persistent disk-based hash index. The input data will exceed **10 GB**. Each program must use no more than **500 MB** of main memory (peak resident memory). Reading all input records into memory is prohibited.

## 2. Input Data

Each input file contains one record per line, using the format:

```
Key<TAB>Value
```

The delimiter between Key and Value is one TAB character, and each record ends with a newline. Keys are case-sensitive. Neither field contains a TAB or newline. Different input files may contain the same key; **the last occurrence wins** (files processed in command-line order, records in file order).

Example:

```
apple	99
banana	180
orange	45
```
**[?]** exact example values

## 3. Program A: createHash

```
createHash [-o idxdir] file1 [file2 ...]
```

- Build a disk-based external hash index from one or more input files.
- Store index/data files in `idxdir`; if `-o` is omitted, use the current working directory.
- Must support datasets larger than 10 GB without exceeding 500 MB peak memory.
- Resulting index must be usable after `createHash` exits. Original input files must not be required for subsequent queries.
- Students may choose hash function, bucket organization, collision resolution strategy, and on-disk file format. Hash collisions must be handled correctly.
- Creating an index may replace prior index files, but must not delete unrelated files in the output directory.

Examples:

```
createHash -o /hashdb data1.txt data2.txt
createHash data.txt
```

## 4. Program B: queryHash

```
queryHash [-i idxdir] "Key"
```

- Look up exactly one key in the previously generated index; use the current directory if `-i` is omitted.
- Query program must access the persisted hash index directly. Scanning the entire original dataset or original input files is not allowed.

Required standard output (exactly):

| Case | Output |
|---|---|
| Key is absent | **[?]** e.g. `NA` / not-found marker |
| Key is present | the Value **[?]** |

## 5. Correctness and Performance Rules

- **Dataset:** evaluation dataset is larger than 10 GB; memory usage of either executable must never exceed 500 MB peak RSS.
- **Index construction time:** elapsed wall-clock time to complete `createHash`, including writing the persistent index.
- **Lookup time:** elapsed wall-clock time for one invocation of `queryHash`, including process startup and disk access.
- **[?]** Rule about lookup time threshold / scoring (approx. "lookups must complete within ~1–3 seconds").
- **[?]** For valid lookups, stdout must contain only the required output; errors/diagnostics go to stderr.
- Programs must handle invalid arguments, missing input files, invalid index directories, and I/O failures.

## 6. Evaluation Criteria

| Criteria | Weight |
|---|---|
| Correct index construction and lookup results | 50% |
| Time needed for index construction | 20% |
| Time needed for lookup **[?]** (1 to 1000 probes) | 30% |
| **TOTAL** | **100%** |

Correctness is evaluated using present keys, absent keys, duplicated keys, and collision cases. Construction and lookup performance are measured on the instructor-provided test environment. Exceeding the 500 MB memory limit violates a mandatory requirement.

## 7. Submission

Submit the source code for both programs, a **Makefile** generating executables named `createHash` and `queryHash`, and a **README.md** explaining the hash function, disk organization, collision handling, and build/run instructions.
