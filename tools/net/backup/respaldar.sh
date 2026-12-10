#!/bin/sh
# Respaldo de SotoSmash / ssbu-recomp (servidor de Querétaro + código). Corre solo cada noche (crontab) y al
# encender la mini PC. A mano:  sh ~/respaldos/ssbu/respaldar.sh      Ver LEEME.md para qué hay en cada carpeta.
set -u
B="$HOME/respaldos/ssbu"
DIAS=30                       # cuántos días de copias del servidor se guardan
SERVER=respaldo@160.34.219.118
O="-i $HOME/.ssh/ssbu_respaldo -o BatchMode=yes -o IdentitiesOnly=yes -o ConnectTimeout=30"
HOY=$(date -u +%Y-%m-%d)
mkdir -p "$B/servidor/actual" "$B/servidor/diario" "$B/codigo/versiones" "$B/registro"
LOG="$B/registro/$HOY.log"
exec >>"$LOG" 2>&1
echo "== $(date -u '+%Y-%m-%d %H:%M:%S UTC') inicio"
# (una sola copia a la vez)
exec 9>"$B/.lock"
flock -n 9 || { echo "ya hay un respaldo corriendo"; exit 0; }
fallos=""

# 1) servidor: la copia que el servidor prepara cada noche (09:45 UTC) en /var/backups/ssbu-export
if rsync -rlt --delete -e "ssh $O" "$SERVER:" "$B/servidor/actual/"; then
    rm -rf "$B/servidor/diario/$HOY"
    cp -al "$B/servidor/actual" "$B/servidor/diario/$HOY"     # (enlaces duros: un día sin cambios casi no ocupa)
    ls -1d "$B/servidor/diario/"????-??-?? | head -n -$DIAS | while read -r viejo; do rm -rf "$viejo"; done
    echo "servidor ok: $(head -1 "$B/servidor/actual/HECHO.txt" 2>/dev/null)"
else
    fallos="$fallos servidor"
fi

# 2) código: espejo completo de git (todas las ramas y etiquetas) de tu repositorio y del original
espejo() {   # espejo <url> <carpeta>
    if [ -d "$2" ]; then
        git -C "$2" remote set-url origin "$1"      # (2026-12-09: el repositorio se mudó a latam-smash-club)
        git -C "$2" remote update --prune >/dev/null
    else
        git clone --quiet --mirror "$1" "$2"
    fi
}
espejo https://github.com/Rsoto95/latam-smash-club.git "$B/codigo/ssbu-recomp.git" || fallos="$fallos codigo"
espejo https://github.com/OpenSmash-Ultimate/ssbu-recomp.git "$B/codigo/opensmash-original.git" || fallos="$fallos original"
case "$fallos" in *codigo*) ;; *) echo "código ok: $(git -C "$B/codigo/ssbu-recomp.git" log -1 --format='%h %cd' --date=short main 2>/dev/null)" ;; esac

# 3) versiones publicadas (los zip del runtime): baja solo las que falten
python3 - "$B/codigo/versiones" <<'PY' || fallos="$fallos versiones"
import json, os, sys, urllib.request
dst = sys.argv[1]
nuevas = 0
page = 1
while True:
    req = urllib.request.Request("https://api.github.com/repos/Rsoto95/latam-smash-club/releases?per_page=100&page=%d" % page,
                                 headers={"Accept": "application/vnd.github+json", "User-Agent": "respaldo"})
    rels = json.load(urllib.request.urlopen(req, timeout=60))
    if not rels:
        break
    for r in rels:
        d = os.path.join(dst, r["tag_name"].replace("/", "_"))
        os.makedirs(d, exist_ok=True)
        notas = os.path.join(d, "NOTAS.txt")
        if not os.path.exists(notas):
            with open(notas, "w") as f:
                f.write("%s\n%s\n\n%s\n" % (r.get("name") or r["tag_name"], r.get("published_at"), r.get("body") or ""))
        for a in r.get("assets", []):
            p = os.path.join(d, a["name"])
            if os.path.exists(p) and os.path.getsize(p) == a["size"]:
                continue
            tmp = p + ".part"
            with urllib.request.urlopen(urllib.request.Request(a["browser_download_url"], headers={"User-Agent": "respaldo"}), timeout=300) as f, open(tmp, "wb") as o:
                while True:
                    chunk = f.read(1 << 20)
                    if not chunk:
                        break
                    o.write(chunk)
            os.replace(tmp, p)
            nuevas += 1
    page += 1
print("versiones ok: %d nuevas, %d en total" % (nuevas, len(os.listdir(dst))))
PY

# 4) estado + limpieza de registros viejos
ls -1 "$B/registro/"*.log | head -n -60 | xargs -r rm -f
if [ -z "$fallos" ]; then
    echo "OK $(date -u '+%Y-%m-%d %H:%M UTC')  |  ocupa $(du -sh "$B" | cut -f1)" > "$B/estado.txt"
else
    echo "FALLÓ:$fallos  $(date -u '+%Y-%m-%d %H:%M UTC')  (ver registro/$HOY.log)" > "$B/estado.txt"
fi
cat "$B/estado.txt"
