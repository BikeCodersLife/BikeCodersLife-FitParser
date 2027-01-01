#!/usr/bin/env python3
"""Checks used by tests/run_tests.sh for fit-parser --strip-health.

  check_health_strip.py dump <dump.txt> [--hr|--power]  the dump of a stripped file obeys docs/health-strip-table.tsv
        (--hr: the --strip-hr column, --power: the --strip-power column)
  check_health_strip.py mkraw compressed|unknown|bench <out.fit> [records]
        hand-built FIT files (compressed timestamp headers, unknown message 65300 + unknown record field 200, big track)
  check_health_strip.py track <in.json> <out.json> [--expect-health] [--identical] [--hr|--power]
        the JSON of the stripped file has the same track (and non-health summary) as the input
        and no heart rate / power / cadence anywhere
        (--hr: no heart rate anywhere; power and cadence equal to the input, and present when the input had them)
        (--power: no power or cadence anywhere; heart rate equal to the input, and present when the input had it)
"""
import json
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TSV = os.path.join(ROOT, "docs", "health-strip-table.tsv")

HEALTH_COORD_KEYS = {"heartRate", "power", "cadence"}
# summary keys derived from heart rate, power or cadence
HEALTH_SUMMARY_MARKERS = ("heartrate", "power", "cadence", "coasting")
# --strip-hr: only heart rate goes from the JSON view
HR_COORD_KEYS = {"heartRate"}
HR_SUMMARY_MARKERS = ("heartrate",)
# --strip-power: power and cadence (and what is worked out from them) go from the JSON view
POWER_COORD_KEYS = {"power", "cadence"}
POWER_SUMMARY_MARKERS = ("power", "cadence", "coasting")


def load_table(mode="health"):
    keep_fields = {}
    keep_events = set()
    for line in open(TSV, encoding="utf-8"):
        if line.startswith("#") or not line.strip():
            continue
        kind, mnum, _mname, fnum, _fname, _units, dec, _reason, hr_dec, power_dec = line.rstrip("\n").split("\t")
        dec = {"health": dec, "hr": hr_dec, "power": power_dec}[mode]
        if kind == "M" and dec == "K":
            keep_fields.setdefault(int(mnum), set())
        elif kind == "F" and dec == "K":
            keep_fields.setdefault(int(mnum), set()).add(int(fnum))
        elif kind == "E" and dec == "K":
            keep_events.add(int(fnum))
    return keep_fields, keep_events


def check_dump(path, mode="health"):
    keep_fields, keep_events = load_table(mode)
    seen = set()
    n = 0
    for line in open(path, encoding="utf-8"):
        parts = line.split()
        if not parts or parts[0] != "mesg":
            continue
        n += 1
        num = int(parts[1])
        seen.add(num)
        if num not in keep_fields:
            sys.exit("message %d (%s) survived" % (num, parts[2]))
        dev_at = parts.index("dev")
        fields = {int(x) for x in parts[4:dev_at]}
        extra = fields - keep_fields[num]
        if extra:
            sys.exit("message %d kept removed fields %s" % (num, sorted(extra)))
        if int(parts[dev_at + 1]) != 0:
            sys.exit("message %d still has developer fields" % num)
        if num == 21:
            tail = parts[dev_at + 2:]
            ev = int(tail[tail.index("event") + 1]) if "event" in tail else None
            if ev is None or ev not in keep_events:
                sys.exit("event %s survived" % ev)
    if n == 0:
        sys.exit("empty dump")
    print("%d messages, %d kinds, all inside the table" % (n, len(seen)))


# the JSON `zones` object (v2.8.0): which keys each strip mode removes
ZONES_HR_KEYS = {"maxHr", "thresholdHr", "hrHighBoundaries"}
ZONES_POWER_KEYS = {"ftpW", "powerHighBoundaries"}
# from user_profile (3), which every strip mode removes
ZONES_RIDER_KEYS = {"weightKg", "heightCm", "restingHr"}


def check_zones(a, b, mode):
    """`zones` of the stripped JSON: health drops all, hr drops the heart rate keys, power the power keys; the rest is equal."""
    drop = {"health": ZONES_HR_KEYS | ZONES_POWER_KEYS, "hr": ZONES_HR_KEYS, "power": ZONES_POWER_KEYS}[mode] | ZONES_RIDER_KEYS
    expected = {k: v for k, v in (a.get("zones") or {}).items() if k not in drop}
    got = b.get("zones") or {}
    if got != expected:
        sys.exit("zones differ: %r vs %r (mode %s)" % (got, expected, mode))


