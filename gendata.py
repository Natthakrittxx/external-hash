#!/usr/bin/env python3
"""Generate realistic Key<TAB>Value test data plus an answer key of probes.

    python3 gendata.py --size 12G --files 12 -o data

Writes data/part-000.txt ... (generated in parallel), data/zz-edge.txt (edge
cases, meant to be passed LAST), and data/probes.tsv: kind<TAB>key<TAB>expected.
Expected values already apply "last occurrence wins" across all files, in
sorted filename order (so `createHash data/*.txt` is the right call).

Key families (mixed, all UTF-8): emails, URLs, uuid-like hex, Thai words,
phone numbers, long file paths. Values: JSON, CSV-ish, numbers, prose, Thai,
and rare 2-8 KB blobs. About --dup of records re-emit an earlier key with a
new value, inside one file and across files.
"""
import argparse, os, random, sys
from multiprocessing import Pool

FIRST = "somchai anong james maria wei yuki ahmed olga lucas priya noah emma kenji fatima ivan".split()
LAST = "srisuk tanaka smith garcia chen kim novak silva patel mueller rossi nguyen jones dubois".split()
DOMAINS = "gmail.com yahoo.co.th outlook.com chula.ac.th example.org company.co.th mail.ru proton.me".split()
SITES = "shop.example.com news.example.org api.service.io cdn.static.net th.wikipedia.org blog.dev".split()
WORDS = ("data index hash bucket disk record query table stream batch merge order user product "
         "price stock report sales region month value cache page block file node").split()
THAI = "สวัสดี ข้าว น้ำ บ้าน รถไฟ แมว หมา ทะเล ภูเขา กรุงเทพ เชียงใหม่ ตลาด ร้านค้า ราคา".split()
CITIES = "Bangkok,Chiang Mai,Tokyo,Berlin,São Paulo,Lagos,Toronto,Hà Nội,Seoul,Paris".split(",")
M64 = (1 << 64) - 1


def mix(x):
    """Bijective 64-bit mixer (splitmix64 finalizer): distinct ids -> distinct outputs."""
    x = (x + 0x9E3779B97F4A7C15) & M64
    x = ((x ^ (x >> 30)) * 0xBF58476D1CE4E5B9) & M64
    x = ((x ^ (x >> 27)) * 0x94D049BB133111EB) & M64
    return x ^ (x >> 31)


def key_of(i):
    """Injective id -> key; the six families have disjoint shapes, so no cross-family clashes."""
    h, f = mix(i), i % 6
    if f == 0:
        return f"{FIRST[h % 15]}.{LAST[(h >> 8) % 14]}{i}@{DOMAINS[(h >> 16) % 8]}"
    if f == 1:
        return f"https://{SITES[h % 6]}/{WORDS[(h >> 8) % 26]}/{i:x}"
    if f == 2:
        return f"{h:016x}-{mix(h):016x}"
    if f == 3:
        return f"{THAI[h % 14]}_{i}"
    if f == 4:
        return f"+66{i:011d}"
    parts = "/".join(WORDS[(h >> s) % 26] for s in range(0, 8 * (3 + h % 6), 8))
    return f"/data/{parts}/{i}.parquet"


def value_of(i, ver):
    """Deterministic value; ver is unique per record, so re-emitted keys get new values."""
    h = mix(i * 0x100000001B3 ^ ver)
    t = h % 10
    if h % 10007 == 0:  # rare big value, 2-8 KB
        return f"blob v{ver} " + " ".join(WORDS[(h >> (s % 56)) % 26] for s in range(400 + h % 1200))
    if t < 3:
        return (f'{{"sku":"P{h % 99999:05d}","price":{h % 50000 / 100:.2f},'
                f'"qty":{(h >> 20) % 500},"ver":{ver}}}')
    if t < 5:
        return f"{FIRST[h % 15].title()} {LAST[(h >> 8) % 14].title()},{CITIES[(h >> 16) % 10]},{ver}"
    if t < 7:
        return str((h >> 3) % 10**12)
    if t < 9:
        n = 5 + (h >> 40) % 30
        return " ".join(WORDS[(h >> (s % 56)) % 26] for s in range(n)) + f" #{ver}"
    return f"{THAI[h % 14]} {THAI[(h >> 8) % 14]} ราคา {(h >> 16) % 1000} บาท v{ver}"


def gen_file(job):
    k, n_new, n_dup, outdir, seed, probe_ids = job
    rng = random.Random(seed * 1000003 + k)
    base, out, last = k * n_new, [], {}  # file k introduces ids [base, base + n_new)
    vbase = k * 2 * (n_new + n_dup)     # versions: unique per record, increasing in file order
    total = n_new + n_dup
    # guaranteed cross-file dupes: re-emit ~30% of earlier files' probe keys at random lines
    forced = {rng.randrange(total): p for p in probe_ids if p < base and rng.random() < 0.3}
    probe_ids = set(probe_ids)
    nxt = 0
    path = os.path.join(outdir, f"part-{k:03d}.txt")
    with open(path, "w", encoding="utf-8", buffering=1 << 22) as fp:
        for line in range(total):
            # new keys and dupes interleaved; dupes pick any key already emitted
            # exact count: pick "new" with prob remaining_new / remaining_lines
            if base + nxt == 0 or rng.random() * (total - line) < n_new - nxt:
                i = base + nxt
                nxt += 1
            else:
                i = rng.randrange(base + nxt)
            recs = [(i, vbase + 2 * line)]
            if line in forced:
                recs.append((forced[line], vbase + 2 * line + 1))
            for i, ver in recs:
                out.append(f"{key_of(i)}\t{value_of(i, ver)}\n")
                if i in probe_ids:
                    n = last.get(i, (0, 0))[1]
                    last[i] = (ver, n + 1)
            if len(out) >= 20000:
                fp.write("".join(out))
                out.clear()
        fp.write("".join(out))
    return k, last, os.path.getsize(path)


