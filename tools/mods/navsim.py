#!/usr/bin/env python3
"""navsim.py - turn-by-turn directions without a phone, for developing mods such as valinet/nbt-aacp.

aacp's phone session writes what Google Maps sends (Android Auto navigation channel) into a small file on the head
unit; its cluster program draws it on the 6WB. This tool writes that same file once a second over SSH, so everything
from the file onwards (aacp's program, MOST, BMW's cluster firmware) is the real thing. The phone, the USB link and
aacp's decoding of the phone's messages are not part of it.

  python tools/mods/navsim.py                     drive the sample route
  python tools/mods/navsim.py --hold 70           stand still 70 m before the first turn (for screenshots)
  python tools/mods/navsim.py --route my.json     own route: [{"type":7,"road":"Main Street","m":300,"lanes":"4h,1o"}, ...]
  options: --kmh 50   --seconds 60 (with --hold)   --print (only show, send nothing)

type = Android's Maneuver TYPE_* number (7 left, 8 right, 5/6 slight, 3/4 keep, 32/34 roundabout, 39 destination ...)
lanes = shape + h (take) or o (other), left to right; shape 1 straight, 4 left, 5 right, 2/3 slight
roundabout: angle = the way out (90 right, 180 straight on, 270 left), exitno = its number, exits = angles of the other
  roads ("180,270"; a phone sends them over CarPlay only)
The time and distance to the destination are in the file as well (a phone sends them over Android Auto only); the
cluster program of aacp 2026.12.24.150 does not read them.
"""
import argparse, json, os, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SAMPLE = [
    {"type": 7, "road": "Station Road", "m": 350, "lanes": "4h,1o"},
    {"type": 34, "road": "Ring Road", "m": 420, "angle": 90, "exitno": 1, "exits": "180,270"},
    {"type": 8, "road": "Church Street", "m": 300, "lanes": "1o,5h"},
    {"type": 39, "road": "Market Square", "m": 250},
]
with open(os.path.join(ROOT, "tools", "mods", "nav_guest.sh"), encoding="ascii") as _f:
    GUEST = _f.read()       # runs on the head unit


def shown(m):
    """distance the way Google Maps rounds it: text, unit (1 = m, 2 = km)"""
    if m >= 1000:
        return "%.1f" % (m / 1000.0), 2
    step = 50 if m >= 300 else 10
    return str(int(m // step * step)), 1


def state(seq, step, nxt, m, rest, kmh):
    """rest = metres to the destination"""
    txt, unit = shown(m)
    dest, dest_unit = shown(rest)
    sec = int(rest / max(kmh, 1) * 3.6)
    return "\n".join([
        "seq=%d" % seq, "status=1", "type=%d" % step["type"], "angle=%d" % step.get("angle", 0),
        "has_angle=%d" % ("angle" in step), "dist_m=%d" % m, "dist_text=" + txt, "unit=%d" % unit,
        "road=" + step["road"], "type2=%d" % (nxt["type"] if nxt else -1),
        "road2=" + (nxt["road"] if nxt else ""), "lanes=" + step.get("lanes", ""),
        "exits=" + step.get("exits", ""), "exitno=%d" % step.get("exitno", 0),
        "eta_text=" + time.strftime("%H:%M", time.localtime(time.time() + sec)), "eta_sec=%d" % sec,
        "dest_dist=" + dest, "dest_unit=%d" % dest_unit])


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("--route"); a.add_argument("--kmh", type=float, default=50)
    a.add_argument("--hold", type=int); a.add_argument("--seconds", type=int, default=60)
    a.add_argument("--print", action="store_true", dest="dry")
    o = a.parse_args()
    route = SAMPLE
    if o.route:
        with open(o.route, encoding="utf-8") as f:
            route = json.load(f)
    p = None
    if not o.dry:
        cfg = os.path.join("runner", "ssh", "config")
        p = subprocess.Popen(["ssh", "-q", "-F", cfg, "nbt", GUEST], stdin=subprocess.PIPE, cwd=ROOT)
    seq = 0
    try:
        for i, s in enumerate(route):
            nxt = route[i + 1] if i + 1 < len(route) else None
            m, left = float(o.hold if o.hold is not None else s["m"]), o.seconds
            while m >= 0 and left > 0:
                seq += 1
                if p:
                    p.stdin.write((state(seq, s, nxt, m, m + sum(x["m"] for x in route[i + 1:]), o.kmh) + "\n.\n").encode("utf-8")); p.stdin.flush()
                    if p.poll() is not None:
                        sys.exit("the head unit closed the connection")
                txt, unit = shown(m)
                print("%4s %-2s  type %-2d %s" % (txt, "m" if unit == 1 else "km", s["type"], s["road"]), flush=True)
                if not o.dry:
                    time.sleep(1)
                if o.hold is None:
                    m -= o.kmh / 3.6
                else:
                    left -= 1
            if o.hold is not None:
                break
    except (BrokenPipeError, OSError):
        sys.exit("no connection to the head unit (start NBTemu and wait until iDrive is up)")
    except KeyboardInterrupt:
        pass
    finally:
        if p:
            try:
                p.stdin.close()
            except OSError:
                pass
            p.wait(timeout=20)


if __name__ == "__main__":
    main()
