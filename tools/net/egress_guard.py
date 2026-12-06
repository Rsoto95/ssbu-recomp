#!/usr/bin/env python3
"""egress_guard.py: a monthly cap on what the Oracle VM sends to the internet (2026-12-04, owner: "pon el candado a 8tb al
mes"). Oracle's free tier includes 10 TB of outbound data a month; the players' streams (MediaMTX, the ssbu-live service:
each viewer of this server's video is one more copy sent) are the only thing here that could ever use that much. This runs
every 5 minutes (a systemd timer) and adds up the bytes the network interface sent this calendar month (UTC, as Oracle
bills). At --cap or more it stops and disables ssbu-live: the lobby, the fights and the YouTube streams on /live go on;
only this server's video stops. At the next month it enables and starts ssbu-live again (if it was this guard that
stopped it).

The interface's counter (/proc/net/dev) starts again at 0 when the VM restarts, so the month's total is kept in
--state: the last counter read and the bytes counted so far this month. Everything the interface sends is counted (also
what goes to Oracle's own network): more than Oracle counts, never less.

  python3 egress_guard.py [--cap-tb 8] [--state /var/lib/ssbu-live/egress.json] [--iface ens3] [--dry-run]

Standard library only. SPDX-License-Identifier: GPL-3.0-or-later"""
import argparse
import json
import os
import subprocess
import sys
import time

SERVICE = "ssbu-live"


def say(*what):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), *what, flush=True)


def default_iface():
    """the interface of the default route (/proc/net/route: destination 00000000)"""
    with open("/proc/net/route") as f:
        for line in f.readlines()[1:]:
            p = line.split()
            if len(p) > 1 and p[1] == "00000000":
                return p[0]
    return "ens3"


def sent_bytes(iface):
    with open("/proc/net/dev") as f:
        for line in f:
            name, _, rest = line.partition(":")
            if name.strip() == iface:
                return int(rest.split()[8])          # (receive: 8 fields, then transmit bytes)
    raise SystemExit("no interface %s in /proc/net/dev" % iface)


def systemctl(*args, dry=False):
    if dry:
        say("(dry run) systemctl", *args)
        return
    subprocess.run(["systemctl", *args], check=False)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cap-tb", type=float, default=8.0, help="the most the month may send (TB, 10^12 bytes)")
    ap.add_argument("--state", default="/var/lib/ssbu-live/egress.json")
    ap.add_argument("--iface", default="")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    iface = a.iface or default_iface()
    month = time.strftime("%Y-%m", time.gmtime())
    now = sent_bytes(iface)
    try:
        with open(a.state) as f:
            st = json.load(f)
    except (OSError, ValueError):
        st = {}
    if st.get("month") != month:                 # a new month (or the first run): count from here
        if st.get("tripped"):
            say("a new month (%s): this server's video is on again" % month)
            systemctl("enable", SERVICE, dry=a.dry_run)
            systemctl("start", SERVICE, dry=a.dry_run)
        # (the very first run counts all the counter has, since the VM started: more than this month's, never less)
        st = {"month": month, "sent": 0 if st else now, "last": now, "tripped": False}
    last = int(st.get("last", now))
    st["sent"] = int(st.get("sent", 0)) + (now - last if now >= last else now)   # (smaller: the VM restarted, the counter too)
    st["last"] = now
    cap = int(a.cap_tb * 1e12)
    if st["sent"] >= cap and not st.get("tripped"):
        say("%.3f TB sent this month (%s), the cap is %.1f TB: this server's video (%s) is stopped until next month; "
            "the lobby and the YouTube streams go on" % (st["sent"] / 1e12, month, a.cap_tb, SERVICE))
        systemctl("stop", SERVICE, dry=a.dry_run)
        systemctl("disable", SERVICE, dry=a.dry_run)
        st["tripped"] = True
    elif st.get("tripped"):
        systemctl("stop", SERVICE, dry=a.dry_run)    # (kept off, even after the VM restarted)
    if not a.dry_run:
        os.makedirs(os.path.dirname(a.state), exist_ok=True)
        tmp = a.state + ".tmp"
        with open(tmp, "w") as f:
            json.dump(st, f)
        os.replace(tmp, a.state)
    say("%s: %.1f GB sent this month (%s), cap %.1f TB%s" % (iface, st["sent"] / 1e9, month, a.cap_tb,
                                                               ", video stopped" if st.get("tripped") else ""))


if __name__ == "__main__":
    sys.exit(main())
