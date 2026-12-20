"""Record WSDOT's live freeway travel times so the traffic profile can be
calibrated from measurements instead of assumptions.

Each poll appends one row per WSDOT travel-time route (I-5, I-405, SR-520,
I-90, ...) to a CSV. Leave it running for a few weeks of weekdays; the
fastest times seen approximate free flow, and the typical time in each hour
gives that hour's slowdown.

Needs a free WSDOT Traveler Information access code
(https://wsdot.wa.gov/traffic/api/), passed as WSDOT_ACCESS_CODE.

    WSDOT_ACCESS_CODE=... .venv/bin/python data_prep/collect_wsdot.py --every 5
"""

import argparse
import csv
import json
import os
import sys
import time
import urllib.request
from datetime import datetime
from pathlib import Path

URL = ("https://www.wsdot.wa.gov/Traffic/api/TravelTimes/TravelTimesREST.svc/"
       "GetTravelTimesAsJson?AccessCode={code}")
FIELDS = ["polled_at", "route_id", "name", "distance_mi", "average_min", "current_min", "time_updated",
          "start_road", "start_lat", "start_lon", "end_road", "end_lat", "end_lon"]


def poll(code: str):
    with urllib.request.urlopen(URL.format(code=code), timeout=30) as resp:
        return json.load(resp)


def rows(routes, polled_at: str):
    for r in routes:
        start, end = r.get("StartPoint") or {}, r.get("EndPoint") or {}
        yield {
            "polled_at": polled_at,
            "route_id": r.get("TravelTimeID"),
            "name": r.get("Name"),
            "distance_mi": r.get("Distance"),
            "average_min": r.get("AverageTime"),
            "current_min": r.get("CurrentTime"),
            "time_updated": r.get("TimeUpdated"),
            "start_road": start.get("RoadName"),
            "start_lat": start.get("Latitude"),
            "start_lon": start.get("Longitude"),
            "end_road": end.get("RoadName"),
            "end_lat": end.get("Latitude"),
            "end_lon": end.get("Longitude"),
        }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--every", type=float, default=5.0, help="minutes between polls")
    parser.add_argument("--out", type=Path, default=Path("data/wsdot/travel_times.csv"))
    parser.add_argument("--once", action="store_true", help="poll once and exit")
    args = parser.parse_args()

    code = os.environ.get("WSDOT_ACCESS_CODE")
    if not code:
        print("set WSDOT_ACCESS_CODE (free from https://wsdot.wa.gov/traffic/api/)", file=sys.stderr)
        return 2

    args.out.parent.mkdir(parents=True, exist_ok=True)
    new_file = not args.out.exists()
    while True:
        polled_at = datetime.now().isoformat(timespec="seconds")
        try:
            routes = poll(code)
            with open(args.out, "a", newline="") as f:
                writer = csv.DictWriter(f, fieldnames=FIELDS)
                if new_file:
                    writer.writeheader()
                    new_file = False
                n = 0
                for row in rows(routes, polled_at):
                    writer.writerow(row)
                    n += 1
            print(f"{polled_at}: recorded {n} routes", flush=True)
        except Exception as e:  # keep collecting through network hiccups
            print(f"{polled_at}: poll failed: {e}", file=sys.stderr, flush=True)
        if args.once:
            return 0
        time.sleep(args.every * 60)


if __name__ == "__main__":
    sys.exit(main())
