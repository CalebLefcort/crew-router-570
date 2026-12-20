"""Draw a plan (solve --out plan.csv) as an interactive HTML map.

    .venv/bin/python analysis/route_map.py results/plan-15day.csv \
        --graph data/seattle-metro.graph --instance data/jobs1000.csv --out results/maps/plan.html

One day at a time; pick a crew in the side list to highlight its route (the
other crews stay gray, so 15 crews never need 15 colors). Hovering a stop
shows the job.

The basemap is drawn from the project's own road network (freeways down to
tertiary roads), so no tile server is needed; OpenStreetMap's and CARTO's
refuse pages opened from a file. Each leg follows the fastest road path
between its stops at free-flow speeds. The page loads only the Leaflet
library from the internet.
"""

import argparse
import csv
import json
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
from scipy.sparse import csr_matrix
from scipy.sparse.csgraph import dijkstra

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "data_prep"))
from crew_io import load_graph, load_instance  # noqa: E402

BASEMAP_CLASSES = 4  # motorway, trunk, primary, secondary, tertiary (classes 0-4)

PAGE = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Crew routes</title>
<link rel="stylesheet" href="https://cdnjs.cloudflare.com/ajax/libs/leaflet/1.9.4/leaflet.min.css">
<script src="https://cdnjs.cloudflare.com/ajax/libs/leaflet/1.9.4/leaflet.min.js"></script>
<style>
  :root { --surface:#fcfcfb; --ink:#0b0b0b; --ink2:#52514e; --muted:#898781; --line:#e1e0d9; }
  body { margin:0; font-family: system-ui, -apple-system, "Segoe UI", sans-serif; color:var(--ink); background:var(--surface); }
  .wrap { display:flex; height:100vh; }
  aside { width:280px; padding:16px; box-sizing:border-box; overflow:auto; border-right:1px solid var(--line); }
  #map { flex:1; background:#f4f3ef; }
  h1 { font-size:16px; margin:0 0 4px; }
  .sub { color:var(--ink2); font-size:13px; margin-bottom:12px; }
  select { width:100%; font:inherit; padding:4px; margin-bottom:12px; }
  .crew { display:flex; justify-content:space-between; gap:8px; padding:6px 8px; border-radius:6px; cursor:pointer; font-size:13px; }
  .crew:hover { background:#f0efec; }
  .crew.on { background:#e7f1fb; font-weight:600; }
  .crew span:last-child { color:var(--ink2); font-variant-numeric:tabular-nums; }
  .note { color:var(--muted); font-size:12px; margin-top:12px; }
  @media (max-width: 700px) { .wrap { flex-direction:column; } aside { width:100%; height:40vh; border-right:0; border-bottom:1px solid var(--line); } }
</style></head>
<body><div class="wrap">
<aside>
  <h1>Crew routes</h1>
  <div class="sub" id="summary"></div>
  <label for="day" class="sub">Day</label>
  <select id="day"></select>
  <div id="crews"></div>
  <div class="note">__NOTE__</div>
</aside>
<div id="map"></div>
</div>
<script>
const PLAN = __PLAN__;
const ROADS = __ROADS__;
const map = L.map('map', {preferCanvas: true});
map.attributionControl.addAttribution('Road data &copy; OpenStreetMap contributors');
// Basemap: road classes from freeways (0) down; thinner and lighter as they get smaller.
const styles = [[2.2, '#bdbbb3'], [1.8, '#c8c6bf'], [1.3, '#d3d1ca'], [1.0, '#dddbd4'], [0.7, '#e4e2dc']];
for (let c = ROADS.length - 1; c >= 0; --c) {
  const segs = [], s = ROADS[c];
  for (let i = 0; i < s.length; i += 4) segs.push([[s[i], s[i + 1]], [s[i + 2], s[i + 3]]]);
  L.polyline(segs, {color: styles[c][1], weight: styles[c][0], interactive: false}).addTo(map);
}
const layer = L.layerGroup().addTo(map);
const daySel = document.getElementById('day');
let selected = null;
Object.keys(PLAN.days).forEach(d => { const o = document.createElement('option'); o.value = d; o.textContent = 'Day ' + d; daySel.appendChild(o); });
function fmt(h) { return h.toFixed(1) + ' h'; }
function draw() {
  const day = PLAN.days[daySel.value];
  layer.clearLayers();
  const crewsEl = document.getElementById('crews');
  crewsEl.innerHTML = '';
  let jobs = 0, drive = 0, work = 0;
  const order = Object.keys(day).sort((a, b) => a - b);
  order.forEach(c => {
    const r = day[c]; jobs += r.stops.length - 2; drive += r.drive_h; work += r.work_h;
    const row = document.createElement('div');
    row.className = 'crew' + (c === selected ? ' on' : '');
    row.innerHTML = '<span>Crew ' + c + '</span><span>' + (r.stops.length - 2) + ' jobs, ' + fmt(r.drive_h) + ' driving</span>';
    row.onclick = () => { selected = (selected === c ? null : c); draw(); };
    crewsEl.appendChild(row);
  });
  document.getElementById('summary').textContent = jobs + ' jobs, ' + fmt(work) + ' working, ' + fmt(drive) + ' driving';
  const bounds = [];
  // Gray routes first, the highlighted one on top.
  order.sort((a, b) => (a === selected) - (b === selected)).forEach(c => {
    const r = day[c], on = c === selected, color = on ? '#2a78d6' : '#8f8d86';
    r.stops.forEach((s, i) => {
      bounds.push([s.lat, s.lon]);
      if (i === 0) return;
      const prev = r.stops[i - 1];
      const path = s.path && s.path.length ? s.path : [[prev.lat, prev.lon], [s.lat, s.lon]];
      L.polyline(path, {color, weight: on ? 3.5 : 1.5, opacity: on ? 1 : 0.55}).addTo(layer);
    });
    r.stops.forEach(s => {
      if (s.kind !== 'job') return;
      L.circleMarker([s.lat, s.lon], {radius: on ? 6 : 4, color: '#fcfcfb', weight: 2,
        fillColor: color, fillOpacity: 1}).addTo(layer)
        .bindTooltip('Crew ' + c + ', stop ' + s.stop + '<br>' + s.arrive + '-' + s.depart + ' (' + s.duration_min +
          ' min on site)<br>' + s.drive_min + ' min drive in; waited ' + s.days_waiting + ' days');
    });
  });
  L.circleMarker(PLAN.yard, {radius: 7, color: '#0b0b0b', weight: 2, fillColor: '#fcfcfb', fillOpacity: 1})
    .addTo(layer).bindTooltip('Yard');
  if (bounds.length) map.fitBounds(bounds, {padding: [20, 20]});
}
// Start with the day's first crew highlighted, so one route stands out.
function firstCrew() { return Object.keys(PLAN.days[daySel.value]).sort((a, b) => a - b)[0] || null; }
daySel.onchange = () => { selected = firstCrew(); draw(); };
selected = firstCrew();
draw();
</script></body></html>
"""


def road_segments(g):
    """Basemap segments per road class 0..BASEMAP_CLASSES, each pair of nodes once."""
    n = len(g["lat"])
    src = np.repeat(np.arange(n), np.diff(g["offsets"]))
    dst = g["targets"].astype(np.int64)
    out = []
    for c in range(BASEMAP_CLASSES + 1):
        sel = (g["road_class"] == c) & (src < dst)
        a, b = src[sel], dst[sel]
        seg = np.stack([g["lat"][a], g["lon"][a], g["lat"][b], g["lon"][b]], axis=1).round(5)
        out.append(seg.ravel().tolist())
    return out


def road_paths(g, legs):
    """Fastest free-flow node path for each (from_node, to_node) leg."""
    n = len(g["lat"])
    graph = csr_matrix((np.maximum(g["seconds"], 1e-9), g["targets"], g["offsets"]), shape=(n, n))
    sources = sorted({a for a, _ in legs})
    paths = {}
    for k in range(0, len(sources), 64):  # a batch of sources at a time keeps memory small
        batch = sources[k:k + 64]
        _, pred = dijkstra(graph, directed=True, indices=batch, return_predecessors=True)
        for row, a in enumerate(batch):
            for (s, t) in legs:
                if s != a:
                    continue
                nodes, v = [], t
                while v != a and v >= 0:
                    nodes.append(v)
                    v = pred[row, v]
                nodes.append(a)
                nodes.reverse()
                paths[(s, t)] = [[round(float(g["lat"][x]), 5), round(float(g["lon"][x]), 5)] for x in nodes]
    return paths


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("plan", help="CSV from solve --out")
    parser.add_argument("--graph", help="road graph: draws the basemap and road-following routes")
    parser.add_argument("--instance", help="the plan's instance (needed with --graph, for each stop's road node)")
    parser.add_argument("--out", required=True)
    args = parser.parse_args()
    if bool(args.graph) != bool(args.instance):
        parser.error("--graph and --instance go together")

    days = defaultdict(lambda: defaultdict(lambda: {"stops": [], "drive_h": 0.0, "work_h": 0.0}))
    yard = None
    with open(args.plan) as f:
        for r in csv.DictReader(f):
            route = days[r["day"]][r["crew"]]
            stop = {"stop": int(r["stop"]), "kind": r["kind"], "point": int(r["point"]), "lat": float(r["lat"]),
                    "lon": float(r["lon"]), "arrive": r["arrive"], "depart": r["depart"], "drive_min": r["drive_min"],
                    "duration_min": r["duration_min"], "days_waiting": r["days_waiting"]}
            route["stops"].append(stop)
            route["drive_h"] += float(r["drive_min"] or 0) / 60.0
            route["work_h"] += float(r["duration_min"] or 0) / 60.0 if r["kind"] == "job" else 0.0
            if r["kind"] == "yard":
                yard = [stop["lat"], stop["lon"]]
    if not days:
        print("the plan has no routes", file=sys.stderr)
        return 1
    for crews in days.values():
        for route in crews.values():
            route["stops"].sort(key=lambda s: s["stop"])

    roads, note = [], "Straight lines join stops in order; crews drive the roads between them. Gray: other crews."
    if args.graph:
        g = load_graph(args.graph)
        _, points = load_instance(args.instance)
        node = [p["node"] for p in points]
        legs = set()
        for crews in days.values():
            for route in crews.values():
                for a, b in zip(route["stops"], route["stops"][1:]):
                    legs.add((node[a["point"]], node[b["point"]]))
        paths = road_paths(g, legs)
        for crews in days.values():
            for route in crews.values():
                for a, b in zip(route["stops"], route["stops"][1:]):
                    b["path"] = paths.get((node[a["point"]], node[b["point"]]), [])
        roads = road_segments(g)
        note = ("Routes follow the fastest roads at free-flow speeds. Basemap: freeways to tertiary roads from "
                "OpenStreetMap. Gray: other crews.")
    for crews in days.values():
        for route in crews.values():
            for s in route["stops"]:
                del s["point"]

    plan = {"days": {d: days[d] for d in sorted(days, key=int)}, "yard": yard}
    page = PAGE.replace("__PLAN__", json.dumps(plan, separators=(",", ":")))
    page = page.replace("__ROADS__", json.dumps(roads, separators=(",", ":"))).replace("__NOTE__", note)
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text(page)
    print(f"wrote {args.out}: {len(days)} day(s), {sum(len(r) for r in roads) // 4} basemap road segments")
    return 0


if __name__ == "__main__":
    sys.exit(main())
