#!/usr/bin/env bash
# (2026-12-04) The players' streams on this server (/live of the lobby): installs MediaMTX, the video server that takes
# OBS's stream and gives it to the web page. Run it ON the lobby's server (deploy_lobby.sh first):
#     sudo bash deploy_live.sh                      (PUBLIC_IP=<the server's public address>, else it is looked up)
# MediaMTX asks the lobby (POST http://127.0.0.1:$STATUS_PORT/api/stream_auth) whether a key may publish on a path:
# each account has its path and key on /live (log in with the account code). Watching is open to anyone.
# Ports (open them in the cloud firewall too: oci_live_ports.sh in Oracle Cloud Shell):
#   TCP 8889  WebRTC: OBS's WHIP and the page's player        UDP + TCP 8189  WebRTC's video
#   TCP 1935  RTMP (an older OBS without WHIP)                  TCP 8888  HLS (the player of an RTMP stream)
# The control API stays on 127.0.0.1:9997 (the lobby reads which streams are live there). No transcoding: the video is
# passed on as OBS sends it, so it fits a small VM; each viewer costs the stream's bitrate of upload.
# Remove: systemctl disable --now ssbu-live; rm -r /opt/ssbu-live /etc/ssbu-live; (and the firewall rules)
set -euo pipefail
VERSION="v1.22.1"
SHA256="654fefeaefacec7af6b439ab918cddef24189111a50a6df23ee29aa0c0c31d13"     # (mediamtx_v1.22.1_linux_amd64.tar.gz, its release's checksums.sha256)
STATUS_PORT="${STATUS_PORT:-8080}"
PUBLIC_IP="${PUBLIC_IP:-}"
MAX_READERS="${MAX_READERS:-20}"          # viewers of one stream at most (each one is the stream's bitrate of upload)
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
[ "$(uname -m)" = x86_64 ] || { echo "this script installs the x86_64 build of MediaMTX (this machine: $(uname -m))"; exit 1; }
[[ "$STATUS_PORT" =~ ^[0-9]+$ && "$MAX_READERS" =~ ^[0-9]+$ ]] || { echo "STATUS_PORT and MAX_READERS must be numbers"; exit 1; }
if [ -z "$PUBLIC_IP" ]; then
    PUBLIC_IP=$(curl -fsS --max-time 8 https://checkip.amazonaws.com | tr -d '[:space:]' || true)
fi
[[ "$PUBLIC_IP" =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "the public address is not known: PUBLIC_IP=<address> sudo -E bash deploy_live.sh"; exit 1; }

# ---- MediaMTX itself (a pinned release, its checksum checked)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
curl -fsSL --max-time 120 -o "$TMP/mtx.tar.gz" "https://github.com/bluenviron/mediamtx/releases/download/$VERSION/mediamtx_${VERSION}_linux_amd64.tar.gz"
echo "$SHA256  $TMP/mtx.tar.gz" | sha256sum -c --quiet - || { echo "the download's checksum is wrong: nothing installed"; exit 1; }
tar -xzf "$TMP/mtx.tar.gz" -C "$TMP" mediamtx
install -d -m 755 /opt/ssbu-live /etc/ssbu-live
install -m 755 "$TMP/mediamtx" /opt/ssbu-live/mediamtx

cat > /etc/ssbu-live/mediamtx.yml <<EOF
# written by deploy_live.sh: the players' streams for the lobby's /live page
logLevel: warn
logDestinations: [stdout]
readTimeout: 10s
writeTimeout: 10s
# publishing: the lobby checks the account's path and key; watching is open
authMethod: http
authHTTPAddress: http://127.0.0.1:$STATUS_PORT/api/stream_auth
authHTTPExclude:
  - action: read
  - action: playback
  - action: api
  - action: metrics
  - action: pprof
api: true
apiAddress: 127.0.0.1:9997
metrics: false
pprof: false
playback: false
rtsp: false
srt: false
moq: false
rtmp: true
rtmpAddress: :1935
hls: true
hlsAddress: :8888
hlsAllowOrigins: ["*"]
hlsVariant: lowLatency
webrtc: true
webrtcAddress: :8889
webrtcAllowOrigins: ["*"]
webrtcLocalUDPAddress: :8189
webrtcLocalTCPAddress: :8189
webrtcIPsFromInterfaces: false
webrtcAdditionalHosts: [$PUBLIC_IP]
pathDefaults:
  maxReaders: $MAX_READERS
paths:
  # an account's path (live.py STREAM_ID_RE); any other path is refused
  "~^s[0-9a-f]{8}\$":
EOF

cat > /etc/systemd/system/ssbu-live.service <<EOF
[Unit]
Description=SSBU players' streams (MediaMTX $VERSION for the lobby's /live)
After=network-online.target ssbu-lobby.service
Wants=network-online.target

[Service]
ExecStart=/opt/ssbu-live/mediamtx /etc/ssbu-live/mediamtx.yml
Restart=always
RestartSec=3
DynamicUser=yes
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
NoNewPrivileges=yes
MemoryMax=220M
CPUWeight=50
Nice=5
LogRateLimitIntervalSec=60
LogRateLimitBurst=100

[Install]
WantedBy=multi-user.target
EOF

# ---- the VM's own firewall (Oracle's Ubuntu images: iptables rules before the final REJECT; ufw if it is active)
if command -v ufw >/dev/null && ufw status | grep -q "Status: active"; then
    for p in 1935/tcp 8888/tcp 8889/tcp 8189/tcp 8189/udp; do ufw allow "$p"; done
else
    for p in 1935 8888 8889 8189; do
        iptables -C INPUT -p tcp --dport "$p" -j ACCEPT 2>/dev/null || iptables -I INPUT 1 -p tcp --dport "$p" -j ACCEPT
    done
    iptables -C INPUT -p udp --dport 8189 -j ACCEPT 2>/dev/null || iptables -I INPUT 1 -p udp --dport 8189 -j ACCEPT
    if command -v netfilter-persistent >/dev/null; then netfilter-persistent save; else
        echo "note: install iptables-persistent to keep the firewall rules after a reboot"; fi
fi

systemctl daemon-reload
systemctl enable ssbu-live >/dev/null
systemctl restart ssbu-live
sleep 2
systemctl --no-pager status ssbu-live | head -5
curl -fsS --max-time 3 http://127.0.0.1:9997/v3/paths/list >/dev/null && echo "MediaMTX answers on 127.0.0.1:9997 (the lobby sees the streams)"
echo "streams on this server: public address $PUBLIC_IP. Logs: journalctl -u ssbu-live -f"
echo "remember the cloud firewall: TCP 1935 8888 8889 8189, UDP 8189 (oci_live_ports.sh in Oracle Cloud Shell)"
