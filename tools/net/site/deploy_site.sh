#!/bin/sh
# (2026-12-07) sotosmashclub.com: builds the site (build_site.py) on this PC and puts it on the server in
# /var/www/sotosmashclub, then installs tools/net/Caddyfile.sotosmashclub (the landing page at /, the guides, the PDFs;
# the rest stays the lobby's). The old Caddyfile is kept in /var/backups/ssbu and put back if the new one does not
# validate. Only Caddy restarts (about 2 s of no web pages); the lobby, the arenas and the fights are not touched.
#   sh tools/net/site/deploy_site.sh            (from the repository's root, Git Bash)
set -e
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
PY=${PY:-/c/Projects/ssbu-recomp/deps/python/python.exe}
GUIDES=${GUIDES:-/c/Projects/ssbu-recomp/dist/fuentes/guia_en_linea}
PDFS=${PDFS:-/c/Projects/ssbu-recomp/dist}
K="-i $HOME/.ssh/oracle_ssbu.key -o BatchMode=yes"
H=${H:-ubuntu@160.34.219.118}
OUT=$(mktemp -d)
"$PY" "$ROOT/tools/net/site/build_site.py" "$GUIDES" "$PDFS" "$OUT/site"
tar -C "$OUT/site" -czf "$OUT/site.tgz" .
scp -q $K "$OUT/site.tgz" "$ROOT/tools/net/Caddyfile.sotosmashclub" $H:/tmp/
rm -rf "$OUT"
ssh $K $H '
set -e
T=$(date +%Y%m%d_%H%M%S)
sudo mkdir -p /var/backups/ssbu /var/www
sudo rm -rf /var/www/sotosmashclub.new
sudo mkdir -p /var/www/sotosmashclub.new
sudo tar -C /var/www/sotosmashclub.new -xzf /tmp/site.tgz
sudo chown -R root:root /var/www/sotosmashclub.new
sudo find /var/www/sotosmashclub.new -type d -exec chmod 755 {} +
sudo find /var/www/sotosmashclub.new -type f -exec chmod 644 {} +
[ -d /var/www/sotosmashclub ] && sudo mv /var/www/sotosmashclub /var/backups/ssbu/www_$T
sudo mv /var/www/sotosmashclub.new /var/www/sotosmashclub
echo "site: $(sudo find /var/www/sotosmashclub -type f | wc -l) files in /var/www/sotosmashclub"
if ! sudo cmp -s /tmp/Caddyfile.sotosmashclub /etc/caddy/Caddyfile; then
  sudo cp -a /etc/caddy/Caddyfile /var/backups/ssbu/Caddyfile_$T
  sudo install -m 644 /tmp/Caddyfile.sotosmashclub /etc/caddy/Caddyfile
  if ! sudo -u caddy /usr/local/bin/caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile >/tmp/caddy_validate.txt 2>&1; then
    tail -3 /tmp/caddy_validate.txt; sudo cp -a /var/backups/ssbu/Caddyfile_$T /etc/caddy/Caddyfile; echo "the new Caddyfile did not validate: the old one is back"; exit 1
  fi
  sudo systemctl restart caddy
  sleep 3
  echo "caddy: $(systemctl is-active caddy) (old Caddyfile: /var/backups/ssbu/Caddyfile_$T)"
else
  echo "caddy: the Caddyfile is the same, not restarted"
fi
'
sleep 2
for p in / /en/ /guia/ /guia/torneos/ /en/guide/ /descargas/Guia_SSBU_en_linea.pdf /robots.txt /sitemap.xml /og.png /ladder /live /status; do
  printf '%-40s %s\n' "https://sotosmashclub.com$p" "$(curl -s -o /dev/null -w '%{http_code} %{content_type}' "https://sotosmashclub.com$p")"
done
