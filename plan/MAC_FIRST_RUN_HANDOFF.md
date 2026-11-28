# macOS first run: state and handoff (2026-11-27)

Read this first when you pick up the Mac port. It records the first real run of ssbu-recomp on a Mac (Apple M1 Pro,
macOS 26.5.2, 32 GB, MoltenVK 1.4.2, SDL 3.4.20), every fix made, and how the "zoom" bug was found and fixed.

**Rule (the owner's, non-negotiable):** every Mac change must leave the Windows and Linux builds exactly the same code.
Use `#ifdef __APPLE__` (plus `__aarch64__` for arm64 things), macOS-only files, or the macOS branch of `build.py`. Never
broad guards like `#ifndef _WIN32`. See `.claude/skills/ssbu-mac-port-rules/SKILL.md`.

**Test launches are offline:** `--env SSBU_ONLINE=off`. The owner speaks Spanish: answer in Spanish.

## Setup on this Mac

- Repo: `~/Projects/ssbu-recomp`, on `main` (93f0344), the fixes below are committed on the branch `fix/mac-build` (not pushed yet); all Mac work goes on that branch.
- Dump: `~/Documents/ssbu-recomp/dump` (used directly as `--dump`).
- Build / rebuild: `caffeinate -ims bash scripts/macos/install_mac.sh --dump ~/Documents/ssbu-recomp/dump`
  (the first full build took ~3 h of compile; after a runtime change only the link step reruns, ~30 s).
  **The Mac sleeps after 1 min idle and that pauses builds: always use `caffeinate`.**
- Launcher: `~/Desktop/SSBU.app` (opens Terminal, runs `./play_mac.sh`).
- Test launch from a shell (it can open the window now):
  ```
  export VK_DRIVER_FILES=/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json; ulimit -n 4096
  deps/venv/bin/python scripts/run.py --mac --play --seconds 60 --env SSBU_ONLINE=off [--env NAME=VALUE ...]
  ```
- Screen captures from the shell work (`screencapture -x -t jpg file.jpg`; Terminal has the permission). Method used
  for the zoom bug: launch, wait ~45 s, take 24 captures in a row, tile them with
  `ffmpeg -i k%d.jpg -vf "scale=320:-1,tile=6x4" -frames:v 1 tile.jpg` and count stretched frames.
- Vulkan validation is installed (`brew install vulkan-validationlayers`): run with
  `VK_LAYER_PATH=/opt/homebrew/opt/vulkan-validationlayers/share/vulkan/explicit_layer.d` and `--env SSBU_VK_VALIDATE=1`.
- Logs: `build-macos/logs/game_*.log`.

## Fixes made (all Apple-only, uncommitted)

| File | Problem on the Mac | Fix |
|---|---|---|
| `runtime/nnunwind.c` | link: `<ucontext.h>` needs `_XOPEN_SOURCE` on macOS | include only `!_WIN32 && !__APPLE__` (only the Linux bail uses it) |
| `runtime/rollback/model/game_state.c` | link: 11 symbols main started to use after the macOS stubs were written | stubs in the existing `#ifdef __APPLE__` block: `g_ra_phase`, `g_rgs_next`, `r1_net_on`, `r1_pad_id`, `r1_addr_class`, `rbg_*` (all "offline") |
| `runtime/net_off.c` (macOS-only file) | link: `net_match_find_rb_key`, `net_rb_path_stats` missing | stubs |
| `runtime/hostrt.c` | crash at start: `audit_trivial` decodes x86-64 code; on arm64 it took byte 0xE9 for a jmp | `return 0` under `__APPLE__ && __aarch64__` |
| `runtime/display.c` + `runtime/boot.c` | "SDL video cannot start: No available video device": Cocoa allows windows only on the main thread | macOS: `window_thread()` runs on the main thread from `display_init`, the main thread pumps events (`display_main_pump`) while it waits for the game (`wait_game_thread`, = `WaitForSingleObject` elsewhere) |
| `runtime/plat_posix.c` (macOS futex emulation) | black screen at frame 2: `nn::os::TryWaitEvent` spun forever; `os_sync_wait_on_address_with_timeout` rejects a 0 timeout with EINVAL, which `cv_wait` took for a wake | 0 timeout answers like the Linux futex: EAGAIN if the word changed, else ETIMEDOUT |
| `runtime/display.c` + `runtime/nvn_vk.c` | game ran at 60 fps behind a black window: `SDL_Vulkan_CreateSurface` on the render thread made the Metal view off the main thread | macOS: `SDL_Metal_CreateView` on the main thread (window_thread), `vkCreateMetalSurfaceEXT` on that layer in nvn_vk (log line "surface on the window's Metal layer") |
| `runtime/nvn_vk_draw.c` | stop at the start of a fight: border colour (1,1,1,0) needs `VK_EXT_custom_border_color`, MoltenVK has none (Metal has 3 border colours) | macOS: opaque white on depth-compare samplers, transparent black otherwise |
| `runtime/display.c` | (Retina) | `SDL_WINDOW_HIGH_PIXEL_DENSITY` on macOS: swapchain 2560x1440, SDL view / layer / swapchain agree |
| `runtime/nvn_vk_draw.c` | the zoom bug (see below) | `ring_raw` clears the gap after every copy in the stream ring |

Also: `.claude/skills/ssbu-mac-port-rules/SKILL.md` (new, the Windows/Linux-untouched rule).

Self-tests after the last build: pad 66/66, C++ runtime 145/145, rollback rb_test passed; SDK self-test 7 failures, all
album movie recording (accepted on macOS).

## What works now

Window opens, intro movie with sound, title, main menu ~58-60 fps, stage select, keyboard, F1 menu draws. First run
compiles pipelines (stalls up to ~4 s; cache in `build-macos/cache`, ~500 MB after the first runs). A fight was not yet
seen running after the border-colour fix (the zoom bug got in the way).

## FIXED (2026-11-27): the "zoom" flicker

**What it was:** about four frames in five were stretched exactly 4x horizontally (1x vertically, from the left edge).
**Cause:** the vertex stage of the game's last draw of every frame (vs #62 / fs #53: the full-screen triangle that copies the
finished picture into the window texture) tests the word right AFTER its 64-byte uniform buffer (word 16) and takes
another path when it is not 0. In guest memory that word is 0. Our copy in the stream ring holds only the 64 bytes; what
follows, up to the next 256-byte offset, was whatever an earlier lap of the ring had left. Metal checks no bounds, so
the stage read that. Measured over a 40 s run: 1278 of 1278 stretched frames had a non-zero word there, 336 of 336 good
frames had 0.
**Fix:** `runtime/nvn_vk_draw.c` `ring_raw`, `#ifdef __APPLE__`: the gap after every copy up to the next aligned offset
is cleared (`SSBU_MAC_RINGPAD=0` turns it off for a test). With it 0 stretched frames of 1446, without it 1306 of 1638;
79 of 79 saved frames clean in a 75 s run through the film, the menus and a fight.
**Also:** `VK_CBKEEP_DEFAULT 0` on macOS was a wrong lead of the first session and is removed (1 again, as elsewhere).
The test tools of the search (SSBU_MAC_ZC, SSBU_MAC_ZOOMDBG, SSBU_MAC_ZT, ...) are removed.
**How it was found (for a next picture fault):** `SSBU_SHOT_EVERY` / `SSBU_SHOT_DIR` save the window texture;
`SSBU_DRAWTAG=1` prints every draw's inputs; the stage files are `build-macos/cache/vk/stage/<stage>_<hash>.st` (the
SPIR-V hash is at byte 32, file in `cache/vk/spv/`), readable with `/opt/homebrew/bin/spirv-dis`.
Still open in the macOS write watch (plat_posix.c `ww_reset`): a write between the mark clear and the second mprotect
of a page another thread had just made writable is not recorded (narrow race, not seen to matter).

