"""Download a drivable road network from OpenStreetMap and save it in
crew-router's binary graph format (see src/graph.hpp).

Edge weights are free-flow drive times in seconds, from posted speed limits
where OpenStreetMap has them and typical speeds for the road type otherwise.
Only the largest strongly connected part of the network is kept, so every
point can drive to every other point.
"""

import argparse
import struct
import sys
from pathlib import Path

import numpy as np
import osmnx as ox

# bbox is (west, south, east, north).
AREAS = {
    "seattle-city": {"place": "Seattle, Washington, USA"},
    "seattle-metro": {"bbox": (-122.45, 47.40, -122.05, 47.78)},
}


def download(area: str):
    spec = AREAS[area]
    if "place" in spec:
        return ox.graph_from_place(spec["place"], network_type="drive")
    return ox.graph_from_bbox(spec["bbox"], network_type="drive")


# Road classes in src/graph.hpp order: motorway, trunk, primary, secondary,
# tertiary, local. Link ramps count as their road; anything else is local.
ROAD_CLASS = {"motorway": 0, "trunk": 1, "primary": 2, "secondary": 3, "tertiary": 4}


def road_class(highway) -> int:
    # OSMnx gives a list when simplification merged differently tagged ways;
    # use the busiest class in the list.
    tags = highway if isinstance(highway, list) else [highway]
    classes = [ROAD_CLASS.get(str(t).removesuffix("_link"), 5) for t in tags]
    return min(classes)


def write_graph(G, path: Path) -> None:
    nodes = list(G.nodes)
    index = {osm_id: i for i, osm_id in enumerate(nodes)}
    n = len(nodes)
    lat = np.array([G.nodes[v]["y"] for v in nodes], dtype="<f8")
    lon = np.array([G.nodes[v]["x"] for v in nodes], dtype="<f8")

    # Parallel OSM edges between the same two nodes: keep the fastest.
    fastest = {}
    for u, v, data in G.edges(data=True):
        key = (index[u], index[v])
        t = float(data["travel_time"])
        if key not in fastest or t < fastest[key][0]:
            fastest[key] = (t, road_class(data.get("highway", "")))

    src = np.fromiter((k[0] for k in fastest), dtype=np.int64, count=len(fastest))
    dst = np.fromiter((k[1] for k in fastest), dtype=np.int64, count=len(fastest))
    sec = np.fromiter((v[0] for v in fastest.values()), dtype=np.float64, count=len(fastest))
    cls = np.fromiter((v[1] for v in fastest.values()), dtype=np.uint8, count=len(fastest))
    order = np.lexsort((dst, src))
    src, dst, sec, cls = src[order], dst[order], sec[order], cls[order]

    offsets = np.zeros(n + 1, dtype="<u8")
    np.cumsum(np.bincount(src, minlength=n), out=offsets[1:])

    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"CRGRAPH2")
        f.write(struct.pack("<QQ", n, len(sec)))
        lat.tofile(f)
        lon.tofile(f)
        offsets.tofile(f)
        dst.astype("<u4").tofile(f)
        sec.astype("<f4").tofile(f)
        cls.tofile(f)
    counts = np.bincount(cls, minlength=6)
    names = ["motorway", "trunk", "primary", "secondary", "tertiary", "local"]
    print(f"wrote {path}: {n} nodes, {len(sec)} edges")
    print("edges by road class: " + ", ".join(f"{a} {b}" for a, b in zip(names, counts)))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--area", choices=sorted(AREAS), default="seattle-metro")
    parser.add_argument("--out", type=Path, help="default: data/<area>.graph")
    args = parser.parse_args()
    out = args.out or Path("data") / f"{args.area}.graph"

    ox.settings.cache_folder = str(Path("data") / "osm-cache")
    print(f"downloading {args.area} from OpenStreetMap (can take several minutes)...")
    G = download(args.area)
    G = ox.truncate.largest_component(G, strongly=True)
    G = ox.routing.add_edge_speeds(G)
    G = ox.routing.add_edge_travel_times(G)
    write_graph(G, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
