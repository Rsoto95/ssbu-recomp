# Respaldo de SotoSmash (ssbu-recomp)

Todo se respalda solo, cada noche a las 10:30 UTC (4:30 am en México) y cada vez que se enciende la mini PC.
Para ver si el último salió bien:  `cat ~/respaldos/ssbu/estado.txt`
Para correrlo a mano:              `sh ~/respaldos/ssbu/respaldar.sh`

## Qué hay en cada carpeta

```
respaldos/ssbu/
├── estado.txt                 OK o FALLÓ, y cuándo
├── respaldar.sh               el script que hace todo
├── registro/                  qué pasó cada día (60 días)
├── servidor/                  el servidor de Querétaro (Oracle, 160.34.219.118)
│   ├── actual/                la copia más reciente
│   │   ├── datos/
│   │   │   ├── ladder.db              ranking, cuentas, torneos, anuncios (base de datos SQLite)
│   │   │   ├── ssbu-lobby/replays/    las repeticiones de las peleas
│   │   │   ├── ssbu-lobby/media/      el logo de SotoSmash
│   │   │   ├── ssbu-lobby/icons/      íconos de personajes de la página
│   │   │   ├── ssbu-arenas/           datos del servidor del menú Online
│   │   │   └── ssbu-live/             datos de las transmisiones
│   │   ├── logs_jugadores/            los logs que subieron los jugadores
│   │   ├── config/                    programas y configuración del servidor
│   │   │   ├── opt/                   /opt/ssbu-lobby, ssbu-arenas, ssbu-live
│   │   │   ├── etc/caddy/             la página https (sotosmashclub.com)
│   │   │   ├── systemd/               los servicios y sus ajustes
│   │   │   └── sbin/                  scripts de respaldo del servidor
│   │   └── HECHO.txt                  cuándo lo preparó el servidor
│   └── diario/AAAA-MM-DD/     una copia por día, 30 días (lo que no cambia no ocupa espacio extra)
└── codigo/
    ├── ssbu-recomp.git        tu repositorio completo: todas las ramas, etiquetas e historial
    ├── opensmash-original.git el proyecto original (OpenSmash-Ultimate)
    └── versiones/<etiqueta>/  cada versión publicada (el zip del runtime + NOTAS.txt)
```

## Cómo se usa si algo se pierde

- **Sacar el código:** `git clone ~/respaldos/ssbu/codigo/ssbu-recomp.git ssbu-recomp`
  Para subirlo a otro lado (otro GitHub, otro servidor): `git -C ~/respaldos/ssbu/codigo/ssbu-recomp.git push --mirror <url nueva>`
- **Recuperar el ranking de un día:** `servidor/diario/<día>/datos/ladder.db` va en `/var/lib/ssbu-lobby/ladder.db`
  del servidor (con el lobby detenido, dueño `ssbu-lobby`).
- **Servidor nuevo desde cero:** `config/` tiene los programas y servicios tal cual estaban; `datos/` va en `/var/lib/`.

## Seguridad

- La mini PC entra al servidor con la llave `~/.ssh/ssbu_respaldo`, como usuario `respaldo`, que **solo puede leer**
  la carpeta `/var/backups/ssbu-export` (no puede abrir una terminal ni escribir nada).
- Aquí hay datos privados (cuentas de jugadores, configuración del servidor): esta carpeta es solo para tu usuario.
- Si un día se hace privado el repositorio de GitHub, el espejo del código va a necesitar una llave o token.