## Frame rate in a first fight (2026-11-27): pipelines made at their draw

**What it was:** in a fight with fighters / a stage not played before, 25 to 50 ms a frame went to pipelines made at
their draw ("pipelines not made ahead", "holds so far" in the `nvn_vk_perf` lines). MoltenVK has neither
VK_EXT_graphics_pipeline_library nor dynamic vertex input, so the pipeline key holds the vertex layout and the blend state,
which only the draw knows: nothing of what Windows / Linux prepare at loading screens works here.
**Measured (scripted battle, `SSBU_VK_HOLDLOG=1`):** the time is the compilation of each STAGE and Metal keeps it: both
stages new 205 ms, only the vertex stage new 103 ms, only the fragment stage new 42 ms, both compiled before for
another key 6 ms. Guessing the exact key from pipes.bin is right only 22 % of the time (36 % with three tries).
**Two changes (macOS only; code in `runtime/nvn_vk_draw.c` around the include of `nvn_vk_m4.c`, which only names the
`NVK_*` macros on lines it already had, because its WD_SLEEP uses `__LINE__`):**
1. `mg_guess`: when the game hands a program over, a worker makes one pipeline of the pair with a guessed key (the
   most used key whose vertex layout fits the vertex stage). A wrong guess has still compiled both stages.
   `SSBU_MAC_GUESS=0` turns it off.
