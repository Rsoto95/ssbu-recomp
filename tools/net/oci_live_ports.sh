#!/usr/bin/env bash
# (2026-12-04) Opens the ports of the players' streams (deploy_live.sh: MediaMTX for the lobby's /live) in the default
# security list of an Oracle Cloud VCN, from Oracle Cloud Shell (the ">_" terminal of the console, already signed in).
# Paste it there, or:
#     bash oci_live_ports.sh [VCN name]          (default: the only / first VCN of the tenancy's root compartment)
# Ports: TCP 1935 (RTMP), 8888 (HLS), 8889 (WebRTC / WHIP), 8189 (WebRTC video over TCP); UDP 8189 (WebRTC video).
# Rules already there are kept; nothing else is changed.
set -euo pipefail
C="${OCI_TENANCY:?run this in Oracle Cloud Shell (OCI_TENANCY is not set)}"
if [ -n "${1:-}" ]; then VCN=$(oci network vcn list -c "$C" --display-name "$1" --query 'data[0].id' --raw-output)
else VCN=$(oci network vcn list -c "$C" --query 'data[0].id' --raw-output); fi
[ -n "$VCN" ] && [ "$VCN" != null ] || { echo "no VCN found"; exit 1; }
SL=$(oci network vcn get --vcn-id "$VCN" --query 'data."default-security-list-id"' --raw-output)
oci network security-list get --security-list-id "$SL" --output json > /tmp/ssbu_sl.json
python3 > /tmp/ssbu_in.json <<'PY'
import json
rules = json.load(open("/tmp/ssbu_sl.json"))["data"]["ingress-security-rules"]
def has(proto, p):
    for r in rules:
        o = r.get("udp-options" if proto == "17" else "tcp-options") or {}
        g = o.get("destination-port-range") or {}
        if r.get("protocol") == proto and r.get("source") == "0.0.0.0/0" and g.get("min", 0) <= p <= g.get("max", -1):
            return True
    return False
add = []
for proto, p, what in [("6", 1935, "SSBU streams: RTMP"), ("6", 8888, "SSBU streams: HLS"), ("6", 8889, "SSBU streams: WebRTC / WHIP"),
                       ("6", 8189, "SSBU streams: WebRTC video (TCP)"), ("17", 8189, "SSBU streams: WebRTC video")]:
    if not has(proto, p):
        key = "udp-options" if proto == "17" else "tcp-options"
        add.append({"protocol": proto, "source": "0.0.0.0/0", "source-type": "CIDR_BLOCK", "is-stateless": False,
                    "description": what, key: {"destination-port-range": {"min": p, "max": p}}})
print(json.dumps(rules + add if add else None))
PY
if [ "$(cat /tmp/ssbu_in.json)" != null ]; then
    oci network security-list update --security-list-id "$SL" --ingress-security-rules file:///tmp/ssbu_in.json --force >/dev/null
    echo "ports opened: TCP 1935 8888 8889 8189; UDP 8189"
else echo "the ports were already open"; fi
