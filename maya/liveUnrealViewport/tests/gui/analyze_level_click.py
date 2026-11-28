"""Scores a level_click_check.py run: python analyze_level_click.py <run folder>.

The level's actors are listed under |UE_Level; a click selects the actor's
node, a click on the sky clears the selection, Shift adds, a Maya mesh in
front wins, a drag box selects both actors; the selected node's box shows
(before.png and cube_selected.png differ); the moved node reached UE (the
ue.log of the run, one folder up, names the actor). Click times and the
pick round trip are printed.
"""
import json
import os
import sys


def differs(a, b):
    from PIL import Image, ImageChops
    if not (os.path.exists(a) and os.path.exists(b)):
        return False
    one, two = Image.open(a).convert("RGB"), Image.open(b).convert("RGB")
    if one.size != two.size:
        return True
    box = ImageChops.difference(one, two).point(lambda v: 255 if v > 40 else 0).getbbox()
    return box is not None


def main(folder):
    r = json.load(open(os.path.join(folder, "result.json")))
    if r.get("error"):
        print(r["error"])
    checks = [
        ("connected", str(r.get("connected", "")).startswith("connected")),
        ("listed under |UE_Level", bool((r.get("list") or {}).get("ok")) and bool(r["list"].get("group"))),
    ]
    for step in ("cube", "empty", "shift", "box", "front"):
        rec = r.get(step) or {}
        checks.append(("%s click" % step, bool(rec.get("ok"))))
    checks.append(("box shows when selected",
                   differs(os.path.join(folder, "before.png"), os.path.join(folder, "cube_selected.png"))))
    log = os.path.join(folder, "ue.log")
    text = open(log, encoding="utf-8", errors="replace").read() if os.path.exists(log) else ""
    checks.append(("move reached UE", "level actor 'LuvCube100' moved from Maya" in text))
    ok = all(passed for _, passed in checks) and r.get("ok")
    for name, passed in checks:
        print("%-5s %s" % ("PASS" if passed else "FAIL", name))
    for step in ("cube", "empty", "shift", "box", "front"):
        rec = r.get(step) or {}
        print("  %-6s %7.1f ms  %s" % (step, rec.get("ms", -1), rec.get("selection")))
    picks = sorted(r.get("pick_ms") or [])
    if picks:
        print("  pick round trip: median %.1f ms, max %.1f ms (%d)" % (picks[len(picks) // 2], picks[-1], len(picks)))
    print("  list after connect: %.1f s, %d nodes" % ((r.get("list") or {}).get("seconds", -1),
                                                        len((r.get("list") or {}).get("nodes") or [])))
    print("RESULT", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
