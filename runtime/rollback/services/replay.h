/* Replays: the .ssbr file (replay.c, scripts/run.py, tools/net/replays.py). Little-endian, packed:
 *   RplHead (512 bytes) | RplMatch (match_size bytes) | frames x 2 x RbPad (pad_size bytes each; frame f at f - 1,
 *   player 1 then 2: the FINAL pads) | nchecks x RplCheck (the settled checksum of every RPL_CHECK_EVERY-th frame).
 * A reader checks magic, version, head_size, match_size and pad_size, and refuses anything else.
 * No game content in this file. SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RPL_H
#define RPL_H
#include <stdint.h>
#include "handshake.h"

#define RPL_MAGIC "SSBR"
#define RPL_VERSION 1
#define RPL_NAME 32
#define RPL_LCTL 0x2d                                   /* net_session.c RBS_LCTL, debug_mode.c LWR_CTL + 2 */
#define RPL_CHECK_EVERY 30
#define RPL_MAX_FRAMES (60LL * 60 * 30)                 /* 30 minutes */

#pragma pack(push, 1)
typedef struct {
    char magic[4];                                      /* "SSBR" */
    uint16_t version, head_size;                        /* 1, 512 */
    uint32_t match_size, pad_size;                      /* sizeof RplMatch, sizeof RbPad */
    uint64_t seed;                                      /* the match's agreed seed (both fighters' files: the same) */
    uint32_t match_id;                                  /* from the seed, as net_session.c */
    uint64_t created;                                   /* unix seconds at the fight-off */
    uint8_t kind;                                       /* 0: a Smash match (playable); 1: a room's / Battle Arena's */
    uint8_t recorder;                                   /* the recording game's player: 0 / 1 */
    uint8_t has_result, winner;                         /* winner 0 / 1, 255 none */
    int8_t stocks[2];                                   /* stocks left at the end (has_result) */
    uint8_t rule_kind, stock;                           /* 1 = stock (stocks each) */
    uint16_t dmg10[2];                                  /* damage at the end, tenths of a percent */
    uint32_t result_flags;                              /* NET_LADDER_F_* */
    uint32_t f0, frames, nchecks;                       /* the base frame; the last frame kept (1 .. frames); checksums */
    uint64_t chara[2];                                  /* ui_chara of player 1 / 2 */
    uint8_t colour[2];
    uint8_t pad0[6];
    uint64_t stage;                                     /* the stage choice entry's first word (ui_stage id) */
    char names[2][RPL_NAME];                            /* player 1 / 2, UTF-8 */
    char build[32];                                     /* the recording game's build id */
    uint8_t reserved[320];                              /* (the fields above: 192 bytes) */
} RplHead;
typedef struct {
    RbhMatch m;                                         /* the agreed match (the handshake's) */
    uint16_t lay[2][11];                                /* both players' layouts and controls, as a spectator's MATCH */
    uint8_t ctl[2][RPL_LCTL];
    uint8_t ctl_ok, kind, pad[6];
} RplMatch;
typedef struct { uint32_t frame, check; } RplCheck;
#pragma pack(pop)
typedef char rpl_head_is_512[sizeof(RplHead) == 512 ? 1 : -1];

void rpl_note_match(const RbhMatch *m, const uint16_t lay[2][11], const uint8_t ctl[2][RPL_LCTL], int ctl_ok, int kind);
void rpl_rec_start(long long f0);
void rpl_rec_end(int agreed);
const char *rpl_dir(void);
int rpl_play_active(void);                              /* 0: no replay; 1: its fight asked for; 2: playing */
int rpl_play_start(const char *path, char *err, int n);
int rpl_play_match(RbhMatch *out, uint16_t lay[2][11], uint8_t ctl[2][RPL_LCTL], int *ctl_ok);
long long rpl_play_frames(void);
int rpl_play_pads(long long f, RbPad out[2]);
int rpl_play_check(int k, long long *f, uint32_t *ck);
void rpl_play_over(void);
int rpl_play_take_done(void);
void rpl_play_pause(int on);
void rpl_play_set_speed(int k);
void rpl_play_quit(void);
int rpl_play_paused(void);
int rpl_play_speed(void);
int rpl_play_quitting(void);
void rpl_play_desync(void);
int rpl_play_desynced(void);                     /* (2026-12-06) 1: the replay playing differs from the fight (its checksums): POSSIBLY CORRUPTED */
const char *rpl_play_file(void);                 /* (2026-12-06) the file playing (or played last) */
int rpl_play_info(char names[2][RPL_NAME], long long *frames);
void rpl_play_rewind(int frames);
int rpl_play_take_rewind(void);
void rpl_play_ring_set(int on);
int rpl_play_can_rewind(void);
int rpl_rewind_wanted(void);
void rpl_play_takeover(int player);              /* (2026-12-06) the takeover: this PC's pad plays player 0 / 1 from the next frame */
int rpl_play_take_takeover(void);                /* rollback_controller.c: asked (player + 1), 0 none */
void rpl_play_set_taken(int player, long long at);      /* (player -1: given back to the file) */
long long rpl_play_taken_at(void);
void rpl_play_back(void);                        /* (2026-12-06) back to the frame it was taken over at */
int rpl_play_take_back(void);
void rpl_play_again_at(long long at);
int rpl_play_again_pending(void);
int rpl_play_start_again(char *err, int n);
long long rpl_play_seeking(void);
int rpl_play_hidden(long long i);
int rpl_play_seek_reached(long long i);
long long rpl_play_countdown_ms(void);
void rpl_fadv_note(int entry, int actionable, int status, int shield_hit);
int rpl_fadv_events(int after, int *seq, int *att, int *adv, int *approx, int max);      /* (2026-12-06) every hit on a shield */      /* (2026-12-06) the frame advantage (fighter_host.c, every frame) */
void rpl_fadv_reset(void);
int rpl_fadv_get(int *adv, int *attacker, int *kind);           /* (2026-12-06) taken over: the 3-2-1 left (ms), 0 none */
int rpl_play_go_shown(void);
int rpl_play_take_go(void);
int rpl_play_taken(void);                        /* 0: watching; 1 / 2: taken over */
#define RPL_KEY 120                                     /* a replay keeps a state every 2 s (its rewind's points; the ring: 15 of them, 30 s) */
int rpl_file_summary(const char *path, char names[2][RPL_NAME], uint32_t *frames, uint64_t *created, int *winner, int stocks[2], uint64_t chara[2]);
#endif
