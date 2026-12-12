# External Hash

Programming Assignment Specification | Disk-Based Key-Value Index

## 1. Objective

Implement two independent command-line programs to construct and query a persistent disk-based hash index. The input data will exceed **10 GB**. Each program must use no more than **500 MB** of main memory (peak resident memory). Reading all key-value records into memory is prohibited.

## 2. Input Data

Each input file contains one record per line, using the exact format:

```
Key\tValue\n
```

The delimiter between Key and Value is one TAB character, and each record ends with a newline. Keys are case-sensitive. Neither field contains a TAB or newline. Different input files may contain the same key; **the last occurrence wins** (files processed in command-line order, records in file order).

```
apple<TAB>100
banana<TAB>200
orange<TAB>300
```

## 3. Program A: createHash

```
createHash [-o <dir>] file1 [file2 ...]
```

- Build a disk-based external hash index from one or more input files.
- Store all index/data files inside `<dir>`; if `-o` is omitted, use the current working directory.
- The program must support datasets larger than 10 GB without exceeding 500 MB of peak memory.
- The resulting index must be usable after createHash exits. The original input files must not be required for subsequent queries.
- Students may choose the hash function, bucket organization, collision-resolution strategy, and on-disk file format. Hash collisions must be handled correctly.
- Creating an index may replace prior index files, but must not delete unrelated files in the output directory.

```
./createHash -o ./hashdb data1.txt data2.txt
./createHash data1.txt
```

## 4. Program B: queryHash

```
queryHash [-o <dir>] "Key"
```

- Look up exactly one key in the previously generated index; use the current directory if `-o` is omitted.
- The query program must access the persisted hash index directly; scanning the entire original dataset or original input files is not allowed.

Required standard output (exactly):

| Key is absent | Key is present |
|---|---|
| `0\n` | `1\nValue\n` |

## 5. Correctness and Performance Rules

- **Dataset:** The evaluation dataset is larger than 10 GB; memory usage of either executable must never exceed 500 MB (peak RSS).
- **Index construction time:** Measured as elapsed wall-clock time to complete createHash, including writing the persistent index.
- **Lookup time:** Measured as elapsed wall-clock time for one invocation of queryHash, including process startup and disk access.
- **One-second threshold:** If any measured lookup takes more than 1.0 second, the Lookup Time component receives 0 points (out of 30). Exactly 1.0 second does not exceed the threshold.
- For valid lookups, stdout must contain only the specified result. Send diagnostics and error messages to stderr.
- Programs must handle invalid arguments, missing input files, invalid index directories, and I/O failures.

## 6. Evaluation Criteria

| Criterion | Weight |
|---|---|
| Correct index construction and lookup results | 50% |
| Time needed for index construction | 20% |
| Lookup time (over 1.0 s: 0/30 points) | 30% |
| **TOTAL** | **100%** |

Correctness is evaluated using present keys, absent keys, duplicate keys, and collision cases. Construction and lookup performance are measured on the instructor-provided test environment. Exceeding the 500 MB memory limit violates a mandatory requirement.

## 7. Submission

Submit the source code for both programs, a Makefile generating executables named createHash and queryHash, and a README.md explaining the hash function, disk organization, collision handling, and build/run instructions.
