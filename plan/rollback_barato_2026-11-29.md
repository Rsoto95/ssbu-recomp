# Rollback barato (opción 3): resumen de la noche del 2026-11-29

Rama `rb-cheap` en el worktree `C:\Projects\ssbu-rbonce` (sale de main `e0df1ced`). **No se ha subido ni hay release.**

## Cambios (5 commits)
| Commit | Qué hace |
|---|---|
| `f2931080` | Un frame real solo guarda el estado (captura) si el frame siguiente va a usar un input adivinado. Si el input del rival ya llegó, ese estado nunca se carga. Guarda igual cada 8 frames. `SSBU_RB_NET_CAPSKIP=0` lo apaga. |
| `e682cf72` | Cuando se salta la captura, igual le da su turno al mezclador de sonido (`nnaudio_grant`). Sin esto, el hilo de sonido se atrasaba y la siguiente captura esperaba hasta 30 ms. |
| `dd1ee54f` | Al saltar la captura ya no se detienen los hilos (fue lo más rápido en las pruebas). `SSBU_RB_NET_CAPSKIP=2` los detiene, para probar. |
| `0b509c16` | **Renderer Vulkan:** después de cada rollback, la carga del estado reescribe memoria y los buffers de compute "guardados" se devolvían leyendo memoria de GPU con el CPU (~20 ms por MB). Ahora se copian por GPU (el camino rápido que ya existía). Mismo resultado. |
| `1c122604` | Solo pruebas: `SSBU_PROF15=g...` (profiler que muestrea solo durante los frames recalculados) y `SSBU_RB_TEST_REPORT=1` (escribe los reportes al final de una prueba). |

## Resultados (modo loop: una copia del juego, el rival es un bot con inputs atrasados, 3600 frames)
| Prueba | Antes | Después |
|---|---|---|
| Sin rollbacks (delay 4), trabajo por frame, promedio / p99 | 5.72 / 8.38 ms | **4.05 / 7.11 ms** |
| Igual, con sonido | 5.27 ms | **3.72 ms** |
| Rollbacks de 1 frame: frames > 16.7 ms | 6.3 % | **0 %** |
| Rollbacks de 2 frames: frames > 16.7 ms | 6.8 % (p99 57.6 ms) | **1.3 %** (p99 17.1 ms) |
| Rollbacks de 2 frames, determinista: frames > 16.7 ms | 8.4 % (p99 93.8 ms) | **1.9 %** (p99 17.6 ms) |

- **La simulación no cambia:** los hashes de la pelea son idénticos en todas las comparaciones (A/B1/B2, y H0/H1 con rollbacks de 2 frames).
- **El sonido no cambia:** mismos buffers y mismo ritmo (8740 en 100 s, con y sin el cambio).
- Logs en `C:\Projects\ssbu-recomp\build_1305\work\tests\logs\` (`r1_lp*.txt`, `n11_lp*.log`, `p15_lpC2.txt`). El exe de prueba es `build_1305\work\ssbu_rbcheap.exe` (tu `ssbu_native.exe` no se tocó).

## Qué cuesta ahora un rollback (en esta PC)
- **Rollback de 1 frame:** ~8 ms por tick (cabe de sobra en 16.7).
- **Rollback de 2 frames:** ~14.5 ms promedio (el 14 % de esos ticks se pasa).
- **Un frame recalculado:** ~2.8–3.1 ms. Según el profiler, ~22 % se va en el recolector de basura de Lua del juego (no se puede saltar sin riesgo de desync) y ~19 % en las capturas de los frames recalculados.

## Pendiente (para decidir mañana)
1. **Prueba real entre dos PCs** antes de publicar (Fumino / Laslow), con el exe de la rama.
2. **Fase 4: bajar el delay automático.** Con estos cambios, en una PC como la tuya se puede quitar el "+1" de `delay_for_rtt` (`net_session.c`) y aceptar rollbacks de 1 frame: 1 frame menos de delay. Hay PCs débiles en los logs (26 % de frames lentos sin rollback), así que conviene hacerlo **adaptativo**: cada juego manda en el handshake cuánto le cuesta un rollback, y el delay baja solo si a los dos les alcanza.
3. **Más adelante:** que las capturas de los frames recalculados sean más baratas (`memcmp` de los "extras" ~10 % del tiempo de re-run).
4. El arnés de dos copias (`tests/rbn_pair.py`) está desactualizado: se conectó al lobby público. No usarlo sin `SSBU_ONLINE_MENU=0`.
