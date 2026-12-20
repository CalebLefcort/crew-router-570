"""Readers for crew-router's instance and drive-time table files (see
src/instance.hpp and src/drive_matrix.hpp)."""

import csv
import struct

import numpy as np


def load_instance(path):
    """Returns (header dict, list of point dicts); point 0 is the yard."""
    header, points = {}, []
    with open(path) as f:
        lines = f.read().splitlines()
    for line in lines:
        if line.startswith("#") and "=" in line:
            key, value = line[2:].split("=", 1)
            header[key] = int(value)
    rows = csv.DictReader(line for line in lines if line and not line.startswith("#"))
    for r in rows:
        points.append({
            "node": int(r["node"]),
            "duration_min": int(r["duration_min"]),
            "days_waiting": int(r["days_waiting"]),
            "promised_day": int(r.get("promised_day") or -1),
        })
    return header, points


def load_graph(path):
    """Returns a dict of numpy arrays: lat, lon, offsets, targets, seconds, road_class."""
    with open(path, "rb") as f:
        magic = f.read(8)
        if magic not in (b"CRGRAPH1", b"CRGRAPH2"):
            raise ValueError(f"{path} is not a crew-router graph file")
        n, m = struct.unpack("<QQ", f.read(16))
        g = {
            "lat": np.fromfile(f, dtype="<f8", count=n),
            "lon": np.fromfile(f, dtype="<f8", count=n),
            "offsets": np.fromfile(f, dtype="<u8", count=n + 1).astype(np.int64),
            "targets": np.fromfile(f, dtype="<u4", count=m),
            "seconds": np.fromfile(f, dtype="<f4", count=m).astype(np.float64),
        }
        g["road_class"] = np.fromfile(f, dtype="u1", count=m) if magic == b"CRGRAPH2" else np.full(m, 5, "u1")
    return g


def load_matrix(path):
    """Returns (tables as a float32 array [slots, n, n] in seconds, first_slot_min, slot_len_min)."""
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