2. Whole pipelines are made without the shared VkPipelineCache: MoltenVK holds that cache's lock for the whole
   compilation of a shader, so the eight workers compiled one at a time (3,200 guessed pipelines: 2,172 s of worker time
   with the cache, 457 s without; the start-up list of 1,070 pipelines: 16.4 s -> 4.1 s). `SSBU_MAC_PCACHE=1`: as before.
   With change 1 alone (cache lock kept) the fight got WORSE (139 s of holds): never turn 2 off and leave 1 on.
**Results (holds in the fight; each line = the same scripted battle from the same starting caches):**
- lighter battle: no guess 8.5 / 11.8 / 16.0 s -> one guessed key 3.1 / 2.9 / 3.1 s; worst frame 2 s -> 0.6 s; a second
  run of it 0.4 to 0.8 s.
- heavier battle (47 pipelines whose stages are handed over as the fight begins): no guess 15.3 s, one key 8.4 s,
  three keys 12.4 s, three keys + `shader_wait = skip` 10 ms (3,784 draws left out over 213 frames).
The price: the callers of nvnProgramSetShaders are held 44 to 49 s in all (loading screens) the first time, about 9 s on
later runs (the guesses are made again each run; they hit Metal's cache).
**Tried and dropped:** all guesses on threads that hold nobody: 18 s of holds (the compilation has no time without the
loading screen's hold, and competes with the draws). More than one key a pair (layout of the vertex code x states of the
fragment code; more exact keys, 36 to 71 against 3 to 17): worse, see above; kept as `SSBU_MAC_GUESS=<n>`, default 1.
Compiling everything with the shared pipeline cache: 139 s of holds. OpenGL is no way out on macOS (4.1, no compute).
**What is left** are pairs the game hands over and draws in the same frames (the start of a fight with new fighters):
only `shader_wait = skip` avoids those holds.
**How to measure again:** `tests/seq_battle_play_fast.txt` with `--seed 7 --env SSBU_SKIP_MOVIES=1 --env SSBU_VK_HOLDLOG=1`
and a `--userdata` copy of its own that is NOT refreshed between runs (the battle's content follows the save: one
comparison here was wrong for that reason); before each run put back the same pipes.bin and the same copy of Metal's
cache (`$(getconf DARWIN_USER_CACHE_DIR)com.apple.metal`, four files). An `SSBU_VK_CACHE` path must be SHORT (file names
are built in 128-byte buffers: a long path cuts them and the run fails with SPIR-V errors). Emptying Metal's cache makes
the next start take minutes: keep a copy. In zsh, `set -- $var` does not split words.

## Online play and rollback on macOS (2026-11-27, evening and night)

**State:** the macOS build links the real online code and the rollback state, as Linux does. Online without rollback was
tried by the owner (joined the lobby of the group's server, ranked on the ladder, entered rooms; no fight played).
Rollback runs in the offline simulation (`SSBU_RB_SIM=30,2`: 53 to 95 rollbacks a run, four runs in a row clean) and has
NOT been played against another player yet. In `scripts/run.py` rollback on macOS needs `SSBU_MAC_ROLLBACK=1` in the
environment (`SSBU_MAC_ROLLBACK=1 ./play_mac.sh`) until that test is done; without it the Mac plays with the game's own
netcode.

**What it took (all macOS-only; Windows and Linux see the same lines as before):**
- `tools/lifter/build.py`: the macOS branch takes `net_relay.c` and the Linux rollback source list (no `net_off.c`).
- The guards that were Linux-only take macOS too (`os_threads.c`, `hostrt.c`, `nnunwind.c`, `nncxxrt.c`,
  `rollback/model/*`); `game_state.c` is the real file on macOS; `memory_map.c` lists the modules from dyld.
- `fighter_sdk/hook_host.c`: the hook table on arm64 (it patched x86-64 code only, so the ring's safe point and the
  frame-end hook were not installed). The lifter's entry of a function is `mov x1, #0; b u_<addr>`: the BODY is
  patched (16 bytes, a jump through x16), a resume (x1 != 0) runs the original. Code pages are changed as a private
  copy (`mach_vm_protect` + `VM_PROT_COPY`: the ad-hoc signed process goes on), our code is in MAP_JIT memory.
  Side effect: every hook-based feature now works on the Mac for the first time, `unlock_all` among them.
- `fault_recovery_posix.c`: an arm64 form (a faulting load or store is stepped over; a reserved page of window 1 is
  committed and the instruction runs again, as on Windows). `nnunwind_bail_context_posix` answers 0 on macOS.
- `guest_heap.c`: the 32 GB reservation at 0x100000000000 (the kernel put it over the SDK image's place; macOS gives no
  large mapping below 0x7000000000 whatever the hint).
- `memory_map.c`: 0x1000000000 (Apple Silicon's reserved 384 GB) is not a region of the game.
- `plat_posix.c`, the write watch (mprotect + SIGBUS): real 16 KB host pages; every watched range of a shared host page
  is marked and armed; a fault inside an armed page but outside every range is resolved; list + reset is one locked
  step; one mprotect per run of pages; a summary bit per 64 pages; 512 ranges; hot pages keep their write right.
- `page_tracker_posix.c`: a window-1 piece that holds its saved value is not captured; the page check keeps regions.

**Numbers (scripted battle, one process, `SSBU_RB_SIM=30,2`):** a capture 112 ms at first -> 9.1 ms; a load 96 -> 9.0 ms;
the game's frame between two safe points 8.1 ms, a re-run frame 3.6 ms. Windows is said to be a few ms a capture: the
Mac is still slower, and a rollback of 2 frames costs about 9 + 2 x (3.6 + 9.1) = 34 ms. Where the time is now: the
compare of the listed pieces (hot pages are listed at every query) and VirtualQuery / mprotect.

**How to test rollback offline:** a copy of a save, `SSBU_UNLOCK_ALL=0` (the sequence's screens are those of a save
without it), `tests/seq_battle_play_fast.txt` with `SSBU_SKIP_MOVIES=1`, `--env SSBU_RB_SIM=30,2 --env SSBU_RB_AUDIO_OFF=1
--env SSBU_R1_LOG=<file>`; graphics.ini `fight_sound = off` for the run (sound on is a known desync risk, see
BUILDING_LINUX.md). Read in the r1 log: "RB SIM: N rollbacks", "RING capture / load", "FAULT RECOVERY", and in the game
log "HOST SIGNAL" (its report now says what the write watch knows of the fault address). `SSBU_DETERMINISTIC=1` (the
exact compare of BUILDING_LINUX.md) does not get past the title on the Mac yet: not looked into.

**Open:**
- not played online with rollback yet; not compared frame for frame with a run without rollbacks (determinism above);
- speed (above); the cut back to a catch frame in the fault recovery (x86-64 only);
- one early run ended in a wild jump on a fiber's host stack and one in a bad pointer (before the shared-host-page fix
  and the region fix; not seen in the 11 runs after them);
- the log says "UPnP is not available on Linux" on the Mac (net_upnp_posix.c's text).

## Not yet done / later

- Commit: the owner wants a branch (e.g. `fix/mac-build`) off `main`; commit only when asked, never merge without asking.
- Online play on macOS (the end goal): see the owner's Mac guide; delay-based first, rollback later (no userfaultfd).