def strip_coord(c, keys=HEALTH_COORD_KEYS):
    return {k: v for k, v in c.items() if k not in keys}


def check_track(in_json, out_json, expect_health, identical, mode="health"):
    a = json.load(open(in_json))
    b = json.load(open(out_json))
    check_zones(a, b, mode)
    if mode == "hr":
        check_track_hr(a, b, expect_health)
        return
    if mode == "power":
        check_track_power(a, b, expect_health)
        return
    if len(a["coordinates"]) != len(b["coordinates"]):
        sys.exit("point count %d != %d" % (len(a["coordinates"]), len(b["coordinates"])))
    had_health = any(set(c) & HEALTH_COORD_KEYS for c in a["coordinates"])
    if expect_health and not had_health:
        sys.exit("input had no health values: the test would prove nothing")
    for i, (ca, cb) in enumerate(zip(a["coordinates"], b["coordinates"])):
        if set(cb) & HEALTH_COORD_KEYS:
            sys.exit("point %d still has %s" % (i, sorted(set(cb) & HEALTH_COORD_KEYS)))
        if strip_coord(ca) != cb:
            sys.exit("point %d differs: %s vs %s" % (i, strip_coord(ca), cb))
        if identical and ca != cb:
            sys.exit("point %d differs" % i)
    sa = a.get("summary", {})
    sb = b.get("summary", {})
    for k in sb:
        if any(m in k.lower() for m in HEALTH_SUMMARY_MARKERS):
            sys.exit("summary key %s survived" % k)
    for k, v in sa.items():
        if any(m in k.lower() for m in HEALTH_SUMMARY_MARKERS):
            continue
        if k in ("startTime", "endTime") and k not in sb:
            sys.exit("summary key %s lost" % k)
        if sb.get(k) != v:
            sys.exit("summary %s differs: %r vs %r" % (k, v, sb.get(k)))
    # everything else at the top level (device list, indoor flag, ...) is not health data
    for k in set(a) | set(b):
        if k in ("coordinates", "summary", "zones"):
            continue
        if a.get(k) != b.get(k):
            sys.exit("top-level %s differs" % k)
    print("%d points, track and summary equal" % len(a["coordinates"]))


def check_track_hr(a, b, expect_health):
    if len(a["coordinates"]) != len(b["coordinates"]):
        sys.exit("point count %d != %d" % (len(a["coordinates"]), len(b["coordinates"])))
    if expect_health:
        if not any("heartRate" in c for c in a["coordinates"]):
            sys.exit("input had no heart rate: the test would prove nothing")
        if not any("power" in c or "cadence" in c for c in a["coordinates"]):
            sys.exit("input had no power or cadence: the test would prove nothing")
    kept = 0
    for i, (ca, cb) in enumerate(zip(a["coordinates"], b["coordinates"])):
        if "heartRate" in cb:
            sys.exit("point %d still has heartRate" % i)
        if strip_coord(ca, HR_COORD_KEYS) != cb:
            sys.exit("point %d differs: %s vs %s" % (i, strip_coord(ca, HR_COORD_KEYS), cb))
        kept += 1 if ("power" in cb or "cadence" in cb) else 0
    sa = a.get("summary", {})
    sb = b.get("summary", {})
    for k in sb:
        if any(m in k.lower() for m in HR_SUMMARY_MARKERS):
            sys.exit("summary key %s survived" % k)
    for k, v in sa.items():
        if any(m in k.lower() for m in HR_SUMMARY_MARKERS):
            continue
        if sb.get(k) != v:
            sys.exit("summary %s differs: %r vs %r" % (k, v, sb.get(k)))
    for k in set(a) | set(b):
        if k in ("coordinates", "summary", "zones"):
            continue
        if a.get(k) != b.get(k):
            sys.exit("top-level %s differs" % k)
    print("%d points, no heart rate, power/cadence kept on %d points, rest equal" % (len(a["coordinates"]), kept))


