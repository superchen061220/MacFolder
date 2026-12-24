"""Compare source-reading budgets across three Git trees. Requires tiktoken."""
import csv
import io
import statistics
import subprocess
import sys
import tarfile
from collections import defaultdict
from pathlib import Path

import tiktoken

MODULES = ("ui/FolderWindow", "ui/Renderer", "probe/ProbeWidget",
           "probe/ProbeRender", "probe/ProbeB5")


def snapshot(ref):
    git = ["git", "-C", str(Path(__file__).resolve().parents[2])]
    oid = subprocess.check_output(git + ["rev-parse", "--verify", "--end-of-options",
                                         ref + "^{commit}"], text=True).strip()
    buf = subprocess.check_output(git + ["archive", oid, "src"])
    with tarfile.open(fileobj=io.BytesIO(buf)) as archive:
        return {m.name[4:]: archive.extractfile(m).read().decode("utf-8-sig").splitlines()
                for m in archive if m.isfile() and m.name.endswith((".cpp", ".h"))}


def locations(tree, module, initial):
    result = defaultdict(list)
    for name, lines in sorted(tree.items()):
        if initial:
            if name != module + ".cpp" and not (module == "ui/FolderWindow" and name == module + ".h"):
                continue
        elif not (name.startswith(module + "/") and name.endswith(".cpp")):
            continue
        for i, line in enumerate(lines):
            key = line.strip()
            if len(key) >= 20 and not key.startswith(("#", "//", "*")):
                result[key].append((name, i))
    return result


def main(refs):
    if len(refs) != 3:
        sys.exit("usage: py measure-tokens.py INITIAL SPLIT MERGED > samples.csv")
    enc = tiktoken.get_encoding("o200k_base")

    def count(lines):
        return len(enc.encode_ordinary("\n".join(lines) + "\n"))

    trees = list(map(snapshot, refs))
    sizes = [{p: count(lines) for p, lines in tree.items()} for tree in trees]
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["initial", "split", "merged", "initial_file", "split_file", "merged_file",
                     "initial_31", "split_31", "merged_31"])
    rows = []
    for module in MODULES:
        indexes = [locations(t, module, j == 0) for j, t in enumerate(trees)]
        # One shared, unique code line nearest the midpoint of each split unit.
        by_file = defaultdict(list)
        for key, hits in indexes[1].items():
            if all(len(ix.get(key, [])) == 1 for ix in indexes):
                by_file[hits[0][0]].append(key)
        for name, keys in sorted(by_file.items()):
            center = len(trees[1][name]) / 2
            key = min(keys, key=lambda k: abs(indexes[1][k][0][1] - center))
            hits = [ix[key][0] for ix in indexes]
            row = [sizes[j][p] for j, (p, _) in enumerate(hits)]
            for tree, (p, i) in zip(trees, hits):
                lines = tree[p]
                start = max(0, min(i - 15, len(lines) - 31))
                row.append(count(lines[start:start + 31]))
            rows.append(row)
            writer.writerow([f"{p}@{i + 1}" for p, i in hits] + row)
    if not rows:
        sys.exit("No matching source locations")
    print("source totals", [sum(s.values()) for s in sizes], file=sys.stderr)
    print("samples", len(rows), "means", [round(statistics.mean(x), 1) for x in zip(*rows)],
          file=sys.stderr)


if __name__ == "__main__":
    main(sys.argv[1:])
