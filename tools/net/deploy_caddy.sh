#!/bin/sh
# (2026-12-05, security) https for the lobby's web pages and API, the /live video and the game-log uploads: Caddy in front
# of them with a free Let's Encrypt certificate. Run it ON the server as root (sudo sh deploy_caddy.sh).
#   HOST   the name (default: the free sslip.io name of PUBLIC_IP, e.g. 160-34-219-118.sslip.io: no domain needed)
#   PORT   the https port (default 8443: 443 is the game's Online-menu server, nex_server.py)
# (2026-12-07) the live server also serves sotosmashclub.com: its Caddyfile is tools/net/Caddyfile.sotosmashclub (https on
# 443 through nex_server.py --tls-to 127.0.0.1:8444, systemd drop-in ssbu-arenas.service.d/70-tls-to.conf); this script
# writes the plain sslip.io set-up only.
# Port 80 must be reachable from the internet (Let's Encrypt checks it there); the cloud's own firewall (Oracle: the VCN
# security list) too. Caddy runs as its own user, sandboxed; the lobby keeps its plain :8080 for older games.
#   https://HOST:PORT/...           -> the lobby (127.0.0.1:8080), with the caller's address in X-Forwarded-For
#   https://HOST:PORT/hls/... /webrtc/...  -> MediaMTX (8888 / 8889)
#   https://HOST:PORT/ssbu-logs     -> the game-log uploads (nex_server.py on 443, plain, on this machine)
#   /api/stream_auth is never served through it (MediaMTX asks the lobby directly).
set -eu
VER=2.11.9
PUBLIC_IP=${PUBLIC_IP:-$(curl -s -m 5 https://ifconfig.me || true)}
[ -n "$PUBLIC_IP" ] || { echo "PUBLIC_IP not known: PUBLIC_IP=1.2.3.4 sh $0"; exit 1; }
HOST=${HOST:-$(echo "$PUBLIC_IP" | tr . -).sslip.io}
PORT=${PORT:-8443}
case "$(uname -m)" in x86_64) ARCH=amd64 ;; aarch64) ARCH=arm64 ;; *) echo "unknown machine $(uname -m)"; exit 1 ;; esac

T=$(mktemp -d)
cd "$T"
curl -sSLfO "https://github.com/caddyserver/caddy/releases/download/v$VER/caddy_${VER}_linux_$ARCH.tar.gz"
curl -sSLfO "https://github.com/caddyserver/caddy/releases/download/v$VER/caddy_${VER}_checksums.txt"
grep " caddy_${VER}_linux_$ARCH.tar.gz\$" "caddy_${VER}_checksums.txt" | sha512sum -c -   # (the release's own SHA-512 list)
tar xzf "caddy_${VER}_linux_$ARCH.tar.gz" caddy
install -m 755 caddy /usr/local/bin/caddy
cd /; rm -rf "$T"

id caddy >/dev/null 2>&1 || useradd --system --home /var/lib/caddy --create-home --shell /usr/sbin/nologin caddy
install -d -m 755 /etc/caddy
cat > /etc/caddy/Caddyfile <<EOF
{
	http_port 80
	https_port $PORT
	admin off
}
$HOST:$PORT {
	encode gzip
	@authz path /api/stream_auth
	respond @authz 404
	handle_path /hls/* {
		reverse_proxy 127.0.0.1:8888
	}
	handle_path /webrtc/* {
		reverse_proxy 127.0.0.1:8889
	}
	handle /ssbu-logs {
		request_body {
			max_size 41MB
		}
		reverse_proxy 127.0.0.1:443 {
			header_up X-Forwarded-For {remote_host}
		}
	}
	handle {
		reverse_proxy 127.0.0.1:8080 {
			header_up X-Forwarded-For {remote_host}
		}
	}
	header {
		Strict-Transport-Security "max-age=31536000"
		X-Content-Type-Options nosniff
		Referrer-Policy strict-origin-when-cross-origin
		-Server
	}
}
EOF
caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile

cat > /etc/systemd/system/caddy.service <<EOF
[Unit]
Description=Caddy: https for the SSBU lobby's pages, API, video and log uploads
After=network-online.target
Wants=network-online.target

[Service]
User=caddy
Group=caddy
ExecStart=/usr/local/bin/caddy run --config /etc/caddy/Caddyfile --adapter caddyfile
Restart=on-failure
RestartSec=5
AmbientCapabilities=CAP_NET_BIND_SERVICE
CapabilityBoundingSet=CAP_NET_BIND_SERVICE
NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
ReadWritePaths=/var/lib/caddy
Environment=XDG_DATA_HOME=/var/lib/caddy XDG_CONFIG_HOME=/var/lib/caddy
MemoryMax=256M
LimitNOFILE=8192

[Install]
WantedBy=multi-user.target
EOF
systemctl daemon-reload
systemctl enable caddy >/dev/null 2>&1
systemctl restart caddy

for p in 80 "$PORT"; do
	iptables -C INPUT -p tcp --dport "$p" -j ACCEPT 2>/dev/null || iptables -I INPUT -p tcp --dport "$p" -j ACCEPT
done
command -v netfilter-persistent >/dev/null && netfilter-persistent save >/dev/null 2>&1 || true
echo "Caddy $VER: https://$HOST:$PORT/ (the certificate comes within a minute when port 80 is reachable)"