def check_track_power(a, b, expect_health):
    if len(a["coordinates"]) != len(b["coordinates"]):
        sys.exit("point count %d != %d" % (len(a["coordinates"]), len(b["coordinates"])))
    if expect_health:
        if not any("heartRate" in c for c in a["coordinates"]):
            sys.exit("input had no heart rate: the test would prove nothing")
        if not any("power" in c or "cadence" in c for c in a["coordinates"]):
            sys.exit("input had no power or cadence: the test would prove nothing")
    kept = 0
    for i, (ca, cb) in enumerate(zip(a["coordinates"], b["coordinates"])):
        if set(cb) & POWER_COORD_KEYS:
            sys.exit("point %d still has %s" % (i, sorted(set(cb) & POWER_COORD_KEYS)))
        if strip_coord(ca, POWER_COORD_KEYS) != cb:
            sys.exit("point %d differs: %s vs %s" % (i, strip_coord(ca, POWER_COORD_KEYS), cb))
        kept += 1 if "heartRate" in cb else 0
    sa = a.get("summary", {})
    sb = b.get("summary", {})
    for k in sb:
        if any(m in k.lower() for m in POWER_SUMMARY_MARKERS):
            sys.exit("summary key %s survived" % k)
    for k, v in sa.items():
        if any(m in k.lower() for m in POWER_SUMMARY_MARKERS):
            continue
        if sb.get(k) != v:
            sys.exit("summary %s differs: %r vs %r" % (k, v, sb.get(k)))
    for k in set(a) | set(b):
        if k in ("coordinates", "summary", "zones"):
            continue
        if a.get(k) != b.get(k):
            sys.exit("top-level %s differs" % k)
    print("%d points, no power or cadence, heart rate kept on %d points, rest equal" % (len(a["coordinates"]), kept))


def crc16(data, crc=0):
    table = [0x0000, 0xCC01, 0xD801, 0x1400, 0xF001, 0x3C00, 0x2800, 0xE401,
             0xA001, 0x6C00, 0x7800, 0xB401, 0x5000, 0x9C01, 0x8801, 0x4400]
    for b in data:
        tmp = table[crc & 0xF]
        crc = (crc >> 4) & 0x0FFF
        crc = crc ^ tmp ^ table[b & 0xF]
        tmp = table[crc & 0xF]
        crc = (crc >> 4) & 0x0FFF
        crc = crc ^ tmp ^ table[(b >> 4) & 0xF]
    return crc


def frame(data):
    head = struct.pack("<BBHI4s", 14, 0x20, 2158, len(data), b".FIT")
    head += struct.pack("<H", crc16(head))
    body = head + data
    return body + struct.pack("<H", crc16(body))


def definition(local, glob, fields):
    d = bytes([0x40 | local, 0, 0]) + struct.pack("<H", glob) + bytes([len(fields)])
    for num, size, base in fields:
        d += bytes([num, size, base])
    return d


U8, U16, U32, S32 = 0x02, 0x84, 0x86, 0x85
FILE_ID = definition(0, 0, [(0, 1, 0x00), (1, 2, U16)]) + bytes([0, 4]) + struct.pack("<H", 255)
T0 = 1100000000


