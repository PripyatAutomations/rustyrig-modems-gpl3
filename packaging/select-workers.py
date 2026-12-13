#!/usr/bin/env python3
"""Install only manifest entries for workers built in the selected profile."""
import argparse
import json
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("source", type=Path)
parser.add_argument("destination", type=Path)
parser.add_argument("workers", nargs="*")
args = parser.parse_args()
selection = set(args.workers)
data = json.loads(args.source.read_text(encoding="utf-8"))
available = {entry["engine"] for entry in data["workers"]}
unknown = selection - available
if unknown:
    parser.error("unknown worker(s): " + ", ".join(sorted(unknown)))
data["workers"] = [entry for entry in data["workers"] if entry["engine"] in selection]
args.destination.parent.mkdir(parents=True, exist_ok=True)
args.destination.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
