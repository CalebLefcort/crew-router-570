"""Cross-check drive-time tables built by build_matrix against an independent
shortest-path computation (SciPy's Dijkstra) for a few random rows.

For tables built with --traffic, pass the same profile: each hour's table is
checked against Dijkstra with every edge slowed by its road class's factor.
"""

import argparse
import csv
import struct
import sys

import numpy as np
from scipy.sparse import csr_matrix
from scipy.sparse.csgraph import dijkstra

CLASSES = ["motorway", "trunk", "primary", "secondary", "tertiary", "local"]


def load_graph(path):
    with open(path, "rb") as f:
        magic = f.read(8)
        if magic not in (b"CRGRAPH1", b"CRGRAPH2"):
            raise ValueError(f"{path} is not a crew-router graph file")
        n, m = struct.unpack("<QQ", f.read(16))
        np.fromfile(f, dtype="<f8", count=2 * n)  # lat, lon (unused)
        offsets = np.fromfile(f, dtype="<u8", count=n + 1).astype(np.int64)
        targets = np.fromfile(f, dtype="<u4", count=m)
        seconds = np.fromfile(f, dtype="<f4", count=m).astype(np.float64)
        road_class = np.fromfile(f, dtype="u1", count=m) if magic == b"CRGRAPH2" else np.full(m, 5, "u1")
    return n, offsets, targets, seconds, road_class


def load_matrix(path):
    with open(path, "rb") as f:
        magic = f.read(8)
        (n,) = struct.unpack("<Q", f.read(8))
        if magic == b"CRMATRX1":
            slots, first, length = 1, 0, 24 * 60
        elif magic == b"CRMATRX2":
            slots, first, length = struct.unpack("<Iii", f.read(12))
        else:
            raise ValueError(f"{path} is not a crew-router matrix file")
        data = np.fromfile(f, dtype="<f4", count=slots * n * n).reshape(slots, n, n)
    return data, first, length


def load_profile(path):
    rows = [line for line in open(path) if line.strip() and not line.startswith("#")]
    reader = csv.DictReader(rows)
    return [np.array([float(r[c]) for c in CLASSES]) for r in reader]


def load_nodes(path):
    with open(path) as f:
        rows = csv.reader(line for line in f if not line.startswith("#"))
        next(rows)  # header
        return np.array([int(r[2]) for r in rows])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("graph")
    parser.add_argument("instance")
    parser.add_argument("matrix")
    parser.add_argument("--traffic", help="profile CSV the tables were built with")
    parser.add_argument("--rows", type=int, default=5)
    parser.add_argument("--seed", type=int, default=0)
    args = parser.parse_args()

    n, offsets, targets, seconds, road_class = load_graph(args.graph)
    nodes = load_nodes(args.instance)
    tables, _, slot_len_min = load_matrix(args.matrix)
    if tables.shape[1] != len(nodes):
        print(f"matrix has {tables.shape[1]} points but instance has {len(nodes)}")
        return 1
    factors = load_profile(args.traffic) if args.traffic else [np.ones(6)]
    if len(factors) != tables.shape[0]:
        print(f"matrix has {tables.shape[0]} tables but the profile gives {len(factors)}; pass --traffic?")
        return 1

    rng = np.random.default_rng(args.seed)
    rows = rng.choice(len(nodes), size=min(args.rows, len(nodes)), replace=False)
    worst, raised = 0.0, 0
    for s, f in enumerate(factors):
        # SciPy treats explicit zeros as missing edges, so nudge zero-time edges.
        w = np.maximum(seconds / f[road_class], 1e-9)
        graph = csr_matrix((w, targets, offsets), shape=(n, n))
        dist = dijkstra(graph, directed=True, indices=nodes[rows])
        for k, i in enumerate(rows):
            expect = dist[k][nodes]
            got = tables[s, i].astype(np.float64)
            diff = np.where(np.isinf(expect) & np.isinf(got), 0.0, got - expect)
            if s > 0:
                # build_matrix raises entries that would let a later departure
                # arrive earlier (enforce_fifo); those are allowed to be slower.
                fifo = np.isclose(got, tables[s - 1, i] - slot_len_min * 60.0, atol=1e-3) & (diff > 0)
                raised += int(fifo.sum())
                diff[fifo] = 0.0
            worst = max(worst, float(np.abs(diff).max()))
    print(f"checked {len(rows)} rows x {len(nodes)} points x {len(factors)} table(s); "
          f"largest difference {worst:.4f} s; entries raised to keep arrivals in order: {raised}")
    return 0 if worst < 0.5 else 1


if __name__ == "__main__":
    sys.exit(main())
