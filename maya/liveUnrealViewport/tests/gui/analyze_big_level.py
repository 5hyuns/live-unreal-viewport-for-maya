"""Scores big_level_check.py runs and prints their numbers side by side.

  python analyze_big_level.py <run folder> [<run folder> ...]

A run passes when every grid cube is listed (plus the level's other actors),
the grid's folders are there (one per ten rows), the middle cube's click
selects its node and the drag box selects the nine cubes around it. A run
of a level without the grid only reports its numbers.
"""
import json
import math
import os
import sys


def score(folder):
    with open(os.path.join(folder, "result.json")) as f:
        r = json.load(f)
    checks = [("finished", bool(r.get("ok")), r.get("error", "").strip().splitlines()[-1:] or "")]
    grid = r.get("grid", 0)
    listed = r.get("list", {})
    if grid:
        side = int(math.ceil(math.sqrt(grid)))
        checks.append(("all listed", listed.get("count", 0) >= grid, listed.get("count")))
        checks.append(("folders", len(listed.get("folders", [])) == (side + 9) // 10, len(listed.get("folders", []))))
        click = r.get("click", {})
        checks.append(("click", bool(click.get("ok")), click.get("selection")))
        box = r.get("box", {})
        checks.append(("box", box.get("count") == 9, box.get("count")))
    print("== %s (grid %d)" % (os.path.basename(os.path.normpath(folder)), grid))
    for name, ok, detail in checks:
        print("  %s  %-12s %s" % ("PASS" if ok else "FAIL", name, detail))
    orbit = r.get("orbit_ms", {})
    picks = sorted(r.get("pick_ms", []))
    print("  list: %s nodes, first after %.1f s, complete after %.1f s" % (
        listed.get("count"), listed.get("first_seconds") or 0.0, listed.get("complete_seconds") or 0.0))
    print("  orbit step: median %.1f ms, p95 %.1f ms, max %.1f ms" % (
        orbit.get("median", 0), orbit.get("p95", 0), orbit.get("max", 0)))
    if "click" in r:
        print("  click -> selection %.1f ms, box -> selection %.1f ms" % (r["click"]["ms"], r.get("box", {}).get("ms", 0)))
    if picks:
        print("  pick round trip: median %.1f ms, max %.1f ms" % (picks[len(picks) // 2], picks[-1]))
    return all(ok for _, ok, _ in checks)


if __name__ == "__main__":
    results = [score(folder) for folder in sys.argv[1:]]
    print("RESULT", "PASS" if results and all(results) else "FAIL")
    sys.exit(0 if results and all(results) else 1)
