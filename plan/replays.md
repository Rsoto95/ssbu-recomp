# Replays (2026-12-05, owner)

Owner: "guardar los botones de todas las peleas y que dentro de Ranked room haya un boton de replays que te lleve a otra
pantalla en donde esten guardadas todas las peleas solo para repetir y dentro de las peleas que podas ponerlo x2 x3 x4 y
ponerle pausa y retroceso" + "todas las peleas se guardarian automaticamente las de todos".

## Shape
- **Record** (runtime/rollback/services/replay.c): every agreed rollback match of the Smash kind (ranked, hall, tournament;
  Battle Arena room matches are of another kind and are left out for now) on both fighters' games: the match as a
  spectator gets it (RbhMatch + both layouts + controls, the hall MATCH), both players' FINAL pads of every frame, the
  settled checksum of every 30th frame, the result (ladder_report.c). Written at the fight-off to
  `<SSBU_REPLAYS_DIR>/outbox/<unix>_<match id>_p<n>.ssbr` (.tmp then rename).
- **Upload / list / download** (scripts/run.py, a thread like the log upload): outbox -> POST
  https://<server>.sslip.io:8443/api/replay (gzip); the game asks for the list / a file through small request files in
  the replays folder (`want_list.txt`, `want_get.txt`), run.py answers with `list.tsv` / `<id>.ssbr`. Cross-platform,
  no HTTP in C.
- **Server** (tools/net/replays.py, served by ssbu_lobby.py): `/var/lib/ssbu-lobby/replays/<yyyymm>/<id>.ssbr.gz`,
  `replays.db` (SQLite): id, match id, seed (unique), created, names, charas, stage, winner, stocks, frames, kind,
  uploader IP. Both fighters upload: one kept. The ladder's games row (same seed) gives the authoritative names.
  Endpoints: POST /api/replay (512 KB cap, rate-limited, format checked), GET /api/replays?before=&q=&n= (TSV),
  GET /api/replay/<id>.ssbr.
- **Playback**: the Replays screen (Ranked Room button) -> file -> `match_start_now()` from the main menu -> the
  set-up's handshake returns the file's match as a hall spectator's (g_spec, g_spec_hall: the fight built as its
  fighters built it) -> the controller's spectator path fed from the file instead of the network; checksums compared
  with the file's (a mismatch: "this replay does not match this version of the game").
- **Controls**: pause (no pass), x2/x3/x4 (hidden passes as the spectator catch-up; its 2026-12-04 desync to be found
  first), rewind (the ring on in a replay, a capture every 60 frames kept deep; load the nearest older one, hidden
  passes up to the target).

## Phases
1. File format + recorder; offline two-game test (127.x lobby, tournament autopilot) writes two identical files.
2. Server endpoints + tests; run.py uploader / fetcher.
3. Playback x1 (spectator from file), checksums all equal.
4. Pause, x2-x4, rewind.
5. Replays screen + on-screen controls; guides (es + en PDF).

## Status (2026-12-05, night) - all phases written, NOT built or run yet (the owner was playing)
- 1-2 done and tested without the game: tools/net/test_replays.py (4 OK), the run.py agent against a local lobby
  (upload, refused file, list, download).
- 3-5 written, gcc / g++ syntax-checked (WSL):
  - replay.c: rpl_play_start (load + check the file, match_start_now), rpl_play_match (net_session.c rbn_handshake:
    the file's match as a hall spectator's), pads / checks for the feed, pause / speed / quit / rewind words.
  - net_session.c: the handshake branch; rpl_feed in rbn_drain (pads up to g_cur + RB_RING - 32, checks compared as a
    spectator's); no NACK; pacing 0 (60 fps); rbn_spec_wait: paused = no notice, past the file's end 1 s = given up;
    a mismatch is noted (not left); rbn_replay_seek after a rewind (input ring forgotten, pads again, checks off).
  - rollback_controller.c: the replay makes the RING (full save at its start; depth 15 via r1_ring_set_depth, a state
    every RPL_KEY = 120 frames, g_rg_need -1 so none is freed early) -> rewind up to 30 s: rbg_rpl_rewind loads the
    newest state at or before the target, hidden passes up to it, one pass shown even when paused. x2..x4: k - 1 hidden
    passes after each real one (ring and no-ring paths). Pause: the wait loop holds. Leave: player 1 walks off at x4.
    Fight-off: rpl_play_over; a replay is not a hall match (no net_hall_match_over). SSBU_REPLAY_REWIND=0: no ring.
  - snapshot_ring.c: slots made as needed up to RG_MAXSLOT; r1_ring_set_depth between fights.
  - menu.cpp + replay_screen.inc: the Ranked Room's Y (free) = Replays; the list (server, else this PC's files), A
    watch (download first), Y search, X all, B back; the bar while playing (+, L, R, Left, hold B); back to the list
    after the results.
  - plan/replays_guia.html: the guides' Paso 8 / Step 8, to paste at the release.

## To test (two games + a local lobby, offline: SSBU_ONLINE=127.0.0.1:<port>, lobby with --replays-dir <tmp>,
## SSBU_REPLAYS_URL=http://127.0.0.1:<status port>)
1. A hall match between the two games (tournament autopilot or bots: SSBU_RB_NET_BOT): both outboxes get a file, the
   lobby keeps one (`replay N kept`), the agent moves the files to <rdir>/<id>.ssbr.
2. Game 1: Ranked Room > Y > A on it: `[rbnet] replay: handshake`, the fight runs, `checksums compared N, MISMATCHES 0`
   in the spectator report, results, back to the list.
3. x2 / x4: still 0 mismatches (the 2026-12-04 catch-up desync: if it shows here, the hidden passes are the cause).
4. Left: `replay: rewound from frame A to B`; the fight goes on from there; memory of the ring (r1: RING lines).
5. Hold B: leaves at x4, results, back to the list. Pause: the picture stays, the bar says PAUSED.