def edge_cases():
    """(line, expected-lookups) for zz-edge.txt; passed last, so these values win."""
    lines = [
        "hello world\tvalue with  two  spaces",
        "a\tsingle-char key",
        "007\tleading zeros",
        "7\tno leading zeros",
        "Apple\tcapital A",
        "apple\tlower a",
        "APPLE\tall caps",
        "key=with=equals\t{\"json\": [1, 2, 3], \"s\": \"x=y\"}",
        "ไทย ภาษา\tคีย์ภาษาไทยมีช่องว่าง",
        "emoji🔑\tvalue 🚀 with emoji",
        "k\\t literal backslash-t\tback\\slash",
        "",                                       # empty line: skipped
        "no tab on this line",                    # malformed: skipped
        f"{'L' * 1000}\t1000-byte key",
        f"bigvalue\t{'V' * 100000}",
        # near-miss family: same 8-byte prefix, prefixes of each other, case/space variants
        "abcdefgh\tnm-8", "abcdefgh1\tnm-9a", "abcdefgh2\tnm-9b", "abcdefg\tnm-7",
        "abcdefgh12345678\tnm-16", "abcdefgh12345679\tnm-16b", "Abcdefgh1\tnm-cap",
        " abcdefgh\tnm-lead-space", "abcdefgh \tnm-trail-space",
        "dup-in-edge\tfirst", "dup-in-edge\tsecond", "dup-in-edge\tthird (wins)",
        f"{key_of(0)}\toverridden by edge file",  # key 0 always exists in part-000
    ]
    want = {}
    for ln in lines:
        if "\t" in ln:
            kk, v = ln.split("\t", 1)
            want[kk] = v
    return lines, want


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--size", default="1G", help="total size, e.g. 500M, 12G (default 1G)")
    ap.add_argument("--files", type=int, default=4)
    ap.add_argument("--dup", type=float, default=0.15, help="fraction of records that re-emit a key")
    ap.add_argument("--probes", type=int, default=1000, help="probes per kind")
    ap.add_argument("--seed", type=int, default=42)
    ap.add_argument("-o", "--outdir", default="data")
    a = ap.parse_args()

    units = {"K": 1 << 10, "M": 1 << 20, "G": 1 << 30}
    s = a.size.upper().rstrip("B")
    size = int(float(s[:-1]) * units[s[-1]]) if s[-1] in units else int(s)

    # average line length, measured on a sample, sizes the record count
    rs = random.Random(a.seed)
    sample = [rs.randrange(max(1, size // 100)) for _ in range(50000)]
    avg = sum(len(f"{key_of(i)}\t{value_of(i, i)}\n".encode()) for i in sample) / len(sample)
    per_file = max(1, int(size / a.files / avg))
    n_dup = int(per_file * a.dup)
    n_new = per_file - n_dup

    rng = random.Random(a.seed)
    n_ids = a.files * n_new
    present = rng.sample(range(n_ids), min(a.probes, n_ids))
    absent = rng.sample(range(n_ids, 2 * n_ids), a.probes)  # ids never emitted

    os.makedirs(a.outdir, exist_ok=True)
    print(f"{a.files} files x {per_file:,} records (~{avg:.0f} B/line, {a.dup:.0%} dupes) -> {a.outdir}/",
          file=sys.stderr)
    jobs = [(k, n_new, n_dup, a.outdir, a.seed, present) for k in range(a.files)]
    last = {}  # probe id -> (last ver, times emitted)
    total = 0
    with Pool(min(a.files, os.cpu_count() or 4)) as pool:
        for k, lst, sz in sorted(pool.imap_unordered(gen_file, jobs)):
            for i, (ver, n) in lst.items():  # file order: later file's version wins
                last[i] = (ver, last.get(i, (0, 0))[1] + n)
            total += sz
            print(f"  part-{k:03d}.txt  {sz / 2**20:,.0f} MB", file=sys.stderr)

    lines, edge_want = edge_cases()
    with open(os.path.join(a.outdir, "zz-edge.txt"), "w", encoding="utf-8") as fp:
        fp.write("\n".join(lines))  # no trailing newline on purpose
    k0 = key_of(0)

    rows = []
    for i in present:
        ver, n = last[i]
        rows.append(("dup" if n > 1 else "present", key_of(i), value_of(i, ver)))
    rows += [("absent", key_of(i), "NA") for i in absent]
    for i in present[: a.probes // 4]:   # variants that no family can produce
        kk = key_of(i)
        rows += [("absent", kk + " ", "NA"), ("absent", " " + kk, "NA")]
        if kk.upper() != kk:
            rows.append(("absent", kk.upper(), "NA"))
    rows += [("edge", kk, v) for kk, v in edge_want.items()]
    rows += [("absent", kk, "NA") for kk in ("abcdefgh123", "abcdefg ", "aPPLE", "dup-in", "L" * 999)]
    rows = [r for r in rows if r[1] != k0 or r[0] == "edge"]
    with open(os.path.join(a.outdir, "probes.tsv"), "w", encoding="utf-8") as fp:
        fp.writelines(f"{kind}\t{kk}\t{v}\n" for kind, kk, v in rows)
    print(f"total {total / 2**30:.2f} GB, {len(rows)} probes -> {a.outdir}/probes.tsv", file=sys.stderr)


if __name__ == "__main__":
    main()
