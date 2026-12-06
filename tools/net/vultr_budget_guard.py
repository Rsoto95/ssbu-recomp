#!/usr/bin/env python3
"""vultr_budget_guard.py: a monthly spending cap for the Vultr account (2026-12-01, owner: "el maximo gasto mensual sea de
$6"). Vultr has no cap of its own, so this runs every hour (a systemd timer on the Oracle VM) and reads the account's
charges of the month so far (GET /v2/account: pending_charges). At --cap minus --margin or more, it deletes every instance
of the account (a halted instance is still billed; only a deleted one stops costing), so the month stays under the cap.
The Miami relay alone costs $5 a month (hourly, at most $5), so it never trips the guard by itself; the lobby then falls
back to its own relay through Querétaro.

  python3 vultr_budget_guard.py --key-file /etc/ssbu-vultr.key [--cap 6] [--margin 0.10] [--dry-run]

Standard library only. SPDX-License-Identifier: GPL-3.0-or-later"""
import argparse
import json
import sys
import time
import urllib.request

API = "https://api.vultr.com/v2"


def call(key, method, path):
    req = urllib.request.Request(API + path, method=method, headers={"Authorization": "Bearer " + key})
    with urllib.request.urlopen(req, timeout=30) as r:
        body = r.read()
    return json.loads(body) if body else {}


def say(*what):
    print(time.strftime("%Y-%m-%d %H:%M:%S"), *what, flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--key-file", required=True)
    ap.add_argument("--cap", type=float, default=6.0, help="the most the month may cost (USD)")
    ap.add_argument("--margin", type=float, default=0.10, help="act this much before the cap (an hour of charges and rounding)")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    key = open(a.key_file).read().strip()
    acct = call(key, "GET", "/account")["account"]
    spent = float(acct.get("pending_charges") or 0)
    insts = call(key, "GET", "/instances?per_page=500").get("instances", [])
    say("month so far: $%.2f of $%.2f; instances: %s" % (spent, a.cap, ", ".join("%s (%s, %s)" % (i["label"], i["plan"], i["main_ip"]) for i in insts) or "none"))
    if spent < a.cap - a.margin:
        return 0
    say("CAP REACHED: deleting every instance so the month stays under $%.2f" % a.cap)
    for i in insts:
        if a.dry_run:
            say("(dry run) would delete %s %s" % (i["id"], i["label"]))
            continue
        try:
            call(key, "DELETE", "/instances/" + i["id"])
            say("deleted %s %s (%s)" % (i["id"], i["label"], i["main_ip"]))
        except Exception as e:
            say("could not delete %s: %s" % (i["id"], e))
    return 1


if __name__ == "__main__":
    sys.exit(main())
