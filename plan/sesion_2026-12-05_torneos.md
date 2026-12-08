# Sesión 2026-12-05 (noche): torneos dentro del juego

Rama `feature/tournament` en `C:\Projects\ssbu-scene`. Commits locales: no hay push, ni release, ni deploy.

| Commit | Qué |
|---|---|
| 772cbc0c | servidor: reglas del dueño y manejo de fallas (lobby 2.6) |
| ce9b082d | juego: pantalla Tournament y botón del panel ZR |
| 434f1e61 | juego: resultados con piloto; texto "Tournament: agreeing..." |
| e826304b | juego: la pantalla también en Linux y Mac |

## Qué quedó probado
- **Servidor:** `test_tournament.py`, `test_tournament_lobby.py`, `test_ssbu_lobby.py` y `test_ladder.py` pasan.
- **Dos juegos contra un lobby local** (`plan/scene_research/two_games`, logs `t6`): un torneo completo sin tocar nada.
  1. Game1 lo crea; los dos se inscriben y Game1 lo empieza.
  2. Winners Final BO5: strikes 1-2-1 → Town and City; después ban del ganador y pick del perdedor (Smashville).
  3. Cada game parte desde el menú principal; los resultados avanzan solos y los dos vuelven a la pantalla.
  4. Grand Final BO5 y campeón.
  5. Las reglas entran a la pelea: 3 vidas, 7:00, sin objetos ni peligros, el escenario del set.
- **Linux:** gcc de todos los .c tocados. g++ de menu.cpp con un SDL falso: sin errores de torneos.

- **Desconexión real** (logs `t8`): el juego 2 se cerró en plena pelea y volvió a los 90 s → el game se repitió y el set siguió.
  - Arreglado en 031c5295: con el juego del rival cerrado, el lobby ahora arranca solo los 5 minutos y avisa al que se quedó.
  - Antes esperaba hasta 9 minutos sin decir nada.

## Arreglos que salieron de la prueba
- El estado de inscripción se llama `signup` (no `open`).
- El lobby manda `me` también en signup/checkin. Si no, el juego se inscribía una y otra vez.
- El piloto de resultados también corre para un game de torneo.
- `SSBU_LADDER_MACHINE` (solo pruebas, solo con un lobby 127.x): dos juegos en una PC = dos cuentas.

## Para el dueño (lo que falta y necesita su OK)
1. **Probar:**
   - Su propio par de juegos: `.bat` de Custom Room con `SSBU_TOURNEY_TEST` sin poner (a mano).
   - O con amigos, en la rama de prueba.
2. **Push de la rama + prerelease** del runtime (F1 > Version to follow).
3. **Deploy del lobby 2.6 a Oracle:**
   - 3-way merge (base `scratchpad/srv/new26.py` o la versión de main).
   - Revisar antes que no haya peleas (`/online.json`).
   - `--tournament-admins <cuenta del dueño>` en `/etc/systemd/system/ssbu-lobby.service`.
4. **Guías:**
   - `dist/fuentes/guia_en_linea/guia_torneos_es.html` y `tournament_guide_en.html`.
   - PDFs en `dist/Guia_Torneos_SSBU_20261205.pdf` y `dist/SSBU_Tournament_Guide_English_20261205.pdf`.
   - `docs/GUIA_TORNEOS.md` en la rama.

## Límite conocido
- Mientras el rival está caído, la pelea del que se quedó sigue "sola" (adivinando los controles del otro), como en Ranked.
- El resultado de esa pelea no cuenta (se repite o se le da por los 5 min). Cortar la pelea apenas se cae el rival queda para después.

## Notas
- Para probar a mano: `C:\Projects\ssbu-recomp\Test Torneo (2 juegos).bat` (dos juegos + lobby local 2.6, cada uno su cuenta).
- `SSBU_TOURNEY_BUTTON=0` deja "Local Wireless" como estaba.
- Autopiloto de prueba:
  - `SSBU_TOURNEY_TEST=<fighter>` (look, sign up, strike/ban/pick el primero libre, ready).
  - `SSBU_TOURNEY_TEST_ORG=1` (crea "Night Cup" y lo empieza con 2).
- Web `/tournament/<id>`: botones del organizador para disputas ("Game para X", "Repetir el game") y "Pausar el set".
