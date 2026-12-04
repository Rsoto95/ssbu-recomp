#!/bin/sh
# (2026-12-04) installs egress_guard.py on the Oracle VM: every 5 minutes it adds up what the VM sent this month and stops
# this server's video (ssbu-live) at 8 TB, until the next month (Oracle's free tier includes 10 TB). Run with sudo, from
# the folder with egress_guard.py. The log: journalctl -u ssbu-egress-guard
set -e
install -m 755 egress_guard.py /opt/ssbu-live/egress_guard.py
cat > /etc/systemd/system/ssbu-egress-guard.service <<'UNIT'
[Unit]
Description=SSBU: stop this server's video at 8 TB sent in a month (Oracle includes 10 TB)

[Service]
Type=oneshot
ExecStart=/usr/bin/python3 /opt/ssbu-live/egress_guard.py --cap-tb 8
UNIT
cat > /etc/systemd/system/ssbu-egress-guard.timer <<'UNIT'
[Unit]
Description=SSBU: the monthly egress cap, every 5 minutes

[Timer]
OnBootSec=1min
OnUnitActiveSec=5min

[Install]
WantedBy=timers.target
UNIT
systemctl daemon-reload
systemctl enable --now ssbu-egress-guard.timer
systemctl start ssbu-egress-guard.service
journalctl -u ssbu-egress-guard -n 3 --no-pager