def make_raw(kind, out, n):
    if kind == "compressed":
        d = FILE_ID
        d += definition(1, 20, [(253, 4, U32), (0, 4, S32), (1, 4, S32), (3, 1, U8), (7, 2, U16)])
        d += bytes([1]) + struct.pack("<IiiBH", T0, 626000000, 60000000, 140, 200)
        d += definition(2, 20, [(0, 4, S32), (1, 4, S32), (3, 1, U8), (7, 2, U16)])
        # an hr message (dropped) carrying a timestamp between the records
        d += definition(3, 132, [(253, 4, U32), (0, 1, U8)]) + bytes([3]) + struct.pack("<IB", T0 + 3, 150)
        for i in range(1, 6):
            d += bytes([0x80 | (2 << 5) | (i + 3)]) + struct.pack("<iiBH", 626000000 + i * 1000, 60000000 + i * 1500, 140 + i, 200 + i)
    elif kind == "unknown":
        d = FILE_ID
        d += definition(1, 20, [(253, 4, U32), (0, 4, S32), (1, 4, S32), (3, 1, U8), (200, 1, U8)])
        d += definition(2, 65300, [(0, 1, U8), (1, 2, U16)])
        for i in range(4):
            d += bytes([1]) + struct.pack("<IiiBB", T0 + i, 626000000 + i * 1000, 60000000 + i * 1500, 140, 99)
            d += bytes([2]) + struct.pack("<BH", 7, 4242)
    elif kind == "chain-headersizes":
        # out is a directory: one file per header size byte 0..255 of the second chunk (".FIT" tag kept)
        good = FILE_ID + definition(1, 20, [(253, 4, U32), (0, 4, S32)]) + bytes([1]) + struct.pack("<Ii", T0, 626000000)
        bad = FILE_ID + definition(1, 20, [(253, 4, U32), (0, 4, 0x1F)]) + bytes([1]) + struct.pack("<II", T0, 1)
        for hs in range(256):
            c = bytearray(frame(bad))
            c[0] = hs
            with open(os.path.join(out, "hs%03d.fit" % hs), "wb") as f:
                f.write(frame(good) + bytes(c))
        return
    elif kind in ("chain-badbase", "chain-truncated", "chain-junk-ok"):
        good = FILE_ID + definition(1, 20, [(253, 4, U32), (0, 4, S32)]) + bytes([1]) + struct.pack("<Ii", T0, 626000000)
        bad = FILE_ID + definition(1, 20, [(253, 4, U32), (0, 4, 0x1F)]) + bytes([1]) + struct.pack("<II", T0, 1)
        if kind == "chain-badbase":
            blob = frame(good) + frame(bad)
        elif kind == "chain-truncated":
            blob = frame(good) + frame(bad)[:-6]
        else:
            blob = frame(good) + bytes(8)
        with open(out, "wb") as f:
            f.write(blob)
        return
    elif kind in ("zerosize", "badbase", "oddsize", "arch2", "nodef", "dupfield", "compressed-first", "emptydef-ok", "allhealth"):
        d = FILE_ID
        if kind == "zerosize":
            d += definition(1, 20, [(253, 4, U32), (3, 0, U8)]) + bytes([1]) + struct.pack("<I", T0)
        elif kind == "badbase":
            d += definition(1, 20, [(253, 4, U32), (3, 1, 0x1F)]) + bytes([1]) + struct.pack("<IB", T0, 1)
        elif kind == "oddsize":
            d += definition(1, 20, [(253, 4, U32), (7, 3, U16)]) + bytes([1]) + struct.pack("<I", T0) + b"abc"
        elif kind == "arch2":
            dd = bytearray(definition(1, 20, [(253, 4, U32)]))
            dd[2] = 2
            d += bytes(dd) + bytes([1]) + struct.pack("<I", T0)
        elif kind == "nodef":
            d += bytes([5]) + struct.pack("<I", T0)
        elif kind == "dupfield":
            d += definition(1, 21, [(253, 4, U32), (0, 1, 0x00), (0, 1, 0x00)]) + bytes([1]) + struct.pack("<IBB", T0, 13, 0)
        elif kind == "compressed-first":
            d += definition(2, 20, [(0, 4, S32)]) + bytes([0x80 | (2 << 5) | 3]) + struct.pack("<i", 626000000)
        elif kind == "allhealth":
            d = definition(0, 78, [(0, 4, U32)]) + bytes([0]) + struct.pack("<I", 1000)  # hrv only: nothing survives
        elif kind == "emptydef-ok":
            d += definition(1, 20, []) + bytes([1])
    elif kind == "bench-compressed":
        d = FILE_ID
        d += definition(1, 20, [(253, 4, U32), (0, 4, S32), (1, 4, S32)]) + bytes([1]) + struct.pack("<Iii", T0, 626000000, 60000000)
        d += definition(2, 20, [(0, 4, S32), (1, 4, S32), (2, 2, U16), (3, 1, U8), (7, 2, U16), (4, 1, U8), (5, 4, U32), (6, 2, U16)])
        rec = struct.Struct("<BiiHBHBIH")
        d += b"".join(rec.pack(0x80 | (2 << 5) | ((i + 1) & 0x1F), 626000000 + i * 100, 60000000 + i * 150, 1000 + i % 50, 120 + i % 60, 150 + i % 200, 90, i * 5, 7000) for i in range(n))
    elif kind == "bench":
        d = FILE_ID
        d += definition(1, 20, [(253, 4, U32), (0, 4, S32), (1, 4, S32), (2, 2, U16), (3, 1, U8), (7, 2, U16), (4, 1, U8), (5, 4, U32), (6, 2, U16)])
        rec = struct.Struct("<BIiiHBHBIH")
        d += b"".join(rec.pack(1, T0 + i, 626000000 + i * 100, 60000000 + i * 150, 1000 + i % 50, 120 + i % 60, 150 + i % 200, 90, i * 5, 7000) for i in range(n))
    else:
        sys.exit("unknown kind")
    with open(out, "wb") as f:
        f.write(frame(d))


def mode_of(argv):
    if "--hr" in argv and "--power" in argv:
        sys.exit("--hr and --power cannot be combined")
    return "hr" if "--hr" in argv else "power" if "--power" in argv else "health"


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == "dump":
        check_dump(sys.argv[2], mode_of(sys.argv))
    elif len(sys.argv) >= 4 and sys.argv[1] == "mkraw":
        make_raw(sys.argv[2], sys.argv[3], int(sys.argv[4]) if len(sys.argv) > 4 else 0)
    elif len(sys.argv) >= 4 and sys.argv[1] == "track":
        check_track(sys.argv[2], sys.argv[3], "--expect-health" in sys.argv, "--identical" in sys.argv, mode_of(sys.argv))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
