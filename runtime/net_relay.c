/* Online play: the client side of the lobby protocol, and direct player-to-player paths (see net_relay.h).
 * Adapted from SNO2207/WindowSmash (runtime/net_relay.c: lobby client, UDP hole punching, relay fallback), used with
 * the author's permission. Our own code and our own wire protocol; no UPnP and no in-game relay (yet).
 *
 * Wire protocol "SU" version 1, UDP, every field big-endian; each packet starts 'S' 'U' 1 <type>:
 *   1 JOIN     client: nonce u64, code[32], name[32], build[40], lan address u32, lan port u16, flags u8 (1: direct ok)
 *   2 WELCOME  lobby:  nonce u64, virtual address u32, cookie u64
 *   3 REJECT   lobby:  nonce u64, text[64]
 *   4 PING     client: cookie u64, time u64, direct paths u8                   (every second: also keeps NAT mappings open)
 *   5 PONG     lobby:  time u64, players u16, rooms u16
 *   6 DATA     both:   source u32, destination u32, source port u16, destination port u16, payload
 *   7 LEAVE    client: cookie u64
 *   8 LIST     client: cookie u64, seq u32                                      (nn::ldn::Scan: the lobby's rooms)
 *   9 LISTING  lobby:  seq u32, host address u32, NetworkInfo[0x480]            (up to 24, best first)
 *  10 LIST_END lobby:  seq u32, count u8
 *  11 PEERS    lobby:  version u32, count u8, count x (address u32, name[32], public ip u32, port u16, lan ip u32,
 *                      port u16, secret u64)           (the other players of this player's room that allow direct paths)
 *  12 PUNCH    player: secret u64, from u32, to u32, ack u8, nonce u64          (straight to another player)
 *  13 DIRECT   player: secret u64, then a DATA body                             (the same)
 *  14 BCAST    client: count u8, count x address u32, then a DATA body          (a broadcast; the lobby leaves out the
 *                      players listed: this player reached them directly)
 * O1 (2026-10-20, plan\phases\O1_room_browser.md): additions an older lobby or game simply ignores.
 *   JOIN may end with 'M' 'S' + a mod-set block: count u8, count x (hash u32, length u8, name[length])  (this game's mods)
 *   LIST may end with flags u8: 1 = also the rooms of OTHER builds of this lobby code; each LISTING then ends with the
 *        room host's build[40] (the game shows those rooms too; joining one is refused here, net_room_refusal)
 *  17 ROOMS     client: cookie u64, seq u32                                      (the room browser: every room of this code)
 *  18 ROOM_INFO lobby:  seq u32, host address u32, players u8, most u8, flags u8 (1 open, 2 yours, 4 mods known),
 *                       host name[32], build[40], mod-set block                  (up to 32, joinable first)
 *  19 ROOMS_END lobby:  seq u32, count u8
 * O2 (2026-10-21, plan\phases\O2_matchmaking.md): matchmaking, "Find an opponent" (F1 > Online). An older lobby ignores
 * MATCH (the game then says "older lobby"); an older game never sends it and is never matched.
 *  20 MATCH       client: cookie u64, op u8 (1 search: sent again every 2 s while searching or matched; 0 cancel), search id u32
 *  21 MATCH_STATE lobby:  search id u32, state u8 (0 idle, 1 searching, 2 matched, 3 timeout, 4 the other cancelled or left,
 *                         5 both in one room, 6 expired), role u8 (1 you host, 2 you join), flags u8 (1 the host's room is
 *                         open), the other player's address u32, its name[32], players searching u16, players u16 (both of
 *                         this build and code), seconds waited u16
 *   PONG may end with: players searching u16 (this build and code), players u16 (every build of this code)
 * Ladder (lobby 1.5, tools/net/ladder.py): JOIN may end, after the 'M' 'S' block, with 'L' 'D' + the ladder identity, and WELCOME
 * with 'L' 'D' + this player's standing (see ladder_block / ladder_welcome); RESULT / RESULT_ACK (22 / 23) carry a rollback
 * match's result (see net_ladder_result). An older lobby ignores all of it.
 * R3 net3 (lobby 1.4): MATCH op 2 = a search for a ROLLBACK match (rb_net.c: Smash versus with rollback on, no room code, no
 * Local Wireless room): paired only with another op 2 search, the one that waited longer is player 1 (role 1); the lobby
 * says TOGETHER once it relayed rollback messages both ways between the two. An older lobby ignores op 2 (= older lobby).
 * The build id is "ssbu-recomp-ldn1-<game version>" plus "+m<8 hex>" when mods are loaded (the hash of the mod set):
 * the lobby keeps parting players by build and code, so different versions or mod sets never share a room.
 * The lobby gives every player its own virtual address and relays a Local Wireless room's datagrams between that room's
 * players only. nnldn.c's own messages (port 65511) always go through the lobby: it is the judge of who is in which room.
 *
 * Configuration (environment first, then graphics.ini keys; nothing is written):
 *   SSBU_ONLINE=1 | <host:port>      online_server = <host:port>      the lobby (default 127.0.0.1:39500); 0/off = off
 *   SSBU_ONLINE_NAME                 online_name                      name in the lobby's log (default Player-xxxx)
 *   SSBU_ONLINE_CODE                 online_code                      lobby code: only players with the same code meet
 *   SSBU_ONLINE_DIRECT=0             online_direct = off              no direct paths: everything through the lobby
 *   SSBU_ONLINE_PORT=<n>             local UDP port (default: any)
 *   SSBU_ONLINE_PORT2_FIXED=<n>      online_port2 = <n>               the second port is this UDP port, FORWARDED to this PC
 *                                                                     in the router (see g_rbf_fixed; default: any port, punched)
 *   SSBU_ONLINE_LOG=0..3             log level (default 1)
 *   SSBU_ONLINE_BUILD                build id override (players of different builds never meet) */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
static void net_set_rcvtimeo(SOCKET s, DWORD ms) {
#ifdef _WIN32
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
#else
    struct timeval tv = { (time_t)(ms / 1000), (suseconds_t)((ms % 1000) * 1000) };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif
}
#include <windows.h>
#include <wincrypt.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "net_relay.h"
#include "net_stats.h"
#include "gfx_options.h"
#if defined(__APPLE__)
#include <unistd.h>                                    /* gethostuuid: the Mac's id for the ladder (ladder_machine) */
#include <uuid/uuid.h>
#endif

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "advapi32.lib")
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

enum { T_JOIN = 1, T_WELCOME, T_REJECT, T_PING, T_PONG, T_DATA, T_LEAVE, T_LIST, T_LISTING, T_LIST_END,
       T_PEERS, T_PUNCH, T_DIRECT, T_BCAST };
enum { T_ROOMS = 17, T_ROOM_INFO, T_ROOMS_END };      /* O1 room browser */
enum { T_MATCH = 20, T_MATCH_STATE };                 /* O2 matchmaking */
#define PROTO 1
#define NAME_LEN 32
#define BUILD_LEN 40
#define NI_SIZE 0x480
#define MAX_PEERS 7
#define PEER_LEN (4 + NAME_LEN + 4 + 2 + 4 + 2 + 8)
#define LOBBY_TIMEOUT_MS 10000
#define GONE_AFTER_MS 5000
#define PUNCH_FOR_MS 5000          /* hellos every 200 ms this long; no answer -> relayed (hello every 5 s in case it opens) */
#define FRESH_MS 1200              /* a direct path is used while its last answer is younger than this */
#define NET_BUILD_DEFAULT "ssbu-recomp-ldn1"
#define NET_PUBLIC_LOBBY "160.34.219.118:39500"     /* the project's public lobby (menu.cpp ONLINE_DEFAULT_LOBBY): the default without online_mode / online_server */

static uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t g64(const uint8_t *p) { return (uint64_t)g32(p) << 32 | g32(p + 4); }
static void s16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void s32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void s64(uint8_t *p, uint64_t v) { s32(p, (uint32_t)(v >> 32)); s32(p + 4, (uint32_t)v); }
static void hdr(uint8_t *p, int type) { p[0] = 'S'; p[1] = 'U'; p[2] = PROTO; p[3] = (uint8_t)type; }
static uint64_t ms_now(void) { return GetTickCount64(); }
static uint64_t rnd64(void) {
    uint64_t v = 0;
    HCRYPTPROV h;
    if (CryptAcquireContextA(&h, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) { CryptGenRandom(h, sizeof v, (BYTE *)&v); CryptReleaseContext(h, 0); }
    if (!v) v = ((uint64_t)GetTickCount64() << 32) ^ GetCurrentProcessId() ^ (uint64_t)(uintptr_t)&v;
    return v;
}

/* ---------------------------------------------------------------- configuration */
static int g_cfg = -1, g_log = 1, g_direct = 1;
extern int g_game_build;             /* hostrt.c: 0 = 13.0.4, 1 = 13.0.5 (hostrt.h GAME_13_0_*), -1 before main.elf is read */
static char g_server[256], g_name[NAME_LEN + 1], g_code[NAME_LEN + 1] = "public", g_build[BUILD_LEN + 1] = NET_BUILD_DEFAULT;
static uint16_t g_local_port;
static uint16_t g_rbf_fixed;                 /* online_port2: the second port, forwarded in the router (0 = any port; see rbf_open) */

static int ini_value(const char *key, char *out, size_t n) {     /* "key = value" in graphics.ini (read only) */
    const GfxOptions *o = gfx_options();
    FILE *f = o && o->path[0] ? fopen(o->path, "r") : NULL;
    char line[512];
    int found = 0;
    if (!f) return 0;
    while (!found && fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        size_t kl = strlen(key);
        if (_strnicmp(s, key, kl) || (s[kl] != ' ' && s[kl] != '\t' && s[kl] != '=')) continue;
        s += kl;
        while (*s == ' ' || *s == '\t') s++;
        if (*s++ != '=') continue;
        while (*s == ' ' || *s == '\t') s++;
        char *e = s + strcspn(s, ";#\r\n");
        while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *e = 0;
        snprintf(out, n, "%s", s);
        found = 1;
    }
    fclose(f);
    return found;
}
static int is_off(const char *v) { return !*v || !strcmp(v, "0") || !_stricmp(v, "off") || !_stricmp(v, "no") || !_stricmp(v, "false"); }

/* ---------------------------------------------------------------- ladder (lobby 1.5, tools/net/ladder.py): who this player is
 * graphics.ini (written once, the first time online play is on): ladder_id = 32 hex (random), ladder_key = 64 hex (random,
 * never shown); ladder_registered = 1 once a lobby said "ranked" (the key is not sent any more); ladder_invite = the code
 * the lobby's admin gave (ssbu_lobby.py --ladder-invite; SSBU_LADDER_INVITE wins). SSBU_LADDER=0: no ladder block. */
#define LD_ID 16
#define LD_KEY 32
#define LD_INVITE 40
typedef struct { uint32_t h[8]; uint8_t b[64]; uint64_t len; int n; } Sha256;
static const uint32_t k_sha256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR32(x, n) ((x) >> (n) | (x) << (32 - (n)))
static void sha256_block(Sha256 *s, const uint8_t *p) {
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + (ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, s->h, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = v[7] + (ROR32(v[4], 6) ^ ROR32(v[4], 11) ^ ROR32(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k_sha256[i] + w[i];
        uint32_t t2 = (ROR32(v[0], 2) ^ ROR32(v[0], 13) ^ ROR32(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof *v);
        v[4] += t1; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) s->h[i] += v[i];
}
static void sha256_init(Sha256 *s) {
    static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, h0, sizeof h0); s->len = 0; s->n = 0;
}
static void sha256_add(Sha256 *s, const void *data, size_t n) {
    const uint8_t *p = data;
    s->len += n;
    while (n--) { s->b[s->n++] = *p++; if (s->n == 64) { sha256_block(s, s->b); s->n = 0; } }
}
static void sha256_end(Sha256 *s, uint8_t out[32]) {
    uint64_t bits = s->len * 8;
    uint8_t one = 0x80, zero = 0, l[8];
    sha256_add(s, &one, 1);
    while (s->n != 56) sha256_add(s, &zero, 1);
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_add(s, l, 8);
    for (int i = 0; i < 8; i++) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16); out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}
static void hmac_sha256(const uint8_t *key, size_t kn, const uint8_t *msg, size_t n, uint8_t out[32]) {     /* (kn <= 64) */
    uint8_t pad[64], inner[32];
    Sha256 s;
    for (int pass = 0; pass < 2; pass++) {
        memset(pad, 0, sizeof pad); memcpy(pad, key, kn);
        for (int i = 0; i < 64; i++) pad[i] ^= pass ? 0x5c : 0x36;
        sha256_init(&s); sha256_add(&s, pad, 64);
        if (pass) sha256_add(&s, inner, 32); else sha256_add(&s, msg, n);
        sha256_end(&s, pass ? out : inner);
    }
}
static int g_ld_on;                                     /* the 'L''D' block goes with JOIN */
static uint8_t g_ld_id[LD_ID], g_ld_key[LD_KEY];
static volatile LONG g_ld_registered;
static char g_ld_invite[LD_INVITE + 1];
static SRWLOCK g_ld_lock = SRWLOCK_INIT;
static NetLadder g_ld;                                  /* (g_ld_lock) what the lobby said: WELCOME, RESULT_ACK */
static int hex_bytes(const char *t, uint8_t *out, int n) {
    if ((int)strlen(t) != 2 * n) return 0;
    for (int i = 0; i < n; i++) { unsigned v; if (!isxdigit((unsigned char)t[2 * i]) || !isxdigit((unsigned char)t[2 * i + 1]) || sscanf(t + 2 * i, "%2x", &v) != 1) return 0; out[i] = (uint8_t)v; }
    return 1;
}
static void hex_text(const uint8_t *b, int n, char *out) { for (int i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]); }
/* (2026-11-09) this copy's own random id (graphics.ini ladder_id, made once per copy by ladder_config): the Online menu's
 * player id mixes it in (online_menu.inc om_nsa_id). Two PCs of one owner, both with the Windows user "Rober", were one
 * player to the arena server: the second could not join the arena the first made. 0 = none yet. */
uint64_t net_copy_id(void) {
    char v[160];
    uint8_t id[LD_ID];
    uint64_t r = 0;
    if (ini_value("ladder_id", v, sizeof v) && hex_bytes(v, id, LD_ID)) memcpy(&r, id, sizeof r);
    return r;
}
/* (2026-12-04) the account code: id[16] + key[32] + the first 2 bytes of their SHA-256 (a typo check), "SSBU" + Crockford
 * base32 in groups of 8 (80 characters). F1 > Online shows it to log in on the lobby's web pages (/live, /tournaments: the
 * browser signs the lobby's nonce with it; ssbu_lobby.py web_login). Whoever has it is this account: never sent anywhere. */
#define ACC_BYTES (LD_ID + LD_KEY + 2)
int net_account_code(char *out, int n) {
    static const char b32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    if (n > 0) out[0] = 0;
    if (!g_ld_on || n < 96) return 0;
    uint8_t b[ACC_BYTES], h[32];
    Sha256 s;
    memcpy(b, g_ld_id, LD_ID); memcpy(b + LD_ID, g_ld_key, LD_KEY);
    sha256_init(&s); sha256_add(&s, b, LD_ID + LD_KEY); sha256_end(&s, h);
    b[LD_ID + LD_KEY] = h[0]; b[LD_ID + LD_KEY + 1] = h[1];
    int o = snprintf(out, (size_t)n, "SSBU"), bits = 0, k = 0;
    uint32_t acc = 0;
    for (int i = 0; i < ACC_BYTES; i++) {
        acc = (acc << 8) | b[i]; bits += 8;
        while (bits >= 5) { if (k++ % 8 == 0) out[o++] = '-'; out[o++] = b32[(acc >> (bits - 5)) & 31]; bits -= 5; }
    }
    out[o] = 0;                                         /* (400 bits: 80 characters, nothing left over) */
    return 1;
}
static int ladder_new_identity(void) {                  /* a new random id and key, written to graphics.ini; 1 = written */
    char t[2 * LD_KEY + 1];
    for (int i = 0; i < LD_ID; i += 8) { uint64_t r = rnd64(); memcpy(g_ld_id + i, &r, 8); }
    for (int i = 0; i < LD_KEY; i += 8) { uint64_t r = rnd64(); memcpy(g_ld_key + i, &r, 8); }
    hex_text(g_ld_id, LD_ID, t);
    int ok = gfx_ini_set("ladder_id", t);
    hex_text(g_ld_key, LD_KEY, t);
    ok &= gfx_ini_set("ladder_key", t);
    gfx_ini_set("ladder_registered", "0");
    InterlockedExchange(&g_ld_registered, 0);
    return ok;
}
/* (2026-11-09) this PC's id for the lobby: the first 16 bytes of SHA-256 of the Windows install's MachineGuid. The lobby
 * keeps the PC an identity was first used on; the same identity from another PC (a game folder copied over, graphics.ini
 * with it) is told so (WELCOME status 3) and makes a new one. 0 = none (not Windows, or not readable): no check. */
static uint8_t g_ld_machine[16];
static int g_ld_have_machine = -1;
static int ladder_machine(void) {
    if (g_ld_have_machine >= 0) return g_ld_have_machine;
    g_ld_have_machine = 0;
    {   /* (tests) two games on one PC: each its own "PC" for the ladder, so each is its own account */
        const char *tm = getenv("SSBU_LADDER_MACHINE"), *lob = getenv("SSBU_ONLINE");
        if (tm && *tm && lob && !strncmp(lob, "127.", 4)) {     /* (only against a lobby on this PC: never a second account on the real one) */
            Sha256 s;
            uint8_t h[32];
            sha256_init(&s); sha256_add(&s, (const uint8_t *)"ssbu-machine:", 13); sha256_add(&s, (const uint8_t *)tm, strlen(tm)); sha256_end(&s, h);
            memcpy(g_ld_machine, h, sizeof g_ld_machine);
            return g_ld_have_machine = 1;
        }
    }
#ifdef _WIN32
    char guid[64] = "";
    DWORD gl = sizeof guid;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", "MachineGuid", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                     NULL, guid, &gl) == ERROR_SUCCESS && guid[0]) {
        Sha256 s;
        uint8_t h[32];
        sha256_init(&s); sha256_add(&s, (const uint8_t *)"ssbu-machine:", 13); sha256_add(&s, (const uint8_t *)guid, strlen(guid)); sha256_end(&s, h);
        memcpy(g_ld_machine, h, sizeof g_ld_machine);
        g_ld_have_machine = 1;
    }
#elif defined(__linux__) || defined(__APPLE__)
    /* (2026-12-01) the account is the PC (ladder.py): Linux's machine id (systemd / D-Bus), the Mac's host UUID */
    char guid[80] = "";
#if defined(__APPLE__)
    { uuid_t u; struct timespec w = {1, 0};
      if (gethostuuid(u, &w) == 0) for (int i = 0; i < 16; i++) snprintf(guid + 2 * i, 3, "%02x", u[i]); }
#else
    {   static const char *const files[] = {"/etc/machine-id", "/var/lib/dbus/machine-id"};
        for (int i = 0; i < 2 && !guid[0]; i++) {
            FILE *f = fopen(files[i], "r");
            if (!f) continue;
            if (!fgets(guid, sizeof guid, f)) guid[0] = 0;
            fclose(f);
            guid[strcspn(guid, "\r\n")] = 0;
        }
    }
#endif
    if (guid[0]) {
        Sha256 s;
        uint8_t h[32];
        sha256_init(&s); sha256_add(&s, (const uint8_t *)"ssbu-machine:", 13); sha256_add(&s, (const uint8_t *)guid, strlen(guid)); sha256_end(&s, h);
        memcpy(g_ld_machine, h, sizeof g_ld_machine);
        g_ld_have_machine = 1;
    }
#endif
    return g_ld_have_machine;
}
static void ladder_config(void) {
    char v[160];
    const char *e = getenv("SSBU_LADDER");
    g_ld.state = NET_LADDER_OFF; g_ld.last_outcome = -1;
    if (e && is_off(e)) return;
    if (!(ini_value("ladder_id", v, sizeof v) && hex_bytes(v, g_ld_id, LD_ID)) || !(ini_value("ladder_key", v, sizeof v) && hex_bytes(v, g_ld_key, LD_KEY))) {
        if (!ladder_new_identity()) { printf("[online] ladder: graphics.ini cannot be written: no ladder identity\n"); fflush(stdout); return; }
        printf("[online] ladder: a new ladder identity was made (graphics.ini ladder_id / ladder_key; keep them to keep your rating)\n");
    }
    g_ld_registered = ini_value("ladder_registered", v, sizeof v) && !is_off(v);
    if ((e = getenv("SSBU_LADDER_INVITE")) && *e) snprintf(g_ld_invite, sizeof g_ld_invite, "%s", e);
    else if (ini_value("ladder_invite", v, sizeof v)) snprintf(g_ld_invite, sizeof g_ld_invite, "%s", v);
    g_ld_on = 1;
    g_ld.state = NET_LADDER_UNKNOWN;
}
/* JOIN's 'L''D' block (after the 'M''S' block): version 1, id[16], HMAC-SHA256(key, nonce as sent)[32], flags u8 (1: the
 * sign-up follows: key[32], invitation length u8, invitation), then (2026-11-09) 'M''C' + this PC's id[16] (ladder_machine;
 * an older lobby ignores it) */
static int ladder_block(uint8_t *p, const uint8_t *nonce) {
    if (!g_ld_on) return 0;
    int n = 0, il = (int)strlen(g_ld_invite);
    p[n++] = 'L'; p[n++] = 'D'; p[n++] = 1;
    memcpy(p + n, g_ld_id, LD_ID); n += LD_ID;
    hmac_sha256(g_ld_key, LD_KEY, nonce, 8, p + n); n += 32;
    if (g_ld_registered) p[n++] = 0;
    else {
        p[n++] = 1;
        memcpy(p + n, g_ld_key, LD_KEY); n += LD_KEY;
        p[n++] = (uint8_t)il;
        memcpy(p + n, g_ld_invite, (size_t)il); n += il;
    }
    if (ladder_machine()) { p[n++] = 'M'; p[n++] = 'C'; memcpy(p + n, g_ld_machine, sizeof g_ld_machine); n += (int)sizeof g_ld_machine; }
    return n;
}
static void ladder_numbers(const uint8_t *p) {          /* rating, RD, wins, losses, place (u16 each); g_ld_lock held */
    g_ld.rating = g16(p); g_ld.rd = g16(p + 2); g_ld.wins = g16(p + 4); g_ld.losses = g16(p + 6); g_ld.place = g16(p + 8);
}
/* (2026-12-01) the 'R''K' block (tools/net/ssbu_lobby.py rank_block): rank u8, the rating's rank u8, counted games this
 * season u8, games the placement needs u8, distinct opponents beaten u8, distinct wins the next locked rank needs u8.
 * Returns the bytes read (0: not there, an older lobby). g_ld_lock held. */
static int ladder_rank(const uint8_t *p, int n) {
    if (n < 8 || p[0] != 'R' || p[1] != 'K') return 0;
    g_ld.rank = p[2]; g_ld.rating_rank = p[3]; g_ld.placed = p[4]; g_ld.placement = p[5]; g_ld.beaten = p[6]; g_ld.beaten_need = p[7];
    return 8;
}
static void ladder_welcome(const uint8_t *p, int n) {   /* WELCOME's 'L''D' tail: status u8, numbers, text[32] */
    if (!g_ld_on || n < 3 + 10 + NAME_LEN || p[0] != 'L' || p[1] != 'D') return;
    int st = p[2];
    char text[NAME_LEN + 1];
    for (int k = 0; k < NAME_LEN; k++) text[k] = p[13 + k] && p[13 + k] < 0x20 ? '?' : (char)p[13 + k];
    text[NAME_LEN] = 0;
    AcquireSRWLockExclusive(&g_ld_lock);
    int was = g_ld.state;
    g_ld.state = st == 1 ? NET_LADDER_RANKED : NET_LADDER_UNRANKED;
    ladder_numbers(p + 3);
    memcpy(g_ld.text, text, sizeof g_ld.text);
    if (!ladder_rank(p + 13 + NAME_LEN, n - 13 - NAME_LEN)) g_ld.rank = 0;      /* (2026-12-01) this player's rank */
    int rank = g_ld.rank, placed = g_ld.placed;
    ReleaseSRWLockExclusive(&g_ld_lock);
    if (st == 1 && n >= 13 + NAME_LEN + 8) { static int said = -1; if (said != rank) { said = rank; printf("[online] ladder: rank %d (%d counted games this season)\n", rank, placed); fflush(stdout); } }
    if (st == 1 && !g_ld_registered) { InterlockedExchange(&g_ld_registered, 1); gfx_ini_set("ladder_registered", "1"); if (g_ld_invite[0]) gfx_ini_set("ladder_invite", ""); g_ld_invite[0] = 0; }
    if (st == 2 && g_ld_registered) { InterlockedExchange(&g_ld_registered, 0); gfx_ini_set("ladder_registered", "0"); }   /* (a new ladder: sign up again) */
    if (st == 3) {                                      /* (2026-11-09) this identity is another PC's (a copied game folder): a new one */
        int ok = ladder_new_identity();
        /* the name came with the folder too: a random one, as a game with no name gets (F1 > Experimental > Your name
         * changes it); SSBU_ONLINE_NAME, a choice of this run, is kept */
        char nm[NAME_LEN + 1], v[160];
        snprintf(nm, sizeof nm, "Player-%04x", (unsigned)(rnd64() & 0xffff));
        gfx_ini_set("player_name", nm);
        if (ini_value("online_name", v, sizeof v) && *v) gfx_ini_set("online_name", nm);
        const char *e = getenv("SSBU_ONLINE_NAME");
        if (!(e && *e)) snprintf(g_name, sizeof g_name, "%s", nm);
        { void nnfs_set_nickname(const char *utf8); nnfs_set_nickname(nm); }
        printf("[online] ladder: this identity belongs to another PC (the game folder was copied): %s; the name is now %s\n",
               ok ? "a new one was made for this PC" : "graphics.ini cannot be written, none made", nm);
        fflush(stdout);
    }
    if (was != g_ld.state || st == 2) { printf("[online] ladder: %s%s%s\n", st == 1 ? "ranked as " : "not ranked: ", text, st == 1 ? "" : st == 2 ? " (signing up)" : ""); fflush(stdout); }
}

/* ---------------------------------------------------------------- O1: the mod set this game loads
 * What the runtime loads (read, never changed; only while online play is on):
 *   - the characters folder (SSBU_CHARACTERS; or <exe>\..\characters with SSBU_LOOSE_FILES=1, loose_files.c): every
 *     sub-folder is one mod, a new fighter (fighter.json: its display_name, else name) or a plain file mod (folder name)
 *   - SSBU_MODS (fighter_sdk\hook_host.c): every *.dll of that folder is one mod (file name). Left out when it is the
 *     registry's own staging folder registry_bin (newmodule_host.c sets it with SSBU_CHARACTERS: the fighters' DLLs).
 * Each mod's hash: the sum, over its files, of FNV-1a 64 of (relative path in lower case, size): the same copy of a mod
 * gives the same hash on every PC whatever the order Windows lists the files in (dates are left out: a copy changes
 * them). The set's hash (FNV-1a over the sorted names and hashes) goes into the build id as "+m<8 hex>". */
#define MODS_MAX 32
#define MOD_NAME 31
typedef struct { char name[MOD_NAME + 1]; uint32_t hash; } ModEntry;
static ModEntry g_mods[MODS_MAX];
static int g_nmods;
static uint32_t g_mods_hash;
static uint8_t g_mods_wire[1 + MODS_MAX * (5 + MOD_NAME)];
static int g_mods_wire_len = 1;                        /* (count 0) */
static char g_mods_text[512] = "none";
#define FNV0 0xcbf29ce484222325ull
static uint64_t fnv64(uint64_t h, const void *p, size_t n) { const uint8_t *b = (const uint8_t *)p; while (n--) { h ^= *b++; h *= 0x100000001b3ull; } return h; }
static uint64_t tree_hash(const char *dir, const char *rel, int depth, int *files) {
    char pat[MAX_PATH * 2];
    WIN32_FIND_DATAA fd;
    uint64_t sum = 0;
    snprintf(pat, sizeof pat, "%s\\*", dir);
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.cFileName[0] == '.') continue;
        char sub[MAX_PATH * 2], r[MAX_PATH * 2];
        snprintf(sub, sizeof sub, "%s\\%s", dir, fd.cFileName);
        snprintf(r, sizeof r, "%s%s%s", rel, *rel ? "/" : "", fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 16) sum += tree_hash(sub, r, depth + 1, files); continue; }
        for (char *s = r; *s; s++) *s = (char)tolower((unsigned char)*s);
        uint64_t size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow, x = fnv64(FNV0, r, strlen(r));
        sum += fnv64(x, &size, sizeof size);
        (*files)++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return sum;
}
static int json_str(const char *js, const char *key, char *out, size_t n) {     /* "key": "value" (flat manifest) */
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ':') p++;
    if (*p++ != '"') return 0;
    size_t k = 0;
    while (*p && *p != '"' && k + 1 < n) out[k++] = *p++;
    out[k] = 0;
    return k > 0;
}
static void mod_add(const char *name, uint64_t h64) {
    if (g_nmods >= MODS_MAX) return;
    ModEntry *m = &g_mods[g_nmods++];
    size_t k = 0;
    for (const char *s = name; *s && k < MOD_NAME; s++) m->name[k++] = (unsigned char)*s >= 0x20 && *s != ',' ? *s : ' ';
    m->name[k] = 0;
    m->hash = (uint32_t)(h64 ^ h64 >> 32);
}
static int mod_cmp(const void *a, const void *b) { return _stricmp(((const ModEntry *)a)->name, ((const ModEntry *)b)->name); }
static void mods_scan(void) {
    char root[MAX_PATH * 2] = "";
    const char *ch = getenv("SSBU_CHARACTERS"), *lf = getenv("SSBU_LOOSE_FILES"), *md = getenv("SSBU_MODS");
    if (ch && ch[0] && !(lf && lf[0] == '0')) snprintf(root, sizeof root, "%s", ch);
    else if (lf && lf[0] == '1') {
        DWORD n = GetModuleFileNameA(NULL, root, MAX_PATH);
        while (n && root[n - 1] != '\\' && root[n - 1] != '/') n--;
        snprintf(root + n, sizeof root - n, "..\\characters");
    }
    WIN32_FIND_DATAA fd;
    char pat[MAX_PATH * 2];
    if (root[0]) {
        snprintf(pat, sizeof pat, "%s\\*", root);
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.cFileName[0] == '.' || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                char sub[MAX_PATH * 2], mf[MAX_PATH * 2], js[4096] = "", name[64];
                int files = 0;
                snprintf(sub, sizeof sub, "%s\\%s", root, fd.cFileName);
                snprintf(mf, sizeof mf, "%s\\fighter.json", sub);
                FILE *f = fopen(mf, "rb");
                if (f) { size_t n = fread(js, 1, sizeof js - 1, f); fclose(f); js[n] = 0; }
                if (!json_str(js, "display_name", name, sizeof name) && !json_str(js, "name", name, sizeof name)) snprintf(name, sizeof name, "%s", fd.cFileName);
                uint64_t h64 = tree_hash(sub, "", 0, &files);
                if (files) mod_add(name, h64);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
    if (md && md[0] && strcmp(md, "0") && !(ch && ch[0] && !_stricmp(md, "registry_bin"))) {
        snprintf(pat, sizeof pat, "%s\\*.dll", md);
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char name[MAX_PATH], low[MAX_PATH];
                snprintf(name, sizeof name, "%s", fd.cFileName);
                char *dot = strrchr(name, '.'); if (dot) *dot = 0;
                snprintf(low, sizeof low, "%s", fd.cFileName);
                for (char *s = low; *s; s++) *s = (char)tolower((unsigned char)*s);
                uint64_t size = (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
                mod_add(name, fnv64(fnv64(FNV0, low, strlen(low)), &size, sizeof size));
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
    qsort(g_mods, (size_t)g_nmods, sizeof g_mods[0], mod_cmp);
    uint64_t set = FNV0;
    uint8_t *w = g_mods_wire;
    *w++ = (uint8_t)g_nmods;
    g_mods_text[0] = 0;
    for (int i = 0; i < g_nmods; i++) {
        size_t l = strlen(g_mods[i].name);
        char hx[16];
        set = fnv64(set, g_mods[i].name, l + 1);
        set = fnv64(set, &g_mods[i].hash, 4);
        s32(w, g_mods[i].hash); w[4] = (uint8_t)l; memcpy(w + 5, g_mods[i].name, l); w += 5 + l;
        snprintf(hx, sizeof hx, " (%08x)", g_mods[i].hash);
        size_t t = strlen(g_mods_text);
        snprintf(g_mods_text + t, sizeof g_mods_text - t, "%s%s%s", i ? ", " : "", g_mods[i].name, hx);
    }
    g_mods_wire_len = (int)(w - g_mods_wire);
    g_mods_hash = g_nmods ? (uint32_t)(set ^ set >> 32) : 0;
    if (!g_nmods) snprintf(g_mods_text, sizeof g_mods_text, "none");
}

/* Modes (net_relay.h): LOBBY = our lobby server; LAN = no server: one game of the local network runs the lobby inside
 * itself and announces it with a beacon (multicast 239.255.13.13 + broadcast, UDP port 39501), the others find it;
 * HOST = no server, over the internet: this game runs the lobby inside itself and shows a room code (its public
 * address, learnt by STUN and/or a UPnP port mapping); JOIN = no server: the lobby is the host's game named by the code.
 *   SSBU_ONLINE = 0|off  1|on|auto  lan  host[:<port>]  join:<code or ip:port>  <host:port> (= lobby)
 *   graphics.ini: online_mode = off|auto|lobby|lan|host|join, online_server, online_join, online_peer, online_upnp,
 *   online_stun, online_port. auto: online_server given -> LOBBY (no answer for 5 s -> LAN), otherwise LAN. */
static int g_mode, g_auto, g_upnp = 1, g_list_other = 1;     /* g_list_other: online_list_other (O1) */
static uint16_t g_host_port;                    /* HOST mode: the in-game lobby's UDP port (default 39500) */
static char g_join[64], g_peer[256], g_stun[128] = "stun.l.google.com:19302";
#define NET_RELAY_DEFAULT "207.246.69.246:39600"        /* (2026-11-27) the project's relay (T_RLY_PING); (2026-12-01) Vultr Miami, ssbu_relay_v2.py; online_relay = host:port / off */
static char g_relay_name[128] = NET_RELAY_DEFAULT;

static void configure(void) {
    if (g_cfg >= 0) return;
    char v[256] = "", mode[64] = "";
    const char *e = getenv("SSBU_ONLINE");
    g_cfg = 0;
    if (e) {
        if (is_off(e)) return;
        snprintf(mode, sizeof mode, "%s", e);
    } else if (ini_value("online_mode", v, sizeof v)) {
        if (is_off(v)) return;
        snprintf(mode, sizeof mode, "%s", v);
    } else {                                        /* no online_mode: ON through a lobby, the file's or the public one (2026-10-20) */
        if (ini_value("online_server", v, sizeof v)) { if (is_off(v)) return; }
        else {
            /* scripted test runs (key script, debug match, deterministic mode) stay offline unless they ask */
            if (getenv("SSBU_SEQ") || getenv("SSBU_DEBUG_MATCH") || getenv("SSBU_DETERMINISTIC") || getenv("SSBU_SDK_SELFTEST") ||
                getenv("SSBU_PAD_SELFTEST") || getenv("SSBU_CXXRT_SELFTEST")) return;     /* (self-tests: their socket checks hung on the lobby) */
            snprintf(g_server, sizeof g_server, "%s", NET_PUBLIC_LOBBY);
        }
        snprintf(mode, sizeof mode, "lobby");
    }
    if (!_stricmp(mode, "1") || !_stricmp(mode, "on") || !_stricmp(mode, "auto")) g_auto = 1;
    else if (!_stricmp(mode, "lan")) g_mode = NET_MODE_LAN;
    else if (!_strnicmp(mode, "host", 4)) { g_mode = NET_MODE_HOST; if (mode[4] == ':') g_host_port = (uint16_t)atoi(mode + 5); }
    else if (!_strnicmp(mode, "join", 4)) { g_mode = NET_MODE_JOIN; if (mode[4] == ':') snprintf(g_join, sizeof g_join, "%s", mode + 5); }
    else if (!_stricmp(mode, "lobby")) g_mode = NET_MODE_LOBBY;
    else { g_mode = NET_MODE_LOBBY; snprintf(g_server, sizeof g_server, "%s", mode); }
    if (!g_server[0]) {
        if ((e = getenv("SSBU_ONLINE_SERVER")) && *e) snprintf(g_server, sizeof g_server, "%s", e);
        else if (ini_value("online_server", v, sizeof v) && !is_off(v)) snprintf(g_server, sizeof g_server, "%s", v);
    }
    if (g_auto) g_mode = g_server[0] ? NET_MODE_LOBBY : NET_MODE_LAN;
    if (g_mode == NET_MODE_LOBBY && !g_server[0]) snprintf(g_server, sizeof g_server, "127.0.0.1:%d", VNET_DEFAULT_PORT);
    if (!g_join[0]) { if ((e = getenv("SSBU_ONLINE_JOIN")) && *e) snprintf(g_join, sizeof g_join, "%s", e); else ini_value("online_join", g_join, sizeof g_join); }
    if ((e = getenv("SSBU_ONLINE_PEER")) && *e) snprintf(g_peer, sizeof g_peer, "%s", e); else ini_value("online_peer", g_peer, sizeof g_peer);
    if ((e = getenv("SSBU_ONLINE_UPNP"))) g_upnp = !is_off(e); else if (ini_value("online_upnp", v, sizeof v)) g_upnp = !is_off(v);
    if ((e = getenv("SSBU_ONLINE_STUN"))) snprintf(g_stun, sizeof g_stun, "%s", is_off(e) ? "" : e);
    else if (ini_value("online_stun", v, sizeof v)) snprintf(g_stun, sizeof g_stun, "%s", is_off(v) ? "" : v);
    if ((e = getenv("SSBU_ONLINE_RELAY"))) snprintf(g_relay_name, sizeof g_relay_name, "%s", is_off(e) ? "" : e);         /* (2026-11-27) see T_RLY_PING */
    else if (ini_value("online_relay", v, sizeof v)) snprintf(g_relay_name, sizeof g_relay_name, "%s", is_off(v) ? "" : v);
    if (!g_host_port && ini_value("online_port", v, sizeof v) && atoi(v) > 0 && atoi(v) < 65536) g_host_port = (uint16_t)atoi(v);
    if (!g_host_port) g_host_port = VNET_DEFAULT_PORT;
    if (g_mode == NET_MODE_JOIN && !g_join[0]) { printf("[online] join mode without a room code (SSBU_ONLINE=join:<code> or online_join): online play off\n"); fflush(stdout); return; }
    if ((e = getenv("SSBU_ONLINE_NAME")) && *e) snprintf(g_name, sizeof g_name, "%s", e);
    else if (ini_value("online_name", v, sizeof v) && *v) snprintf(g_name, sizeof g_name, "%s", v);
    else if (ini_value("player_name", v, sizeof v) && *v) snprintf(g_name, sizeof g_name, "%s", v);    /* F1 > Experimental > Your name */
    else snprintf(g_name, sizeof g_name, "Player-%04x", (unsigned)(rnd64() & 0xffff));
    if ((e = getenv("SSBU_ONLINE_CODE")) && *e) snprintf(g_code, sizeof g_code, "%s", e);
    else if (ini_value("online_code", v, sizeof v) && *v) snprintf(g_code, sizeof g_code, "%s", v);
    if ((e = getenv("SSBU_ONLINE_DIRECT"))) g_direct = !is_off(e);
    else if (ini_value("online_direct", v, sizeof v)) g_direct = !is_off(v);
    if ((e = getenv("SSBU_ONLINE_PORT")) && atoi(e) > 0 && atoi(e) < 65536) g_local_port = (uint16_t)atoi(e);
    if ((e = getenv("SSBU_ONLINE_PORT2_FIXED")) && atoi(e) > 0 && atoi(e) < 65536) g_rbf_fixed = (uint16_t)atoi(e);
    else if (ini_value("online_port2", v, sizeof v) && atoi(v) > 0 && atoi(v) < 65536) g_rbf_fixed = (uint16_t)atoi(v);
    if (g_rbf_fixed && g_rbf_fixed == g_local_port) { printf("[online] online_port2 = %u is the game's own port: ignored (forward another one)\n", g_rbf_fixed); fflush(stdout); g_rbf_fixed = 0; }
    if ((e = getenv("SSBU_ONLINE_LOG"))) g_log = atoi(e);
    mods_scan();                       /* O1: the mods this game loads (their names and hashes go to the lobby) */
    if ((e = getenv("SSBU_ONLINE_BUILD")) && *e) snprintf(g_build, sizeof g_build, "%s", e);
    else {
        size_t l = strlen(g_build);
        if (g_game_build >= 0)         /* players of 13.0.4 and 13.0.5 never share a room: the lobby and the LAN lobby part rooms by build */
            snprintf(g_build + l, sizeof g_build - l, "-%s", g_game_build == 1 ? "13.0.5" : "13.0.4");
        l = strlen(g_build);
        if (g_nmods) snprintf(g_build + l, sizeof g_build - l, "+m%08x", g_mods_hash);      /* nor do different mod sets */
    }
    if ((e = getenv("SSBU_ONLINE_LIST_OTHER"))) g_list_other = !is_off(e);
    else if (ini_value("online_list_other", v, sizeof v)) g_list_other = !is_off(v);
    ladder_config();
    g_cfg = 1;
    static const char *mode_names[] = {"lobby", "lan (no server)", "host (no server)", "join (no server)"};
    printf("[online] on: mode %s%s, lobby %s, code %s, name %s, direct paths %s, build %s\n", mode_names[g_mode], g_auto ? " (auto)" : "",
           g_mode == NET_MODE_LOBBY ? g_server : g_mode == NET_MODE_JOIN ? g_join : "inside this game", g_code, g_name, g_direct ? "allowed" : "off", g_build);
    printf("[online] mods: %s; rooms of other builds %s\n", g_mods_text, g_list_other ? "shown in the game's list (joining them is refused, with the reason)" : "only in F1 > Online");
    fflush(stdout);
}
int net_online(void) { configure(); return g_cfg; }
int net_log_level(void) { configure(); return g_cfg ? g_log : 0; }

static void say(const char *fmt, ...) {
    char buf[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof buf, fmt, a);
    va_end(a);
    printf("[online] %s\n", buf);
    fflush(stdout);
}

/* ---------------------------------------------------------------- state */
static SOCKET g_sock = INVALID_SOCKET;
static struct sockaddr_in g_lobby;
static volatile LONG g_joined, g_players, g_rooms, g_ping = -1, g_searching = -1, g_code_players = -1;
static volatile uint32_t g_ip;
static uint64_t g_nonce, g_cookie, g_last_pong, g_unjoined_since;
static uint32_t g_lan_ip;
static uint16_t g_lan_port;
static int g_loopback;
static char g_reject[80];
static volatile LONG64 g_out_relay, g_out_direct, g_in_relay, g_in_direct;

enum { PS_PUNCHING, PS_DIRECT, PS_RELAYED };
typedef struct {
    struct sockaddr_in at;
    uint64_t hello, hello_at, prev, prev_at;          /* our last two hellos there */
} Cand;
typedef struct {
    uint32_t ip;
    char name[NAME_LEN + 1];
    uint64_t secret, since, last_ack, next_hello, acks_window;
    int state, via, ncand, acks, rtt, nlobby;         /* nlobby: the candidates the lobby gave (1-2); ncand 3 = cand[2] learnt */
    Cand cand[3];                                     /* through its router (as the lobby sees it), then on its own LAN, then as its punches came (learn_cand) */
} Peer;
static SRWLOCK g_peers_lock = SRWLOCK_INIT;
static Peer g_peers[MAX_PEERS];
static int g_npeers;
static uint32_t g_peers_version;

static int same_at(const struct sockaddr_in *a, const struct sockaddr_in *b) { return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port; }
static const char *at_text(const struct sockaddr_in *a, char *buf) {          /* buf: 24 bytes */
    char ip[16];
    inet_ntop(AF_INET, (void *)&a->sin_addr, ip, sizeof ip);
    snprintf(buf, 24, "%s:%u", ip, ntohs(a->sin_port));
    return buf;
}
static int fresh(const Peer *q, uint64_t t) { return q->state == PS_DIRECT && t - q->last_ack < FRESH_MS; }

uint32_t net_my_ip(void) { return g_joined ? g_ip : 0; }
int net_lobby_gone(void) { return g_cfg > 0 && !g_joined && ms_now() - g_unjoined_since > GONE_AFTER_MS; }

static void tx_now(const void *p, int n, const struct sockaddr_in *to) { sendto(g_sock, (const char *)p, n, 0, (const struct sockaddr *)to, sizeof *to); }

/* TEST SWITCH SSBU_NET_SIM=<ms>[,<loss %>[,<jitter ms>]] (R3, default off): every datagram this game sends is held <ms>
 * (+ 0..<jitter> ms, order kept) and <loss> % of them are dropped, so two games on one PC see a long-distance link:
 * both with SSBU_NET_SIM=75 = 150 ms round trip between them. Only this game's client socket (not the in-game lobby). */
typedef struct SimPkt { struct SimPkt *next; double due; int n; struct sockaddr_in to; uint8_t b[]; } SimPkt;
static int g_sim = -1; static double g_sim_ms, g_sim_loss, g_sim_jit, g_sim_last_due; static uint32_t g_sim_rng = 0x2545F491u;
static SimPkt *g_sim_head, *g_sim_tail; static SRWLOCK g_sim_lock = SRWLOCK_INIT; static CONDITION_VARIABLE g_sim_cv = CONDITION_VARIABLE_INIT;
static volatile LONG64 g_sim_sent, g_sim_dropped;
static double sim_now(void) { static LARGE_INTEGER f; LARGE_INTEGER t; if (!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }
static DWORD WINAPI sim_thread(LPVOID u) {
    (void)u;
    HANDLE tm = CreateWaitableTimerExW(NULL, NULL, 0x2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!tm) tm = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
    for (;;) {
        AcquireSRWLockExclusive(&g_sim_lock);
        while (!g_sim_head) SleepConditionVariableSRW(&g_sim_cv, &g_sim_lock, INFINITE, 0);
        SimPkt *q = g_sim_head; double due = q->due, now = sim_now();
        if (now >= due) { g_sim_head = q->next; if (!g_sim_head) g_sim_tail = NULL; }
        ReleaseSRWLockExclusive(&g_sim_lock);
        if (now < due) {
            double left = due - now;
            if (left > 1.2 && tm) { LARGE_INTEGER d; d.QuadPart = -(LONGLONG)((left - 0.8) * 10000.0); SetWaitableTimer(tm, &d, 0, NULL, NULL, FALSE); WaitForSingleObject(tm, 1000); }
            else Sleep(0);
            continue;
        }
        tx_now(q->b, q->n, &q->to); InterlockedIncrement64(&g_sim_sent);
        free(q);
    }
    return 0;
}
static void sim_init(void) {                           /* (net_start, before the client thread) */
    const char *e = getenv("SSBU_NET_SIM");
    g_sim = 0;
    if (e && *e && atof(e) > 0) {
        g_sim = 1; sscanf(e, "%lf,%lf,%lf", &g_sim_ms, &g_sim_loss, &g_sim_jit);
        HANDLE th = CreateThread(NULL, 0, sim_thread, NULL, 0, NULL); if (th) CloseHandle(th); else g_sim = 0;
        printf("[online] TEST: link simulation on: +%.1f ms per datagram sent (+0..%.1f jitter), %.1f %% lost\n", g_sim_ms, g_sim_jit, g_sim_loss); fflush(stdout);
    }
}
static void tx(const void *p, int n, const struct sockaddr_in *to) {
    if (g_sim <= 0) { tx_now(p, n, to); return; }
    g_sim_rng ^= g_sim_rng << 13; g_sim_rng ^= g_sim_rng >> 17; g_sim_rng ^= g_sim_rng << 5;
    if (g_sim_loss > 0 && (g_sim_rng % 100000) < (uint32_t)(g_sim_loss * 1000)) { InterlockedIncrement64(&g_sim_dropped); return; }
    SimPkt *q = malloc(sizeof *q + (size_t)n);
    if (!q) return;
    q->next = NULL; q->n = n; q->to = *to; memcpy(q->b, p, (size_t)n);
    double jit = g_sim_jit > 0 ? g_sim_jit * ((g_sim_rng >> 8) % 1000) / 1000.0 : 0;
    AcquireSRWLockExclusive(&g_sim_lock);
    q->due = sim_now() + g_sim_ms + jit;
    if (q->due < g_sim_last_due) q->due = g_sim_last_due;      /* (order kept) */
    g_sim_last_due = q->due;
    if (g_sim_tail) g_sim_tail->next = q; else g_sim_head = q;
    g_sim_tail = q;
    ReleaseSRWLockExclusive(&g_sim_lock);
    WakeConditionVariable(&g_sim_cv);
}

/* R3 online rollback (rb_net.c): its messages, packet type 16 through the lobby (here: the host's game).
 *   client -> lobby: 'S' 'U' 1 16 | cookie u64 | destination u32 (0 = the other players of this lobby code) | message
 *   lobby -> client: 'S' 'U' 1 16 | source u32 | message */
#define T_RB 16
void rbn_rx(const uint8_t *p, int n);                  /* rb_net.c */
static volatile uint32_t g_rb_peer;
int net_rb_ready(void) { return g_cfg > 0 && g_joined && g_sock != INVALID_SOCKET; }
/* (R3 pub1, testers 2026-10-20: "messages sent 0, received 0" for 120 s with the other player in the room) the destination was
 * only learnt from a message received (g_rb_peer), so the joiner's first messages went to "0 = every other player of this lobby
 * code", which the PUBLIC lobby drops (tools_net/ssbu_lobby.py: destination 0 only with a private code): neither game ever
 * heard the other (the host answers only a CHOICE). Now the destination is the other player of this Local Wireless room
 * (nnldn.c), else the address learnt; 0 on the public code of a lobby SERVER = nothing can arrive (the in-game lobbies of HOST / JOIN / LAN pass 0 on): not sent (counted, the notice says so). */
uint32_t nnldn_other_ip(void);
static const char *ip_text(uint32_t ip, char *b);
static volatile uint32_t g_rb_match_peer;              /* (R3 net3) the opponent of the last rollback-match search (lobby 1.4), 0 = none */
static volatile LONG64 g_rb_rx_other;                  /* (R3 net3) rollback messages from another player than that opponent: dropped */
static volatile LONG g_rb_nodst; static volatile uint32_t g_rb_dst_said;
int net_rb_no_destination(void) { return g_rb_nodst; }
/* (2026-10-30, rooms: "the connection should be p2p, the host will be just for the room") the messages of a rollback match the
 * lobby paired (MATCH_STATE 'A': the opponent's address) go STRAIGHT to the opponent: 26 RB_DIRECT = hdr, sender's lobby
 * address u32, the message. Until a direct message has come back they also go through the lobby (as before), and again
 * whenever none came for RBD_STALE_MS (a firewall, Radmin down): never worse than relayed. The lobby only carries the room. */
#define T_RB_DIRECT 26
#define RBD_STALE_MS 1500
static SRWLOCK g_rbd_lock = SRWLOCK_INIT;
static struct sockaddr_in g_rbd_at;                     /* (g_rbd_lock) the opponent's address; sin_port 0 = none */
static uint32_t g_rbd_peer;                             /* (g_rbd_lock) its lobby address (10.13.x.x) */
static volatile LONG64 g_rbd_last_rx;                   /* when a direct message of it last came */
static volatile LONG64 g_rbd_tx, g_rbd_rx, g_rbl_tx, g_rbl_rx;      /* (2026-11-03) and through the lobby (relayed) */
/* (2026-12-03, Siyei vs BEBOP) a ONE-WAY direct path: Siyei's messages reached BEBOP straight (BEBOP: "direct path
 * answering", so it sent only straight and never used the relay), BEBOP's never reached Siyei (a router that gives every
 * destination its own port). Siyei got 1 message in 30 (the lobby's), both games stalled 4-14 s, the games were disputed.
 * A game that does not hear the direct path sends EVERY message through the lobby as well (relay_send: nobody at the
 * relay); one that hears it sends 1 in 30. So: while the direct path answers, RBD_DEAF_RATE or more of the opponent's
 * messages a second through the lobby for RBD_DEAF_SECS seconds in a row = the opponent does not hear this game's direct
 * messages; for the rest of this pairing they go through the relay (or the lobby) as well (rb_direct_both). */
#define RBD_DEAF_RATE 15
#define RBD_DEAF_SECS 3
static volatile uint32_t g_rbd_deaf_mp;                 /* the opponent (g_rb_match_peer) that does not hear this game straight; 0 = none */
static int rb_direct_both(void);
/* (2026-11-03) for the match report (net_session.c): how many rollback messages went straight to the opponent and how many
 * through the lobby, both ways, and whether the direct path answers now (a second Battle Arena fight ran at ~46 ms against
 * ~10 ms in the first: it looked relayed, and nothing in the log said) */
void net_rb_path_stats(long long *dtx, long long *drx, long long *ltx, long long *lrx, int *direct_now) {
    int net_rb_direct(void);
    *dtx = g_rbd_tx; *drx = g_rbd_rx; *ltx = g_rbl_tx; *lrx = g_rbl_rx; *direct_now = net_rb_direct();
}
static volatile LONG g_rbd_said;
/* (2026-11-30) counts the DIRECT connection notices (both paths): net_session.c drops the round trips measured before one */
static volatile LONG g_rbd_gen;
/* (2026-11-11, the owner and a Linux friend: 38 ms straight, 176 ms through the lobby, straight in 1 match of 4) THE SECOND
 * PORT. The friend's router keeps a socket's port for the first destination it talks to (the lobby saw his local port as
 * his public one in 10+ sessions) but may give another one for a second destination: his packets then came to the owner
 * from a port the owner's router (which lets in only the address AND port this PC sent to; no UPnP behind the ISP's modem)
 * had never seen. So, when the first path has not answered RBF_WAIT_MS after the lobby paired the two, each game opens a
 * NEW UDP socket that talks to the opponent ONLY: its first destination, so the router most likely keeps its port. The
 * games tell each other that port through the lobby (a rollback message 0xF5 'F' 'R' '2' port u16 state u8: an older game counts it
 * as a bad message), send their RB_DIRECT messages from it to the other's, and a thread of its own receives there. A
 * packet from the opponent's address but another port moves the target to that port. Nothing changes when the first path
 * answers; the lobby stays the fallback as before. SSBU_ONLINE_PORT2=0: off.
 * (the same night, second version: both games opened their second port and told it, and still nothing came) WHO SENDS FIRST
 * matters: the friend could never enter the owner's Battle Arena but the owner always entered his (there the friend's game
 * sends first), and his fixed port 39530 was the one his router changed. A packet of ours that reaches his router BEFORE
 * he has sent us anything from that port is noted there as a connection of its own; his own first packet then collides
 * with that note and leaves from another port. So a second socket begins with a SHORT TIME TO LIVE (RBF_TTL hops): its
 * packets pass this side's own router(s), which note the way out, and die before the other side's router. Each game tells
 * through the lobby when its openers are out (message 0xF5 'F' 'R' '2' port u16 state u8); when both are, or when a
 * message arrives on the second socket, the time to live goes back to normal and the match's messages are sent there.
 * SSBU_ONLINE_PORT2_TTL=<n>: the openers' hops (default 4: two routers of this side and two hops more). */
#define RBF_WAIT_MS 2000
#define RBF_TTL 4
#define RBF_OPENERS 4                               /* openers before this game says "mine are out" */
static volatile LONG g_rbf_out, g_rbf_peer_out, g_rbf_live;      /* openers sent / the opponent said its own are out / normal time to live: sending */
static int g_rbf_ttl0 = 64;                             /* the socket's own time to live, put back when it goes live */
static int rbf_ttl(void) { static int v = -1; if (v < 0) { const char *e = getenv("SSBU_ONLINE_PORT2_TTL"); v = e && atoi(e) > 0 && atoi(e) < 64 ? atoi(e) : RBF_TTL; } return v; }
static SOCKET g_rbf_sock = INVALID_SOCKET;              /* (g_rbd_lock) the second socket; INVALID_SOCKET = not opened */
static uint16_t g_rbf_port;                             /* (g_rbd_lock) its local port */
static struct sockaddr_in g_rbf_at;                     /* (g_rbd_lock) the opponent's second port; sin_port 0 = not known yet */
static volatile LONG g_rbf_gen, g_rbf_said;             /* gen: a socket's thread ends when it changed */
static volatile LONG64 g_rbm_last_rx, g_rbf_last_rx, g_rbf_opened, g_rbf_tx, g_rbf_rx;
static volatile LONG64 g_rbd_first_tx, g_rbd_last_tx;   /* when this game first / last sent this opponent a direct message */
static volatile LONG g_rbm_ever;                        /* the first path has answered this opponent at least once */
typedef struct { SOCKET s; LONG gen; } RbfArg;
static SRWLOCK g_rbrx_lock = SRWLOCK_INIT;              /* rbn_rx: one caller at a time (the client thread and the second port's) */
static void rbn_rx_one(const uint8_t *p, int n) { AcquireSRWLockExclusive(&g_rbrx_lock); rbn_rx(p, n); ReleaseSRWLockExclusive(&g_rbrx_lock); }
/* (2026-11-20, the Linux friend again: his router gives every destination another outside port, low numbers handed out in
 * turn, so neither the first path nor a punched second port ever opened with a rival whose router lets in only the port it
 * sent to; and Linux has no UPnP here) A FORWARDED SECOND PORT: online_port2 = <n> (SSBU_ONLINE_PORT2_FIXED) binds the second
 * socket to UDP <n>, which the player forwards to this PC in the router. The rival's game is told that number as before and
 * sends there: the forward lets it in whatever port this router would have given. This game then sends NOTHING from that
 * socket (no openers: a packet of ours first would make the router note a way out with another outside port, and the rival's
 * packet to <n> would collide with that note) until a message of the rival arrives there; it answers where that came from,
 * through the entry the forward made, so the answer leaves from <n>: the port the rival's router expects. It says "my openers
 * are out" at once, so the rival's game goes live as soon as its own are. Only this player's game needs the key. The port
 * taken or not free: any port, punched, as before. */
static volatile LONG g_rbf_fwd;                         /* the open second socket is on the forwarded port: wait for the rival, no openers */
static int rbf_wanted(void) { static int v = -1; if (v < 0) { const char *e = getenv("SSBU_ONLINE_PORT2"); v = !(e && e[0] == '0'); } return v; }
/* (2026-11-27, 1930 matches since 2026-11-22: 29 % went through the lobby at Queretaro, ~200 ms between two players of
 * Honduras; the second port told the opponent this PC's LOCAL port, which is not the outside one behind a router that does
 * not keep ports, an ISP's shared NAT (CGNAT) above all) THE NAT CHECK. Right after the second socket opens, rbf_probe asks two
 * STUN servers (online_stun, default Google, and NAT_STUN_B) from it at once: the outside port each one sees.
 *   the same port twice  -> EASY: the router keeps one outside port per socket; the opponent is told THAT port
 *   two ports 1..64 apart -> HARD, in turn ("seq"): a new outside port per destination, handed out in order; the next one is told
 *   farther apart          -> HARD, random
 * The two games tell each other through the lobby (rollback message 0xF5 'N' 'A' 'T' kind u8, port to A u16, port to B u16,
 * step i16, lobby round trip u16, relay round trip u16; an older game counts it as a bad message and goes on) and then
 * (nat_spread) the EASY side opens its router for many of the HARD side's possible ports with short-lived packets (they die
 * before the other router), while the HARD side sends from up to NAT_SPARES spare sockets, each with an outside port of its
 * own: one of them is let in, and becomes the second socket. Two HARD routers: the lobby (or the relay) carries the match.
 * online_stun = off: no NAT check (as before). */
#define NAT_STUN_B "stun.cloudflare.com:3478"
enum { NAT_UNKNOWN = 0, NAT_EASY = 1, NAT_HARD_SEQ = 2, NAT_HARD_RANDOM = 3 };
typedef struct { int kind; uint32_t ip; uint16_t pa, pb; int step; } NatInfo;
static volatile LONG g_rbf_probing;                     /* the second socket's NAT check runs: no openers, nothing told yet */
static NatInfo g_rbf_nat, g_rbf_peer_nat;               /* (g_rbd_lock) this side's (second socket) / the opponent's, as it told */
static volatile LONG g_rbf_peer_nat_set;                /* the opponent's NAT message came */
static uint16_t g_rbf_tell;                             /* (g_rbd_lock) the port the opponent is told: the outside one when known */
static volatile LONG64 g_rbf_peer_nat_at;               /* when the opponent's NAT message first came (the spread's clock) */
static void nat_spread_tick(uint64_t t);
static void nat_tell(uint32_t mp);
static void nat_spares_close(void);
static volatile LONG g_nat_spreading;                   /* the EASY side is opening its router for the HARD side's ports: not live yet */
static void rbf_close_locked(void) {                    /* (g_rbd_lock held exclusively) */
    if (g_rbf_sock != INVALID_SOCKET) { InterlockedIncrement(&g_rbf_gen); closesocket(g_rbf_sock); g_rbf_sock = INVALID_SOCKET; }
    g_rbf_port = 0; memset(&g_rbf_at, 0, sizeof g_rbf_at);
    InterlockedExchange64(&g_rbf_last_rx, 0); InterlockedExchange64(&g_rbf_opened, 0); InterlockedExchange(&g_rbf_said, 0);
    InterlockedExchange(&g_rbf_out, 0); InterlockedExchange(&g_rbf_peer_out, 0); InterlockedExchange(&g_rbf_live, 0);
    InterlockedExchange(&g_rbf_fwd, 0);
    InterlockedExchange(&g_rbf_probing, 0); InterlockedExchange(&g_rbf_peer_nat_set, 0); InterlockedExchange64(&g_rbf_peer_nat_at, 0);
    memset(&g_rbf_nat, 0, sizeof g_rbf_nat); memset(&g_rbf_peer_nat, 0, sizeof g_rbf_peer_nat); g_rbf_tell = 0;
    nat_spares_close();
}
static void rbf_go_live(SOCKET s, const char *why) {    /* the openers are over: normal time to live, the match's messages go there */
    if (InterlockedExchange(&g_rbf_live, 1)) return;
    int ttl = g_rbf_ttl0;
    setsockopt(s, IPPROTO_IP, IP_TTL, (const char *)&ttl, sizeof ttl);
    say("match: second port: %s: the match's messages are sent there now", why);
}
static void rbd_set(uint32_t peer, uint32_t ip, uint16_t port) {   /* (client thread) MATCH_STATE 'A' */
    AcquireSRWLockExclusive(&g_rbd_lock);
    int same = g_rbd_peer == peer && g_rbd_at.sin_port == htons(port);
    memset(&g_rbd_at, 0, sizeof g_rbd_at);
    g_rbd_at.sin_family = AF_INET;
    g_rbd_at.sin_addr.s_addr = ip ? htonl(ip) : g_lobby.sin_addr.s_addr;      /* (0: the game on the lobby's PC) */
    g_rbd_at.sin_port = htons(port);
    g_rbd_peer = peer;
    if (!same) rbf_close_locked();                      /* (another opponent, or the same one after a restart: its second port too) */
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (!same) { char a[16]; InterlockedExchange64(&g_rbd_last_rx, 0); InterlockedExchange64(&g_rbm_last_rx, 0); InterlockedExchange(&g_rbd_said, 0);
        InterlockedExchange64(&g_rbd_first_tx, 0); InterlockedExchange64(&g_rbd_last_tx, 0); InterlockedExchange(&g_rbm_ever, 0);
        say("match: the opponent's address for a direct connection: %s:%u", ip_text(ntohl(g_rbd_at.sin_addr.s_addr), a), port); }
}
static void rbf_handle(SOCKET s, const uint8_t *b, int n, const struct sockaddr_in *pfrom) {     /* one datagram that came to the second socket s */
    struct sockaddr_in from = *pfrom;
    /* (an 8-byte packet: an opener or a hello of the opponent's spare sockets, see nat_spread: it proves the path, so it counts) */
    if (n < 8 || b[0] != 'S' || b[1] != 'U' || b[2] != PROTO || b[3] != T_RB_DIRECT || !g_joined) return;
    int moved = 0; uint16_t was = 0;
    AcquireSRWLockExclusive(&g_rbd_lock);
    int ok = g_rbf_sock == s && g_rbd_at.sin_port && (from.sin_addr.s_addr == g_rbd_at.sin_addr.s_addr || (ntohl(from.sin_addr.s_addr) >> 8) == (ntohl(g_rbd_at.sin_addr.s_addr) >> 8)) && g32(b + 4) == g_rbd_peer && g_rbd_peer == g_rb_match_peer;    /* (2026-12-02: or a neighbour address, see same_net24) */
    if (ok && (g_rbf_at.sin_port != from.sin_port || g_rbf_at.sin_addr.s_addr != from.sin_addr.s_addr)) { moved = 1; was = ntohs(g_rbf_at.sin_port); g_rbf_at = from; }      /* (answered where it came from) */
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (!ok) return;
    if (moved && was) say("match: second port: the opponent's packets come from port %u, not %u: answered there", ntohs(from.sin_port), was);
    if (!g_rbf_live) rbf_go_live(s, "a message of the opponent arrived on it");
    LONG64 t = (LONG64)ms_now();
    InterlockedExchange64(&g_rbf_last_rx, t); InterlockedExchange64(&g_rbd_last_rx, t); InterlockedIncrement64(&g_rbf_rx); InterlockedIncrement64(&g_rbd_rx);
    if (!g_rbf_said) { InterlockedExchange(&g_rbf_said, 1); InterlockedIncrement(&g_rbd_gen); char a[16];
        say("match: DIRECT connection with the opponent through the SECOND PORT (%s:%u): the match no longer goes through the lobby", ip_text(ntohl(from.sin_addr.s_addr), a), ntohs(from.sin_port)); }
    if (n == 8) return;                                 /* (an opener or a hello: no message in it) */
    g_rb_peer = g32(b + 4);
    rbn_rx_one(b + 8, n - 8);
}
static void rbf_probe(SOCKET s, LONG gen);             /* (2026-11-27) the NAT check of the second socket, see NAT_STUN_B */
static DWORD WINAPI rbf_thread(LPVOID arg) {            /* the second socket's receiver, until the socket is replaced */
    SOCKET s = ((RbfArg *)arg)->s;
    LONG gen = ((RbfArg *)arg)->gen;
    free(arg);
    uint8_t *b = malloc(2048);
    if (!b) return 0;
    rbf_probe(s, gen);                                  /* (first: its public port, then the openers may begin) */
    for (;;) {
        struct sockaddr_in from;
        int flen = sizeof from;
        int n = recvfrom(s, (char *)b, 2048, 0, (struct sockaddr *)&from, &flen);
        if (g_rbf_gen != gen) break;                    /* (the socket was closed: another opponent) */
        if (n < 0) { Sleep(1); continue; }              /* (the 200 ms wait ran out, or an error: never a busy loop) */
        rbf_handle(s, b, n, &from);
    }
    free(b);
    return 0;
}
static void rbf_open(void) {                            /* (client thread) the second socket, once per opponent */
    AcquireSRWLockExclusive(&g_rbd_lock);
    if (g_rbf_sock != INVALID_SOCKET || !g_rbd_at.sin_port) { ReleaseSRWLockExclusive(&g_rbd_lock); return; }
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    uint16_t port = 0;
    int fwd = 0;
    if (s != INVALID_SOCKET) {
        struct sockaddr_in a = {0};
        DWORD bytes = 0; BOOL off = FALSE; int big = 1 << 20, len = sizeof a;
        a.sin_family = AF_INET; a.sin_addr.s_addr = INADDR_ANY;
        net_set_rcvtimeo(s, 200);
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&big, sizeof big);
        WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &bytes, NULL, NULL);
        if (g_rbf_fixed) {                              /* (the forwarded port; not free: any port, as without the key) */
            a.sin_port = htons(g_rbf_fixed);
            fwd = !bind(s, (struct sockaddr *)&a, sizeof a);
            if (!fwd) a.sin_port = 0;
        }
        if ((!fwd && bind(s, (struct sockaddr *)&a, sizeof a)) || getsockname(s, (struct sockaddr *)&a, &len)) { closesocket(s); s = INVALID_SOCKET; }
        else if (fwd) port = ntohs(a.sin_port);         /* (no openers, the normal time to live: this game answers only) */
        else {
            int ttl = 0, tl = sizeof ttl;
            port = ntohs(a.sin_port);
            if (!getsockopt(s, IPPROTO_IP, IP_TTL, (char *)&ttl, &tl) && ttl > 0) g_rbf_ttl0 = ttl;
            /* (2026-11-27) the short time to live of the openers (RBF_TTL) is set by rbf_probe, after the NAT check: STUN's
             * questions must reach the servers */
            InterlockedExchange(&g_rbf_probing, 1);
        }
    }
    RbfArg *ra = s != INVALID_SOCKET ? malloc(sizeof *ra) : NULL;
    if (s != INVALID_SOCKET && !ra) { closesocket(s); s = INVALID_SOCKET; }
    if (s != INVALID_SOCKET) { g_rbf_sock = s; g_rbf_port = port; InterlockedExchange64(&g_rbf_opened, (LONG64)ms_now()); ra->s = s; ra->gen = g_rbf_gen;
        InterlockedExchange(&g_rbf_fwd, fwd); if (fwd) InterlockedExchange(&g_rbf_out, RBF_OPENERS); }      /* ("mine are out": the rival goes live after its own) */
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (s == INVALID_SOCKET) { say("match: second port: the socket could not be made (error %d)", WSAGetLastError()); return; }
    HANDLE th = CreateThread(NULL, 0, rbf_thread, ra, 0, NULL);
    if (th) CloseHandle(th); else free(ra);
    if (fwd) { say("match: second port: UDP %u (online_port2, forwarded in the router) opened for this opponent (the first path does not answer): told through the lobby; "
                   "this game waits for the opponent's first message there and answers it", port); return; }
    if (g_rbf_fixed) say("match: second port: online_port2 = %u is not free on this PC: any port instead", g_rbf_fixed);
    say("match: second port: UDP %u opened for this opponent only (the first path does not answer): told through the lobby; openers of %d hops first", port, rbf_ttl());
}
static void rbf_peer_port(uint32_t src, uint16_t port, int out) {       /* (client thread) the opponent's 0xF5 'F' 'R' '2' message */
    int set = 0;
    if (!rbf_wanted() || !port || g_loopback) return;
    AcquireSRWLockExclusive(&g_rbd_lock);
    int ok = g_rbd_at.sin_port && g_rbd_peer == src && g_rbd_at.sin_addr.s_addr != g_lobby.sin_addr.s_addr;
    int alive = g_rbf_last_rx && ms_now() - (uint64_t)g_rbf_last_rx < RBD_STALE_MS;
    if (ok && !alive && g_rbf_at.sin_port != htons(port)) { g_rbf_at = g_rbd_at; g_rbf_at.sin_port = htons(port); set = 1; }
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (!ok) return;
    rbf_open();                                         /* (ours too, if this game had not opened it yet) */
    if (set) say("match: second port: the opponent's is UDP %u", port);
    if (out && !InterlockedExchange(&g_rbf_peer_out, 1)) say("match: second port: the opponent's openers are out");
}
static void rbf_tick(uint64_t t) {                      /* (client thread) opens the second port when the first path stays quiet; tells its number */
    static uint64_t last_told;
    uint32_t mp = g_rb_match_peer;
    if (!rbf_wanted() || !g_direct || g_loopback || !mp || nnldn_other_ip()) return;
    AcquireSRWLockShared(&g_rbd_lock);
    int have = g_rbd_at.sin_port && g_rbd_peer == mp && g_rbd_at.sin_addr.s_addr != g_lobby.sin_addr.s_addr;
    uint16_t port = g_rbf_port;
    ReleaseSRWLockShared(&g_rbd_lock);
    if (!have) return;
    int main_ok = g_rbm_last_rx && t - (uint64_t)g_rbm_last_rx < RBD_STALE_MS, fresh_ok = g_rbf_last_rx && t - (uint64_t)g_rbf_last_rx < RBD_STALE_MS;
    uint64_t first = (uint64_t)g_rbd_first_tx, last = (uint64_t)g_rbd_last_tx;
    if (!first || t - last > 1000) return;              /* (only while this game is sending this opponent rollback messages: a handshake, a match) */
    if (!port) {
        /* (only for an opponent the first path NEVER answered: between two matches of a pair that plays straight nothing is
         * sent for a while, which is not a dead path) */
        if (g_rbm_ever || main_ok || t - first < RBF_WAIT_MS) return;
        rbf_open();
        AcquireSRWLockShared(&g_rbd_lock); port = g_rbf_port; ReleaseSRWLockShared(&g_rbd_lock);
        if (!port) return;
        last_told = 0;
    }
    if (main_ok || fresh_ok) return;                    /* (a path answers: nothing to tell) */
    if (g_rbf_probing) return;                          /* (2026-11-27) the NAT check (at most ~1 s): its outside port first */
    AcquireSRWLockShared(&g_rbd_lock); if (g_rbf_tell) port = g_rbf_tell; ReleaseSRWLockShared(&g_rbd_lock);
    nat_spread_tick(t);
    if (!g_rbf_live && !g_rbf_fwd) {                    /* the openers: 8 bytes (a receiver ignores them), every 100 ms, short time to live */
        static uint64_t last_opener;
        if (t - last_opener >= 100) {
            uint8_t o[8];
            last_opener = t;
            hdr(o, T_RB_DIRECT); s32(o + 4, g_ip);
            AcquireSRWLockShared(&g_rbd_lock);
            int sent = g_rbf_sock != INVALID_SOCKET && g_rbf_at.sin_port && g_rbd_peer == mp;
            SOCKET fs = g_rbf_sock;
            if (sent) sendto(fs, (const char *)o, sizeof o, 0, (const struct sockaddr *)&g_rbf_at, sizeof g_rbf_at);
            ReleaseSRWLockShared(&g_rbd_lock);
            if (sent && g_rbf_out < RBF_OPENERS && InterlockedIncrement(&g_rbf_out) == RBF_OPENERS) say("match: second port: this game's openers are out");
            if (sent && g_rbf_out >= RBF_OPENERS && g_rbf_peer_out && !g_nat_spreading) rbf_go_live(fs, "both games' openers are out");
        }
    }
    uint64_t every = t - (uint64_t)g_rbf_opened < 30000 ? 300 : 5000;
    if (t - last_told < every) return;
    last_told = t;
    uint8_t b[16 + 7];
    hdr(b, T_RB); s64(b + 4, g_cookie); s32(b + 12, mp);
    b[16] = 0xF5; b[17] = 'F'; b[18] = 'R'; b[19] = '2'; s16(b + 20, port); b[22] = g_rbf_out >= RBF_OPENERS;
    tx(b, sizeof b, &g_lobby);
    nat_tell(mp);                                       /* (2026-11-27) and what the NAT check found, see NAT_STUN_B */
}
/* ---------------------------------------------------------------- the NAT check and the spread (see NAT_STUN_B) */
static int lookup(const char *text, uint16_t default_port, struct sockaddr_in *out);
static SOCKET udp_socket_any(void) {                    /* a UDP socket on any port, 200 ms receive wait, no reset reports */
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    struct sockaddr_in a = {0};
    DWORD bytes = 0; BOOL off = FALSE;
    a.sin_family = AF_INET; a.sin_addr.s_addr = INADDR_ANY;
    net_set_rcvtimeo(s, 200);
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &bytes, NULL, NULL);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { closesocket(s); return INVALID_SOCKET; }
    return s;
}
static const char *nat_name(int k) {
    return k == NAT_EASY ? "EASY (one outside port per socket)" : k == NAT_HARD_SEQ ? "HARD, in turn (a new outside port per destination, handed out in order)"
         : k == NAT_HARD_RANDOM ? "HARD, random (a new outside port per destination)" : "unknown (one STUN server answered)";
}
/* a STUN Binding answer to the question q (RFC 5389: 0x20 XOR-MAPPED-ADDRESS, 0x01 MAPPED-ADDRESS): 1 = *ip / *port set */
static int stun_parse(const uint8_t *r, int n, const uint8_t *q, uint32_t *ip, uint16_t *port) {
    if (n < 20 || r[0] != 1 || r[1] != 1 || memcmp(r + 4, q + 4, 16)) return 0;
    for (int o = 20; o + 4 <= n;) {
        int type = g16(r + o), len = g16(r + o + 2);
        if (o + 4 + len > n) break;
        if ((type == 0x20 || type == 0x01) && len >= 8 && r[o + 5] == 1) {
            *port = g16(r + o + 6); *ip = g32(r + o + 8);
            if (type == 0x20) { *port ^= 0x2112; *ip ^= 0x2112a442u; }
            return 1;
        }
        o += 4 + ((len + 3) & ~3);
    }
    return 0;
}
static int nat_servers(struct sockaddr_in *a, struct sockaddr_in *b) {     /* the two STUN servers (two addresses), looked up once */
    static SRWLOCK lk = SRWLOCK_INIT; static int ok; static uint64_t tried; static struct sockaddr_in sa, sb;
    AcquireSRWLockExclusive(&lk);
    if (!ok && g_stun[0] && (!tried || ms_now() - tried > 60000)) {
        tried = ms_now();
        ok = lookup(g_stun, 3478, &sa) && lookup(NAT_STUN_B, 3478, &sb) && sa.sin_addr.s_addr != sb.sin_addr.s_addr;
    }
    if (ok) { *a = sa; *b = sb; }
    ReleaseSRWLockExclusive(&lk);
    return ok;
}
static void rbf_handle(SOCKET s, const uint8_t *b, int n, const struct sockaddr_in *pfrom);
/* asks both servers from s at once and waits up to wait_ms for both answers (s waits at most 200 ms per receive); other
 * datagrams that come meanwhile go to rbf_handle when s is the second socket. 1 = at least one answer. */
static int nat_check(SOCKET s, NatInfo *ni, int wait_ms, int second) {
    struct sockaddr_in sa, sb;
    memset(ni, 0, sizeof *ni);
    if (!nat_servers(&sa, &sb)) return 0;
    uint8_t qa[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42}, qb[20];
    for (int i = 8; i < 20; i++) qa[i] = (uint8_t)rnd64();
    memcpy(qb, qa, 8);
    for (int i = 8; i < 20; i++) qb[i] = (uint8_t)rnd64();
    uint8_t *r = malloc(2048);
    if (!r) return 0;
    int ga = 0, gb = 0;
    uint32_t ipa = 0, ipb = 0;
    uint64_t start = ms_now(), asked = 0;
    while (!(ga && gb) && ms_now() - start < (uint64_t)wait_ms) {
        if (ms_now() - asked >= 300) {                  /* (again every 300 ms: a lost question) */
            asked = ms_now();
            if (!ga) sendto(s, (const char *)qa, sizeof qa, 0, (const struct sockaddr *)&sa, sizeof sa);
            if (!gb) sendto(s, (const char *)qb, sizeof qb, 0, (const struct sockaddr *)&sb, sizeof sb);
        }
        struct sockaddr_in from; int fl = sizeof from;
        int n = recvfrom(s, (char *)r, 2048, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) continue;
        uint32_t ip; uint16_t port;
        if (!ga && stun_parse(r, n, qa, &ip, &port)) { ga = 1; ipa = ip; ni->pa = port; continue; }
        if (!gb && stun_parse(r, n, qb, &ip, &port)) { gb = 1; ipb = ip; ni->pb = port; continue; }
        if (second) rbf_handle(s, r, n, &from);
    }
    free(r);
    if (ga && gb) {
        int d = (int)ni->pb - (int)ni->pa;
        ni->ip = ipb; ni->step = d;
        ni->kind = !d ? NAT_EASY : (d >= -64 && d <= 64) ? NAT_HARD_SEQ : NAT_HARD_RANDOM;
    } else if (ga || gb) {
        ni->ip = ga ? ipa : ipb;
        if (!ni->pb) ni->pb = ni->pa;
        if (!ni->pa) ni->pa = ni->pb;
    }
    return ga || gb;
}
static void rbf_probe(SOCKET s, LONG gen) {            /* (the second socket's thread, first) */
    if (!g_rbf_probing) return;
    NatInfo ni;
    int got = nat_check(s, &ni, 1200, 1);
    uint16_t local, tell = 0;
    AcquireSRWLockExclusive(&g_rbd_lock);
    int mine = g_rbf_sock == s && g_rbf_gen == gen;
    local = g_rbf_port;
    if (mine) {
        g_rbf_nat = ni;
        /* EASY or one answer: the outside port it saw. HARD in turn: the next one (the opponent is the next destination). */
        if (got) tell = ni.kind == NAT_HARD_SEQ ? (uint16_t)(ni.pb + ni.step) : ni.kind == NAT_HARD_RANDOM ? 0 : ni.pb;
        g_rbf_tell = tell;
    }
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (!mine) return;
    if (!g_rbf_live && !g_rbf_fwd) { int low = rbf_ttl(); setsockopt(s, IPPROTO_IP, IP_TTL, (const char *)&low, sizeof low); }      /* (the openers: see RBF_TTL) */
    InterlockedExchange(&g_rbf_probing, 0);
    char a[16];
    if (got) say("match: NAT check of the second port (local UDP %u): %s; outside address %s, port %u toward STUN A and %u toward STUN B (%s); the opponent is told port %u",
                 local, nat_name(ni.kind), ip_text(ni.ip, a), ni.pa, ni.pb, ni.pb == local ? "the router keeps the local port" : "NOT the local port", tell ? tell : local);
    else say("match: NAT check of the second port: no STUN answer (online_stun = off, or blocked): the opponent is told the local port %u, as before", local);
}
static void nat_tell(uint32_t mp) {                     /* (client thread, with the 'F' 'R' '2' message) */
    int relay_rtt(void);
    if (g_rbf_probing) return;
    NatInfo ni;
    AcquireSRWLockShared(&g_rbd_lock); ni = g_rbf_nat; ReleaseSRWLockShared(&g_rbd_lock);
    LONG lp = g_ping;
    int rr = relay_rtt();
    uint8_t b[16 + 15];
    hdr(b, T_RB); s64(b + 4, g_cookie); s32(b + 12, mp);
    b[16] = 0xF5; b[17] = 'N'; b[18] = 'A'; b[19] = 'T'; b[20] = (uint8_t)ni.kind;
    s16(b + 21, ni.pa); s16(b + 23, ni.pb); s16(b + 25, (uint16_t)(int16_t)ni.step);
    s16(b + 27, lp >= 0 && lp < 0xffff ? (uint16_t)lp : 0xffff); s16(b + 29, rr >= 0 && rr < 0xffff ? (uint16_t)rr : 0xffff);
    tx(b, sizeof b, &g_lobby);
}
static volatile LONG g_peer_lobby_rtt = -1, g_peer_relay_rtt = -1;     /* the opponent's round trips, as its NAT message said */
static void nat_peer_rx(uint32_t src, const uint8_t *p) {      /* (client thread) the opponent's 0xF5 'N' 'A' 'T' message: p = its body */
    NatInfo ni = {0};
    ni.kind = p[0] <= NAT_HARD_RANDOM ? p[0] : NAT_UNKNOWN;
    ni.pa = g16(p + 1); ni.pb = g16(p + 3); ni.step = (int16_t)g16(p + 5);
    uint16_t lr = g16(p + 7), rr = g16(p + 9);
    InterlockedExchange(&g_peer_lobby_rtt, lr == 0xffff ? -1 : lr); InterlockedExchange(&g_peer_relay_rtt, rr == 0xffff ? -1 : rr);
    AcquireSRWLockExclusive(&g_rbd_lock);
    int ok = g_rbd_at.sin_port && g_rbd_peer == src, first = 0;
    if (ok) { ni.ip = ntohl(g_rbd_at.sin_addr.s_addr); g_rbf_peer_nat = ni; first = !g_rbf_peer_nat_set; }
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (!ok || !first) return;
    InterlockedExchange64(&g_rbf_peer_nat_at, (LONG64)ms_now());
    InterlockedExchange(&g_rbf_peer_nat_set, 1);
    say("match: the opponent's NAT check: %s, outside ports %u / %u (step %d)", nat_name(ni.kind), ni.pa, ni.pb, ni.step);
}

/* once per session, after the lobby is joined (a socket of its own; the router's way, for the logs' statistics) */
static DWORD WINAPI nat_session_thread(LPVOID u) {
    (void)u;
    SOCKET s = udp_socket_any();
    if (s == INVALID_SOCKET) return 0;
    struct sockaddr_in a = {0}; int len = sizeof a;
    getsockname(s, (struct sockaddr *)&a, &len);
    NatInfo ni; char t[16];
    if (nat_check(s, &ni, 1500, 0))
        say("lobby: NAT check: %s; outside address %s, port %u toward STUN A and %u toward STUN B, local port %u (%s)", nat_name(ni.kind), ip_text(ni.ip, t), ni.pa, ni.pb,
            ntohs(a.sin_port), ni.pb == ntohs(a.sin_port) ? "kept by the router" : "changed by the router");
    else say("lobby: NAT check: no STUN answer (online_stun = off, or blocked)");
    closesocket(s);
    return 0;
}
static void nat_session_check(void) {
    static volatile LONG done;
    if (!g_direct || !g_stun[0] || InterlockedExchange(&done, 1)) return;
    HANDLE th = CreateThread(NULL, 0, nat_session_thread, NULL, 0, NULL);
    if (th) CloseHandle(th);
}

/* The spread. HARD against EASY (or unknown): the HARD side opens NAT_SPARES_* spare sockets that send a hello (8 bytes,
 * RB_DIRECT + this game's lobby address) to the opponent's second port every 200 ms; each leaves its router with an outside
 * port of its own. The EASY side meanwhile sends short-lived openers (RBF_TTL hops: they open its own router and die before
 * the other) from its second socket to the HARD side's possible ports: around the told one, in steps, for HARD in turn;
 * NAT_SPRAY_RANDOM random ports for HARD random. A hello that gets in reaches the EASY side's second socket (rbf_handle: it
 * answers where it came from); its answer reaches that spare, which then becomes the second socket (nat_adopt). */
#define NAT_SPREAD_MS 9000
#define NAT_SPARES_SEQ 8
#define NAT_SPARES_RANDOM 64
#define NAT_SPRAY_RANDOM 3000
#define NAT_SEQ_AHEAD 24                                /* HARD in turn: this many steps ahead of the told port, 24 ports each side */
#define NAT_MAX_SPARES 64
static SRWLOCK g_nat_sp_lock = SRWLOCK_INIT;
static SOCKET g_nat_sp[NAT_MAX_SPARES];
static int g_nat_nsp;
static volatile LONG g_nat_sp_gen;
static uint16_t *g_nat_spray;                           /* (client thread) the EASY side's list of the opponent's ports */
static int g_nat_nspray, g_nat_spray_at;
static void nat_spares_close(void) {
    AcquireSRWLockExclusive(&g_nat_sp_lock);
    InterlockedIncrement(&g_nat_sp_gen);
    for (int i = 0; i < g_nat_nsp; i++) if (g_nat_sp[i] != INVALID_SOCKET) closesocket(g_nat_sp[i]);
    g_nat_nsp = 0;
    ReleaseSRWLockExclusive(&g_nat_sp_lock);
    free(g_nat_spray); g_nat_spray = NULL; g_nat_nspray = g_nat_spray_at = 0;
    InterlockedExchange(&g_nat_spreading, 0);
}
static void nat_adopt(int i, const uint8_t *b, int n, const struct sockaddr_in *from) {      /* (spares thread) spare i was answered */
    AcquireSRWLockExclusive(&g_nat_sp_lock);
    SOCKET s = i < g_nat_nsp ? g_nat_sp[i] : INVALID_SOCKET;
    if (s != INVALID_SOCKET) g_nat_sp[i] = INVALID_SOCKET;
    ReleaseSRWLockExclusive(&g_nat_sp_lock);
    if (s == INVALID_SOCKET) return;
    struct sockaddr_in a = {0}; int len = sizeof a;
    getsockname(s, (struct sockaddr *)&a, &len);
    net_set_rcvtimeo(s, 200);
    RbfArg *ra = malloc(sizeof *ra);
    AcquireSRWLockExclusive(&g_rbd_lock);
    int ok = ra && g_rbd_at.sin_port && (from->sin_addr.s_addr == g_rbd_at.sin_addr.s_addr || (ntohl(from->sin_addr.s_addr) >> 8) == (ntohl(g_rbd_at.sin_addr.s_addr) >> 8)) && g32(b + 4) == g_rbd_peer;    /* (2026-12-02: or a neighbour address, see same_net24) */
    if (ok) {                                           /* (the old second socket goes: its thread ends with the generation) */
        if (g_rbf_sock != INVALID_SOCKET) { InterlockedIncrement(&g_rbf_gen); closesocket(g_rbf_sock); }
        g_rbf_sock = s; g_rbf_port = ntohs(a.sin_port); g_rbf_at = *from;
        ra->s = s; ra->gen = g_rbf_gen;
        InterlockedExchange(&g_rbf_live, 1); InterlockedExchange(&g_rbf_probing, 0);
    }
    ReleaseSRWLockExclusive(&g_rbd_lock);
    if (!ok) { free(ra); closesocket(s); return; }
    say("match: NAT spread: spare socket %d (local UDP %u) was answered by the opponent from port %u: it is the second port now", i + 1, ntohs(a.sin_port), ntohs(from->sin_port));
    rbf_handle(s, b, n, from);                          /* (the message in it, and the DIRECT notice) */
    HANDLE th = CreateThread(NULL, 0, rbf_thread, ra, 0, NULL);
    if (th) CloseHandle(th); else free(ra);
}
static DWORD WINAPI nat_spares_thread(LPVOID arg) {    /* receives on the spare sockets until one is answered or the spread is over */
    LONG gen = (LONG)(intptr_t)arg;
    uint8_t b[2048];
    WSAPOLLFD fds[NAT_MAX_SPARES];
    uint64_t until = ms_now() + NAT_SPREAD_MS + 4000;
    while (g_nat_sp_gen == gen && ms_now() < until) {
        int nf = 0, map[NAT_MAX_SPARES];
        AcquireSRWLockShared(&g_nat_sp_lock);
        for (int i = 0; i < g_nat_nsp; i++) if (g_nat_sp[i] != INVALID_SOCKET) { fds[nf].fd = g_nat_sp[i]; fds[nf].events = POLLRDNORM; fds[nf].revents = 0; map[nf++] = i; }
        ReleaseSRWLockShared(&g_nat_sp_lock);
        if (!nf) break;
        if (WSAPoll(fds, (unsigned)nf, 50) <= 0) continue;
        if (g_nat_sp_gen != gen) break;
        for (int k = 0; k < nf; k++) {
            if (!(fds[k].revents & POLLRDNORM)) continue;
            struct sockaddr_in from; int fl = sizeof from;
            int n = recvfrom(fds[k].fd, (char *)b, sizeof b, 0, (struct sockaddr *)&from, &fl);
            if (n < 8 || b[0] != 'S' || b[1] != 'U' || b[2] != PROTO || b[3] != T_RB_DIRECT) continue;
            nat_adopt(map[k], b, n, &from);
            nat_spares_close();                         /* (the other spares: not needed) */
            return 0;
        }
    }
    return 0;
}
static void nat_spares_open(int count) {                /* (client thread) */
    AcquireSRWLockExclusive(&g_nat_sp_lock);
    if (g_nat_nsp) { ReleaseSRWLockExclusive(&g_nat_sp_lock); return; }
    for (int i = 0; i < count && i < NAT_MAX_SPARES; i++) {
        SOCKET s = udp_socket_any();
        if (s == INVALID_SOCKET) break;
        g_nat_sp[g_nat_nsp++] = s;
    }
    LONG gen = g_nat_sp_gen;
    int n = g_nat_nsp;
    ReleaseSRWLockExclusive(&g_nat_sp_lock);
    if (!n) return;
    HANDLE th = CreateThread(NULL, 0, nat_spares_thread, (LPVOID)(intptr_t)gen, 0, NULL);
    if (th) CloseHandle(th);
    say("match: NAT spread: %d spare socket(s) send hellos to the opponent's second port for %d s (this router gives every destination its own port)", n, NAT_SPREAD_MS / 1000);
}
static void nat_spray_list(const NatInfo *peer) {       /* (client thread) the opponent's possible outside ports */
    free(g_nat_spray); g_nat_spray = NULL; g_nat_nspray = g_nat_spray_at = 0;
    int cap = peer->kind == NAT_HARD_SEQ ? (NAT_SEQ_AHEAD + 1) * 49 : NAT_SPRAY_RANDOM;
    uint16_t *l = malloc(sizeof *l * (size_t)cap);
    if (!l) return;
    int n = 0;
    if (peer->kind == NAT_HARD_SEQ) {                   /* (each step ahead of the port it saw last, 24 ports each side of it) */
        static uint8_t seen[65536 / 8];
        memset(seen, 0, sizeof seen);
        for (int k = 1; k <= NAT_SEQ_AHEAD; k++)
            for (int w = -24; w <= 24 && n < cap; w++) {
                int p = (int)peer->pb + k * peer->step + w;
                if (p < 1 || p > 65535 || seen[p >> 3] & (1 << (p & 7))) continue;
                seen[p >> 3] |= (uint8_t)(1 << (p & 7)); l[n++] = (uint16_t)p;
            }
    } else
        for (; n < cap; n++) l[n] = (uint16_t)(1024 + rnd64() % (65536 - 1024));
    g_nat_spray = l; g_nat_nspray = n;
}
static void nat_spread_tick(uint64_t t) {               /* (client thread, rbf_tick: no path answers, the NAT check is over) */
    static LONG said_gen = -1, spray_gen = -1;
    static uint64_t last_hello, last_spray;
    LONG gen = g_rbf_gen;
    NatInfo me, peer; SOCKET s; struct sockaddr_in at;
    AcquireSRWLockShared(&g_rbd_lock);
    me = g_rbf_nat; peer = g_rbf_peer_nat; s = g_rbf_sock; at = g_rbf_at;
    ReleaseSRWLockShared(&g_rbd_lock);
    if (s == INVALID_SOCKET || !at.sin_port) return;
    int me_hard = me.kind >= NAT_HARD_SEQ, peer_set = g_rbf_peer_nat_set, peer_hard = peer_set && peer.kind >= NAT_HARD_SEQ;
    uint64_t since = peer_set ? t - (uint64_t)g_rbf_peer_nat_at : t - (uint64_t)g_rbf_opened;
    if (me_hard && peer_hard) {
        if (said_gen != gen) { said_gen = gen; say("match: NAT: both routers give every destination its own port: no direct path is likely; the match goes through the lobby or the relay"); }
        return;
    }
    if (!me_hard && peer_hard) {                        /* the EASY side: its router is opened for the opponent's ports */
        if (g_rbf_live || since > NAT_SPREAD_MS) { InterlockedExchange(&g_nat_spreading, 0); return; }
        if (spray_gen != gen) {
            spray_gen = gen; nat_spray_list(&peer);
            if (!g_nat_spray) return;
            say("match: NAT spread: the opponent's router is HARD, this one is not: short-lived openers toward %d of its possible ports for %d s", g_nat_nspray, NAT_SPREAD_MS / 1000);
        }
        InterlockedExchange(&g_nat_spreading, 1);
        if (!g_nat_spray || t - last_spray < 100) return;
        last_spray = t;
        uint8_t o[8];
        hdr(o, T_RB_DIRECT); s32(o + 4, g_ip);
        struct sockaddr_in to = at;
        int chunk = g_nat_nspray / 10 + 1;              /* (the whole list once a second) */
        for (int k = 0; k < chunk; k++) {
            to.sin_port = htons(g_nat_spray[g_nat_spray_at]);
            sendto(s, (const char *)o, sizeof o, 0, (const struct sockaddr *)&to, sizeof to);
            if (++g_nat_spray_at >= g_nat_nspray) g_nat_spray_at = 0;
        }
        return;
    }
    if (me_hard && (peer_set || since > 3000)) {        /* the HARD side (an older opponent never says: after 3 s anyway) */
        if (since > NAT_SPREAD_MS + 3000 || (g_rbf_live && g_rbf_last_rx && t - (uint64_t)g_rbf_last_rx < RBD_STALE_MS)) return;
        nat_spares_open(me.kind == NAT_HARD_SEQ ? NAT_SPARES_SEQ : NAT_SPARES_RANDOM);
        if (since < 400 || t - last_hello < 200) return;      /* (the EASY side's openers first) */
        last_hello = t;
        uint8_t o[8];
        hdr(o, T_RB_DIRECT); s32(o + 4, g_ip);
        AcquireSRWLockShared(&g_nat_sp_lock);
        for (int i = 0; i < g_nat_nsp; i++) if (g_nat_sp[i] != INVALID_SOCKET) sendto(g_nat_sp[i], (const char *)o, sizeof o, 0, (const struct sockaddr *)&at, sizeof at);
        ReleaseSRWLockShared(&g_nat_sp_lock);
    }
}

/* (2026-11-27) THE RELAY. A match that no direct path carries went through the lobby at Queretaro: ~90 ms from Honduras each
 * way, ~200 ms between two players there. A relay closer to them (online_relay = host:port, SSBU_ONLINE_RELAY;
 * tools/net/ssbu_relay_v2.py, docs/RELAY.md) carries the rollback messages instead when it is the shorter way for BOTH players: each game measures its
 * round trip to the relay (RLY_PING every 2 s) and to the lobby (PING), the NAT message tells the opponent's, and the
 * relay is used when (mine + the opponent's) through it is at least RELAY_GAIN_MS shorter than through the lobby; both
 * games decide alike. 1 message in 30 still goes through the lobby (the room sees the match). Wire (UDP, big-endian):
 *   60 RLY_PING  client: time u64                     61 RLY_PONG relay: time u64
 *   62 RLY_REG   client: lobby ip u32, mine u32, the opponent's u32   (every second while used: the relay notes this sender)
 *   63 RLY_DATA  both:   lobby ip u32, from u32, to u32, rollback message   (the relay passes it to the "to" player's sender)
 * The relay knows nothing else: it pairs the senders of one (lobby, a, b) and drops what it cannot pair. */
#define T_RLY_PING 60
#define T_RLY_PONG 61
#define T_RLY_REG 62
#define T_RLY_DATA 63
#define RELAY_GAIN_MS 15
int net_rb_direct(void);
static struct sockaddr_in g_relay;                      /* sin_port 0 = no relay (not set, or not found) */
static volatile LONG g_relay_rtt_ms = -1, g_relay_used;
static volatile LONG64 g_relay_last_pong, g_relay_tx, g_relay_rx;
int relay_rtt(void) { return g_relay.sin_port && g_relay_last_pong && ms_now() - (uint64_t)g_relay_last_pong < 6000 ? g_relay_rtt_ms : -1; }
static DWORD WINAPI relay_lookup_thread(LPVOID u) {
    (void)u;
    struct sockaddr_in a;
    if (lookup(g_relay_name, 39600, &a)) { char t[24]; g_relay = a; say("relay: %s = %s (used when it is the shorter way for both players of a match)", g_relay_name, at_text(&a, t)); }
    else say("relay: %s not found: matches without a direct path go through the lobby", g_relay_name);
    return 0;
}
static int relay_from(const struct sockaddr_in *from) { return g_relay.sin_port && same_at(from, &g_relay); }
/* (2026-12-02, owner: "nunca se tienen que ir por queretaro: es directa o es miami nada mas") a fight without a direct path
 * goes through the relay whenever it answers, shorter or not than the lobby; the lobby carries it only while the relay does
 * not answer (or the opponent is not there yet: relay_send), and 1 message in 30 as before (the room sees the fight) */
static int relay_better(void) { return relay_rtt() >= 0; }
int net_relay_path_rtt_ms(void) {                       /* (2026-12-02) the round trip of a fight through the relay: both games' to it; -1 = not known */
    int a = relay_rtt(), b = g_peer_relay_rtt;
    return a >= 0 && b >= 0 ? a + b : -1;
}
/* (2026-12-09, owner: "como podemos hacer para que me ponga en relay por miami cuando sea necesario?" and "que este cambio sea
 * solo para mi ahorita") only in a match of the owner's (net_session.c RB_OWNER_NAME, rbn_owner_match): both games ping the
 * relay and register there for the whole match, not only without a direct path. The owner's game alone decides
 * (net_session.c opp_path_learn: the direct path jittered in the last match against this opponent): it sends through the
 * relay (net_relay_prefer for that pairing); the other game follows while the owner's messages come through it
 * (g_relay_follow). Both still send 1 message in 30 the direct way, so the direct path stays open and is there to go back to.
 * Any other match: as before (the relay only without a direct path). */
static volatile LONG64 g_relay_data_rx_ms;             /* (2026-12-02) when the opponent's last message came through the relay */
static volatile LONG g_relay_pref_peer, g_relay_pref_on, g_relay_follow;
void net_relay_prefer(uint32_t peer, int on) { InterlockedExchange(&g_relay_pref_peer, (LONG)peer); InterlockedExchange(&g_relay_pref_on, on ? 1 : 0); }
static int relay_pref_now(uint32_t mp) { return g_relay_pref_on && mp && (uint32_t)g_relay_pref_peer == mp; }
int net_relay_preferred(void) { return relay_pref_now(g_rb_match_peer) && relay_rtt() >= 0; }      /* net_session.c: the auto delay from its round trip */
static void relay_tick(uint64_t t) {                    /* (client thread, joined) */
    static uint64_t last_ping, last_reg;
    static int started;
    if (!g_relay_name[0]) return;
    if (!started) { started = 1; HANDLE th = CreateThread(NULL, 0, relay_lookup_thread, NULL, 0, NULL); if (th) CloseHandle(th); }
    if (!g_relay.sin_port) return;
    uint32_t mp = g_rb_match_peer;
    /* (2026-12-01, owner: "el de miami solo se conectaria si y solo si no conectan directo") the relay is not even pinged
     * while the match has a direct path, nor outside a match: only a rollback match whose direct path does not answer
     * (its start, before the path opens, or a path that stopped) pings it, at once and then every second. The pairing
     * too, until the first rollback message (at most 60 s): the NAT message (nat_tell, ~1 s after each pairing) tells the
     * opponent this game's round trip to the relay, and without it neither game would choose the relay */
    static int pinging;
    static uint32_t ping_mp; static uint64_t ping_pair_at; static int was_sending;
    int sending = g_rbd_first_tx != 0;
    if (mp != ping_mp || (was_sending && !sending)) ping_pair_at = t;     /* a new pairing (rbd_set clears the first send) */
    ping_mp = mp; was_sending = sending;
    int rbn_owner_match(void), rbn_i_am_owner(void);
    int own = mp && rbn_owner_match(), pref = relay_pref_now(mp);
    int follow = own && !rbn_i_am_owner() && g_relay_data_rx_ms && t - (uint64_t)g_relay_data_rx_ms < 1500;
    int want_ping = mp && (!rb_direct_both() || own) && (t - (uint64_t)g_rbd_last_tx < 2000 || (!sending && t - ping_pair_at < 60000));
    if (want_ping && (!pinging || t - last_ping >= 1000)) { uint8_t p[12]; hdr(p, T_RLY_PING); s64(p + 4, t); last_ping = t; tx(p, sizeof p, &g_relay); }
    pinging = want_ping;
    /* (2026-12-02, Lenzzz vs Hitboy at ~250 ms through Queretaro, the relay never used) the NAT message of the pairing went
     * out before the relay's first answer: the opponent was told "no round trip to the relay" and neither game chose it.
     * Now it is told again once this game knows its round trip, and every 5 s while the direct path does not answer */
    static uint32_t told_mp; static uint64_t told_at; static int told_rr;
    if (want_ping && relay_rtt() >= 0 && (told_mp != mp || told_rr < 0 || t - told_at >= 5000)) {
        nat_tell(mp); told_mp = mp; told_at = t; told_rr = relay_rtt();
    } else if (told_mp != mp) { told_mp = mp; told_rr = -1; told_at = t; }
    int use = mp && (!rb_direct_both() || pref || follow) && relay_better() && t - (uint64_t)g_rbd_last_tx < 2000;
    if (follow != (int)g_relay_follow) {
        InterlockedExchange(&g_relay_follow, follow);
        say(follow ? "relay: the owner's game sends this match through the relay: this game too" : "relay: the owner's messages no longer come through the relay: this game sends the usual way");
    }
    if (use != (int)g_relay_used) {
        InterlockedExchange(&g_relay_used, use);
        say(use ? "relay: the match goes through the relay %s (round trips: relay %d + %d ms, lobby %d + %d ms)" : "relay: the match no longer goes through the relay %s (%d + %d / %d + %d ms)",
            g_relay_name, relay_rtt(), (int)g_peer_relay_rtt, (int)g_ping, (int)g_peer_lobby_rtt);
    }
    if ((use || (own && want_ping)) && t - last_reg >= 1000) {      /* (an owner's match: registered all along, see above) */
        uint8_t p[16]; hdr(p, T_RLY_REG); s32(p + 4, ntohl(g_lobby.sin_addr.s_addr)); s32(p + 8, g_ip); s32(p + 12, mp);
        last_reg = t; tx(p, sizeof p, &g_relay);
    }
}
static int relay_send(uint32_t dst, const void *msg, int n) {  /* 1 = sent through the relay AND the opponent is there */
    if (!g_relay_used || !g_relay.sin_port || dst != g_rb_match_peer || n > 1400) return 0;
    uint8_t b[1500];
    hdr(b, T_RLY_DATA); s32(b + 4, ntohl(g_lobby.sin_addr.s_addr)); s32(b + 8, g_ip); s32(b + 12, dst);
    memcpy(b + 16, msg, (size_t)n);
    tx(b, 16 + n, &g_relay); InterlockedIncrement64(&g_relay_tx);
    /* (2026-12-02) only once the opponent's messages come through the relay too (it registered there): until then the lobby
     * carries every message as well. Before, a game that chose the relay alone sent 29 of 30 messages where nobody took them */
    return g_relay_data_rx_ms && ms_now() - (uint64_t)g_relay_data_rx_ms < 1500;
}
static void relay_rx(const uint8_t *b, int n) {         /* (client thread) a datagram of the relay */
    if (b[3] == T_RLY_PONG && n >= 12) { uint64_t t = ms_now(), sent = g64(b + 4); if (sent <= t) { InterlockedExchange(&g_relay_rtt_ms, (LONG)(t - sent)); InterlockedExchange64(&g_relay_last_pong, (LONG64)t); } return; }
    if (b[3] != T_RLY_DATA || n <= 16 || !g_joined) return;
    uint32_t from = g32(b + 8), to = g32(b + 12);
    if (to != g_ip || !from || from != g_rb_match_peer) return;
    InterlockedIncrement64(&g_relay_rx); InterlockedExchange64(&g_relay_data_rx_ms, (LONG64)ms_now());
    g_rb_peer = from;
    rbn_rx_one(b + 16, n - 16);
}
int net_relay_in_use(void) { return g_relay_used && g_relay_data_rx_ms && ms_now() - (uint64_t)g_relay_data_rx_ms < 1500; }      /* (2026-12-09) net_session.c opp_path_learn */

/* (2026-12-02, Kaine vs Porky at 200 ms through the relay when they are ~20 ms apart) a provider that hands out its public
 * addresses from a pool: Kaine's router went out as 154.12.109.158 to the lobby and as .157 to the other servers, so the
 * opponent dropped its direct messages (not from the address the lobby gave). A message of the opponent (its lobby address
 * inside) from a neighbour of the given address (the same /24) is taken, and the answers go where it came from. */
static int same_net24(uint32_t a, uint32_t b) { return (ntohl(a) >> 8) == (ntohl(b) >> 8); }
static void rbd_rx(const uint8_t *b, int n, const struct sockaddr_in *from) {      /* (client thread) RB_DIRECT */
    if (n <= 8 || !g_joined) return;
    AcquireSRWLockShared(&g_rbd_lock);
    int ok = g_rbd_at.sin_port && from->sin_addr.s_addr == g_rbd_at.sin_addr.s_addr && g32(b + 4) == g_rbd_peer && g_rbd_peer == g_rb_match_peer;
    int moved = !ok && g_rbd_at.sin_port && same_net24(from->sin_addr.s_addr, g_rbd_at.sin_addr.s_addr) && g32(b + 4) == g_rbd_peer && g_rbd_peer == g_rb_match_peer;
    ReleaseSRWLockShared(&g_rbd_lock);
    if (moved) {
        char a1[16], a2[16];
        AcquireSRWLockExclusive(&g_rbd_lock);
        say("match: the opponent's direct messages come from %s:%u, not %s:%u (its provider has several addresses): the answers go there now",
            ip_text(ntohl(from->sin_addr.s_addr), a1), ntohs(from->sin_port), ip_text(ntohl(g_rbd_at.sin_addr.s_addr), a2), ntohs(g_rbd_at.sin_port));
        g_rbd_at = *from;
        ReleaseSRWLockExclusive(&g_rbd_lock);
        ok = 1;
    }
    if (!ok) return;
    InterlockedExchange64(&g_rbd_last_rx, (LONG64)ms_now()); InterlockedExchange64(&g_rbm_last_rx, (LONG64)ms_now()); InterlockedIncrement64(&g_rbd_rx);
    if (!g_rbm_ever) InterlockedExchange(&g_rbm_ever, 1);
    if (!g_rbd_said) { InterlockedExchange(&g_rbd_said, 1); InterlockedIncrement(&g_rbd_gen); char a[16]; say("match: DIRECT connection with the opponent (%s): the match no longer goes through the lobby", ip_text(ntohl(from->sin_addr.s_addr), a)); }
    g_rb_peer = g32(b + 4);
    rbn_rx_one(b + 8, n - 8);
}
int net_rb_direct(void) { return g_rbd_last_rx && ms_now() - (uint64_t)g_rbd_last_rx < RBD_STALE_MS; }
/* the direct path works BOTH ways: this game hears it, and the opponent does not show that it does not (g_rbd_deaf_mp) */
static int rb_direct_both(void) { uint32_t mp = g_rb_match_peer; return net_rb_direct() && !(mp && g_rbd_deaf_mp == mp); }
static void rbd_deaf_count(uint32_t src) {              /* (client thread) an opponent's rollback message came through the lobby */
    static uint64_t win; static int n, streak; static uint32_t win_mp;
    uint64_t t = ms_now();
    uint32_t mp = g_rb_match_peer;
    if (!mp || src != mp || g_rbd_deaf_mp == mp) return;
    if (win_mp != mp) { win_mp = mp; win = t; n = 0; streak = 0; }
    if (t - win >= 1000) {
        streak = (n >= RBD_DEAF_RATE && net_rb_direct()) ? streak + 1 : 0;
        win = t; n = 0;
        if (streak >= RBD_DEAF_SECS) {
            InterlockedExchange((volatile LONG *)&g_rbd_deaf_mp, (LONG)mp);
            say("match: the opponent does not hear this game's direct messages (all of its messages come through the lobby): "
                "this game's go through the relay too");
        }
    }
    n++;
}
int net_rb_direct_gen(void) { return (int)g_rbd_gen; }
int net_direct_allowed(void) { return g_direct; }      /* online_direct (net_session.c: how long the auto delay waits for the direct path) */    /* 1 = the match goes player to player now */
int net_rb_send(const void *p, int n) {
    if (!net_rb_ready() || n <= 0 || n > 1400) return 0;
    uint32_t dst = nnldn_other_ip(), room = dst;
    if (!dst) dst = g_rb_match_peer;                    /* (R3 net3) the opponent the lobby found for this rollback match */
    if (!dst) dst = g_rb_peer;
    if (!dst && g_mode == NET_MODE_LOBBY && !_stricmp(g_code, "public")) { InterlockedIncrement(&g_rb_nodst); return 0; }
    if (dst && dst != g_rb_dst_said) { char a[16]; g_rb_dst_said = dst; printf("[rbnet] rollback messages go to %s (%s)\n", ip_text(dst, a), room ? "the other player of this Local Wireless room" : dst == g_rb_match_peer ? "the opponent the lobby found" : "the game that wrote to this one"); fflush(stdout); }
    uint8_t b[1500];
    /* (2026-12-09) an owner's match sent through the relay on purpose (relay_tick): the relay first, 1 in 30 the direct way too */
    if (dst && !room && dst == g_rb_match_peer && (g_relay_follow || relay_pref_now(dst)) && relay_send(dst, p, n)) {
        static unsigned rf;
        if (++rf % 30) return 1;
    }
    if (dst && !room && dst == g_rb_match_peer) {       /* (direct) straight to the opponent */
        struct sockaddr_in at; uint32_t peer;
        AcquireSRWLockShared(&g_rbd_lock); at = g_rbd_at; peer = g_rbd_peer; ReleaseSRWLockShared(&g_rbd_lock);
        if (at.sin_port && peer == dst) {
            hdr(b, T_RB_DIRECT); s32(b + 4, g_ip); memcpy(b + 8, p, (size_t)n);
            /* (the second port, see RBF_WAIT_MS) the path that answers carries the match; the other one gets 1 message in
             * 30 (it may open later, and its router entry stays); neither answers: both */
            uint64_t tn = ms_now();
            if (!g_rbd_first_tx) InterlockedExchange64(&g_rbd_first_tx, (LONG64)tn);
            InterlockedExchange64(&g_rbd_last_tx, (LONG64)tn);
            int main_ok = g_rbm_last_rx && tn - (uint64_t)g_rbm_last_rx < RBD_STALE_MS, fresh_ok = g_rbf_last_rx && tn - (uint64_t)g_rbf_last_rx < RBD_STALE_MS;
            static unsigned alt; int turn = ++alt % 30 == 0, on_main = main_ok || !fresh_ok || turn;
            if (on_main) { tx(b, 8 + n, &at); InterlockedIncrement64(&g_rbd_tx); }
            if (!main_ok || turn) {
                AcquireSRWLockShared(&g_rbd_lock);
                if (g_rbf_live && g_rbf_sock != INVALID_SOCKET && g_rbf_at.sin_port && g_rbd_peer == dst) {
                    sendto(g_rbf_sock, (const char *)b, 8 + n, 0, (const struct sockaddr *)&g_rbf_at, sizeof g_rbf_at);
                    InterlockedIncrement64(&g_rbf_tx); if (!on_main) InterlockedIncrement64(&g_rbd_tx);
                }
                ReleaseSRWLockShared(&g_rbd_lock);
            }
            static unsigned keep;                       /* (the other way works too: the lobby is not needed; 1 in 30 still goes through it, so the */
            if (rb_direct_both() && ++keep % 30) return 1;   /* room sees the match being played: net_minilobby.c rb_seen / ml_arena_playing) */
        }
    }
    if (relay_send(dst, p, n)) {                        /* (2026-11-27) the relay is the shorter way: 1 in 30 still through the lobby */
        static unsigned rk;
        if (++rk % 30) return 1;
    }
    hdr(b, T_RB); s64(b + 4, g_cookie); s32(b + 12, dst);
    memcpy(b + 16, p, (size_t)n);
    tx(b, 16 + n, &g_lobby); InterlockedIncrement64(&g_rbl_tx);
    return 1;
}

/* (2026-11-02) spectators of a Battle Arena (lobby 1.7, net_session.c rbs_*): the arena's members (its fighters and the
 * members whose seat does not fight) form a group in the lobby, keyed by the arena's gathering id; a message to the group
 * goes to every other member of it, always through the lobby (one message, several receivers):
 *   client -> lobby: 'S' 'U' 1 27 | cookie u64 | key u64 (the arena; 0 = leave the group) | message
 *   lobby -> client: 'S' 'U' 1 27 | source u32 | message
 * An older lobby drops type 27: nobody hears the spectators and every member's game plays the match with its own netcode. */
#define T_RB_GROUP 27
void rbs_rx(uint32_t src, const uint8_t *p, int n);    /* net_session.c */
int net_rbg_send(uint64_t key, const void *p, int n) {
    if (!net_rb_ready() || n < 0 || n > 1400) return 0;
    uint8_t b[1500];
    hdr(b, T_RB_GROUP); s64(b + 4, g_cookie); s64(b + 12, key);
    if (n) memcpy(b + 20, p, (size_t)n);
    tx(b, 20 + n, &g_lobby);
    return 1;
}

/* ladder (lobby 1.5): the result of a rollback match (ladder_report.c), sent every 2 s until the lobby acknowledges it
 * (RESULT_ACK) or LD_TRIES times (an older lobby, or the in-game lobbies of HOST / LAN / JOIN: no ladder there).
 *   22 RESULT     client: cookie u64, match seed u64, the other player's address u32, slot u8, rule kind u8, stocks of the
 *                         rule u8, flags u8, stage u32, chara u64 x 2, stocks left u8 x 2, damage (tenths) u16 x 2, frames u32,
 *                         desyncs u32
 *   23 RESULT_ACK lobby:  match seed u64, outcome u8 (0 waiting for the other game, 1 counted, 2 draw, 3 disputed, 4 not
 *                         ranked), rating u16, RD u16, wins u16, losses u16, place u16, set score (mine u8, the other's u8) */
#define T_RESULT 22
#define T_RESULT_ACK 23
#define LD_TRIES 30
static uint8_t g_ld_res[62];
static volatile LONG g_ld_res_left;                     /* sends left (0: nothing to send) */
static uint64_t g_ld_res_seed, g_ld_res_tx;
void net_ladder_result(const NetLadderResult *r) {
    uint32_t dst = nnldn_other_ip();
    if (!dst) dst = g_rb_match_peer;
    if (!dst) dst = g_rb_peer;
    /* (2026-11-08) not gated on the ladder's identity (g_ld_on): the lobby counts the score and the arena from this too */
    if (!net_rb_ready() || !dst || !r->seed) {
        say("ladder: result not sent (%s, the other game's address %s)", !net_rb_ready() ? "not on the lobby's rollback link" : "no address", dst ? "known" : "unknown");
        return;
    }
    uint8_t *p = g_ld_res;
    InterlockedExchange(&g_ld_res_left, 0);
    hdr(p, T_RESULT); s64(p + 4, g_cookie); s64(p + 12, r->seed); s32(p + 20, dst);
    p[24] = (uint8_t)r->slot; p[25] = (uint8_t)r->rule_kind; p[26] = (uint8_t)r->stock; p[27] = (uint8_t)r->flags;
    s32(p + 28, r->stage); s64(p + 32, r->chara[0]); s64(p + 40, r->chara[1]);
    p[48] = (uint8_t)r->stocks[0]; p[49] = (uint8_t)r->stocks[1]; s16(p + 50, (uint16_t)r->dmg10[0]); s16(p + 52, (uint16_t)r->dmg10[1]);
    s32(p + 54, r->frames); s32(p + 58, r->desyncs);
    g_ld_res_seed = r->seed; g_ld_res_tx = 0;
    AcquireSRWLockExclusive(&g_ld_lock); g_ld.last_outcome = -1; g_ld.set_mine = g_ld.set_theirs = 0; ReleaseSRWLockExclusive(&g_ld_lock);
    InterlockedExchange(&g_ld_res_left, LD_TRIES);
    say("ladder: result of match %016llx sent: player %d, stocks %d / %d, damage %.1f / %.1f%%, %u frames, %u desyncs, flags %d", (unsigned long long)r->seed, r->slot + 1,
        r->stocks[0], r->stocks[1], r->dmg10[0] / 10.0, r->dmg10[1] / 10.0, r->frames, r->desyncs, r->flags);
}
static void ladder_tick(uint64_t t) {                   /* (client thread, joined) */
    if (g_ld_res_left <= 0 || t - g_ld_res_tx < 2000) return;
    s64(g_ld_res + 4, g_cookie);                        /* (joined again since: the new cookie) */
    tx(g_ld_res, sizeof g_ld_res, &g_lobby);
    g_ld_res_tx = t;
    if (InterlockedDecrement(&g_ld_res_left) == 0) say("ladder: no answer to the result (an older lobby, or no ladder there)");
}
static void ladder_ack(const uint8_t *p, int n) {       /* (client thread) a RESULT_ACK body */
    if (n < 9 + 10 + 2 || g64(p) != g_ld_res_seed) return;
    static const char *const out[] = {"waiting for the other game's result", "counted", "a draw (not counted)", "disputed (not counted)", "not ranked"};
    int o = p[8] <= 4 ? p[8] : 4;
    InterlockedExchange(&g_ld_res_left, 0);
    AcquireSRWLockExclusive(&g_ld_lock);
    int was = g_ld.last_outcome;
    g_ld.last_outcome = o;
    if (g_ld.state == NET_LADDER_RANKED) ladder_numbers(p + 9);
    g_ld.set_mine = p[19]; g_ld.set_theirs = p[20];
    /* (2026-12-01) then the 'R''K' block and, once the game is settled, 'G''M' + rank before u8 + rank after u8 + rating
     * change i16 + weight u8 (percent) + why u8 (NET_WHY_*) + the opponent's name[32]: the game's outcome for this player */
    int k = 21 + ladder_rank(p + 21, n - 21), gm = 0;
    if (n >= k + 2 + 6 + 32 && p[k] == 'G' && p[k + 1] == 'M') {
        const uint8_t *q = p + k + 2;
        gm = 1;
        g_ld.game_seq++;
        g_ld.game_rank_before = q[0]; g_ld.game_rank = q[1]; g_ld.game_delta = (int16_t)g16(q + 2); g_ld.game_weight = q[4]; g_ld.game_why = q[5];
        for (int i = 0; i < 32; i++) g_ld.game_opp[i] = q[6 + i] && q[6 + i] < 0x20 ? '?' : (char)q[6 + i];
        g_ld.game_opp[32] = 0;
    }
    int rb = g_ld.game_rank_before, ra = g_ld.game_rank, d = g_ld.game_delta, why = g_ld.game_why;
    ReleaseSRWLockExclusive(&g_ld_lock);
    if (was != o) say("ladder: match %016llx: %s; set %d-%d", (unsigned long long)g64(p), out[o], p[19], p[20]);
    if (gm) say("ranked: match %016llx: rank %d -> %d, rating %+d, why %d", (unsigned long long)g64(p), rb, ra, d, why);
}
/* (2026-12-09) the leaver's warning (tools/net/ssbu_lobby.py LEFT_NOTICE / LEFT_SEEN):
 *   49 LEFT_NOTICE lobby: game id u32, kind u8, rating change i16, when u32 (unix s), rating now u16, the opponent's name[32]
 *   50 LEFT_SEEN   game:  cookie u64, game id u32 (the warning was shown: the lobby stops sending it)
 * The lobby sends it every 5 s until LEFT_SEEN; the games already shown are kept here so a late copy is not shown again. */
#define T_LEFT_NOTICE 49
#define T_LEFT_SEEN 50
static NetLeftNotice g_left;                            /* (g_ld_lock) gid 0: none waiting */
static unsigned g_left_done[8];                         /* (g_ld_lock) the last ones shown */
static void left_notice_rx(const uint8_t *p, int n) {   /* (client thread) a LEFT_NOTICE body */
    if (n < 13 + 32) return;
    unsigned gid = g32(p);
    AcquireSRWLockExclusive(&g_ld_lock);
    int done = !gid;
    for (int i = 0; i < 8; i++) if (g_left_done[i] == gid) done = 1;
    if (!done && g_left.gid != gid) {
        memset(&g_left, 0, sizeof g_left);
        g_left.gid = gid; g_left.kind = p[4]; g_left.delta = (int16_t)g16(p + 5); g_left.at = g32(p + 7); g_left.rating = g16(p + 11);
        for (int i = 0; i < 32; i++) g_left.opp[i] = p[13 + i] && p[13 + i] < 0x20 ? '?' : (char)p[13 + i];
        say("ranked: game %u lost by leaving (kind %d, rating %+d, against %s): the warning is shown", gid, g_left.kind, g_left.delta, g_left.opp);
    }
    ReleaseSRWLockExclusive(&g_ld_lock);
}
int net_left_notice_get(NetLeftNotice *o) {
    AcquireSRWLockShared(&g_ld_lock); *o = g_left; ReleaseSRWLockShared(&g_ld_lock);
    return o->gid != 0;
}
void net_left_notice_seen(unsigned gid) {               /* (any thread) */
    static int k;
    AcquireSRWLockExclusive(&g_ld_lock);
    g_left_done[k++ & 7] = gid;
    if (g_left.gid == gid) g_left.gid = 0;
    ReleaseSRWLockExclusive(&g_ld_lock);
    if (!g_joined) return;
    uint8_t p[16];
    hdr(p, T_LEFT_SEEN); s64(p + 4, g_cookie); s32(p + 12, gid);
    for (int i = 0; i < 2; i++) tx_now(p, sizeof p, &g_lobby);      /* (tx_now: this is not the client thread) */
    say("ranked: the warning of game %u was shown", gid);
}
/* (2026-12-09) 51 CRASHED game: cookie u64, kind u8 (1 a crash, 2 a fight left for a game error): see net_crash_notice */
#define T_CRASHED 51
void net_crash_notice(int kind) {
    if (!g_joined) return;
    uint8_t p[13];
    hdr(p, T_CRASHED); s64(p + 4, g_cookie); p[12] = (uint8_t)kind;
    for (int i = 0; i < 3; i++) tx_now(p, sizeof p, &g_lobby);
    printf("[net] the lobby was told this game is ending in an error (kind %d)\n", kind); fflush(stdout);
}
/* (2026-11-07, lobby 1.8) the score over online fights: the lobby counts each player's wins and losses of the session (per
 * ladder id or name: the port and the lobby name of a match do not matter) and tells both fighters at the start of their
 * match and after each counted result.
 *   28 SCORE      lobby:  the other fighter's address u32, wins u16, losses u16 (this player), wins u16, losses u16 (the other),
 *                         name[32] (this player), name[32] (the other)
 * An older lobby never sends it: no score is shown. */
#define T_SCORE 28
static uint32_t g_score_peer;                           /* (g_ld_lock) the fighter the last SCORE was about */
static int g_score_w[2], g_score_l[2], g_score_rank[2];
static char g_score_name[2][33];
static void score_rx(const uint8_t *p, int n) {         /* (client thread) a SCORE body */
    if (n < 12) return;
    uint32_t peer = g32(p);
    int w0 = p[4] << 8 | p[5], l0 = p[6] << 8 | p[7], w1 = p[8] << 8 | p[9], l1 = p[10] << 8 | p[11];
    AcquireSRWLockExclusive(&g_ld_lock);
    int same = peer == g_score_peer && w0 == g_score_w[0] && l0 == g_score_l[0] && w1 == g_score_w[1] && l1 == g_score_l[1];
    g_score_peer = peer; g_score_w[0] = w0; g_score_l[0] = l0; g_score_w[1] = w1; g_score_l[1] = l1;
    for (int k = 0; k < 2; k++) { g_score_name[k][0] = 0; if (n >= 12 + 64) { memcpy(g_score_name[k], p + 12 + 32 * k, 32); g_score_name[k][32] = 0; } }
    for (int k = 0; k < 2; k++) g_score_rank[k] = n >= 12 + 64 + 2 ? p[12 + 64 + k] : 0;      /* (2026-12-01) the two ranks */
    ReleaseSRWLockExclusive(&g_ld_lock);
    if (!same) { char a[16]; say("score: %s %d won / %d lost, %s (%s) %d won / %d lost (in this room)", g_score_name[0][0] ? g_score_name[0] : "this player", w0, l0, g_score_name[1][0] ? g_score_name[1] : "the other", ip_text(peer, a), w1, l1); }
}
/* (2026-11-22) the Battle Arena's table:
 *   43 ROOM_SCORE lobby:  the arena u32, rows u8, then per row name[32], wins u16, losses u16, flags u8 (1 = this player)
 * An older lobby never sends it: no table is shown. */
#define T_ROOM_SCORE 43
static NetRoomScore g_room_score;                       /* (g_ld_lock) */
static uint64_t g_room_score_at;
static void room_score_rx(const uint8_t *p, int n) {    /* (client thread) a ROOM_SCORE body */
    if (n < 5) return;
    NetRoomScore t; memset(&t, 0, sizeof t);
    t.gid = g32(p); t.n = p[4] > 16 ? 16 : p[4];
    if (n < 5 + 37 * t.n) return;
    for (int i = 0; i < t.n; i++) { const uint8_t *r = p + 5 + 37 * i; memcpy(t.row[i].name, r, 32); t.row[i].w = r[32] << 8 | r[33]; t.row[i].l = r[34] << 8 | r[35]; t.row[i].me = r[36] & 1; t.row[i].rank = r[36] >> 1 & 31; }
    {   const uint8_t *q = p + 5 + 37 * t.n;            /* (2026-12-01, lobby 2.0) "RT" + a rating u16 per row (0: no rank yet) */
        if (n >= 5 + 37 * t.n + 2 + 2 * t.n && q[0] == 'R' && q[1] == 'T')
            for (int i = 0; i < t.n; i++) t.row[i].rating = q[2 + 2 * i] << 8 | q[3 + 2 * i]; }
    AcquireSRWLockExclusive(&g_ld_lock);
    int was = g_room_score.gid != t.gid || g_room_score.n != t.n;
    g_room_score = t; g_room_score_at = ms_now();
    ReleaseSRWLockExclusive(&g_ld_lock);
    if (was) say("score: the table of arena %u: %d player(s)", t.gid, t.n);
}
void net_room_score_get(NetRoomScore *o) {
    AcquireSRWLockShared(&g_ld_lock);
    *o = g_room_score;
    uint64_t age = g_room_score_at ? ms_now() - g_room_score_at : 1000000;
    o->age_ms = age > 1000000 ? 1000000 : (int)age;
    ReleaseSRWLockShared(&g_ld_lock);
}
/* (2026-12-01) the open Battle Arenas of the last PONG ("OA" block, lobby 2.0; net_stats.h) */
static NetOpenArenas g_oa; static uint64_t g_oa_at; static SRWLOCK g_oa_lock = SRWLOCK_INIT;
static void open_arenas_block(const uint8_t *b, int n) {
    if (n < 6 || b[0] != 'O' || b[1] != 'A') return;
    NetOpenArenas o; memset(&o, 0, sizeof o);
    o.known = 1; o.in_arena = b[2] & 1; o.waiting = b[3]; o.playing = b[4];
    int k = b[5], at = 6;
    for (int i = 0; i < k && o.n < 4 && at + 13 <= n; i++) {
        NetOpenArena *a = &o.a[o.n];
        int ln = b[at + 12];
        if (at + 13 + ln > n) break;
        a->gid = g32(b + at); memcpy(a->code, b + at + 4, 5); a->code[5] = 0;
        a->rank = b[at + 9]; a->waited_s = g16(b + at + 10);
        if (ln > 32) ln = 32;
        memcpy(a->name, b + at + 13, (size_t)ln); a->name[ln] = 0;
        for (char *q = a->name; *q; q++) if ((unsigned char)*q < 0x20) *q = '?';      /* (a name from the network: no control characters) */
        for (char *q = a->code; *q; q++) if (*q < '0' || *q > 'Z') *q = '?';
        at += 13 + b[at + 12]; o.n++;
    }
    AcquireSRWLockExclusive(&g_oa_lock); g_oa = o; g_oa_at = ms_now(); ReleaseSRWLockExclusive(&g_oa_lock);
}
void net_open_arenas_get(NetOpenArenas *o) {
    AcquireSRWLockShared(&g_oa_lock);
    *o = g_oa;
    o->age_ms = g_oa_at ? (int)(ms_now() - g_oa_at) : 1 << 30;
    ReleaseSRWLockShared(&g_oa_lock);
    if (o->age_ms > 15000) o->known = 0;        /* (the lobby went quiet: nothing current to show) */
}
void net_ladder_get(NetLadder *o) {
    AcquireSRWLockShared(&g_ld_lock);
    *o = g_ld;
    o->score_on = g_score_peer && g_score_peer == g_rb_match_peer;
    for (int k = 0; k < 2; k++) { o->score_w[k] = g_score_w[k]; o->score_l[k] = g_score_l[k]; o->score_rank[k] = g_score_rank[k]; memcpy(o->score_name[k], g_score_name[k], sizeof o->score_name[k]); }
    ReleaseSRWLockShared(&g_ld_lock);
    if (g_cfg <= 0) o->state = NET_LADDER_OFF;
}

/* ---------------------------------------------------------------- direct paths */
static void punch(Peer *q, int c, int ack, uint64_t word) {     /* (peers lock held) */
    uint8_t p[4 + 8 + 4 + 4 + 1 + 8];
    hdr(p, T_PUNCH);
    s64(p + 4, q->secret);
    s32(p + 12, g_ip);
    s32(p + 16, q->ip);
    p[20] = (uint8_t)ack;
    s64(p + 21, word);
    tx(p, sizeof p, &q->cand[c].at);
}
static void hello(Peer *q, int c, uint64_t t) {
    Cand *k = &q->cand[c];
    k->prev = k->hello; k->prev_at = k->hello_at;
    k->hello = rnd64() | 1; k->hello_at = t;
    punch(q, c, 0, k->hello);
}

static void read_peers(const uint8_t *p, int n) {               /* PEERS body */
    if (n < 5) return;
    uint32_t version = g32(p);
    int count = p[4];
    if ((int32_t)(version - g_peers_version) <= 0 || count > MAX_PEERS || 5 + count * PEER_LEN > n) return;
    uint64_t t = ms_now();
    Peer next[MAX_PEERS];
    char lines[MAX_PEERS][120];
    int nl = 0;
    memset(next, 0, sizeof next);
    AcquireSRWLockExclusive(&g_peers_lock);
    for (int i = 0; i < count; i++) {
        const uint8_t *e = p + 5 + i * PEER_LEN, *a = e + 4 + NAME_LEN;
        Peer *q = &next[i];
        q->ip = g32(e);
        for (int k = 0; k < NAME_LEN; k++) q->name[k] = e[4 + k] && e[4 + k] < 0x20 ? '?' : (char)e[4 + k];
        q->secret = g64(a + 12);
        q->ncand = 1;
        q->cand[0].at.sin_family = AF_INET;
        q->cand[0].at.sin_addr.s_addr = htonl(g32(a));
        q->cand[0].at.sin_port = htons(g16(a + 4));
        if (g32(a + 6) && g16(a + 10) && (g32(a + 6) != g32(a) || g16(a + 10) != g16(a + 4))) {
            q->cand[1].at.sin_family = AF_INET;
            q->cand[1].at.sin_addr.s_addr = htonl(g32(a + 6));
            q->cand[1].at.sin_port = htons(g16(a + 10));
            q->ncand = 2;
        }
        q->nlobby = q->ncand;
        const Peer *old = NULL;
        for (int j = 0; j < g_npeers && !old; j++) if (g_peers[j].ip == q->ip && g_peers[j].secret == q->secret) old = &g_peers[j];
        int same = old && old->nlobby == q->nlobby;
        for (int c = 0; same && c < q->nlobby; c++) same = same_at(&old->cand[c].at, &q->cand[c].at);
        if (same) {
            q->state = old->state; q->via = old->via; q->since = old->since; q->last_ack = old->last_ack; q->rtt = old->rtt;
            q->next_hello = old->next_hello; q->acks = old->acks; q->acks_window = old->acks_window;
            memcpy(q->cand, old->cand, sizeof q->cand);
            q->ncand = old->ncand;                    /* a learnt address (cand[2]) is kept */
        } else {
            char at[24];
            q->state = PS_PUNCHING;
            q->since = q->next_hello = t;
            if (nl < MAX_PEERS) snprintf(lines[nl++], sizeof lines[0], "%s (10.13.%u.%u) introduced at %s%s: punching", q->name,
                                         q->ip >> 8 & 255, q->ip & 255, at_text(&q->cand[0].at, at), q->ncand > 1 ? " (or its LAN address)" : "");
        }
    }
    memcpy(g_peers, next, sizeof next);
    g_npeers = count;
    g_peers_version = version;
    ReleaseSRWLockExclusive(&g_peers_lock);
    for (int i = 0; i < nl; i++) say("%s", lines[i]);
}

static void peers_tick(uint64_t t) {
    static uint64_t last_report;
    char lines[2 * MAX_PEERS][160];
    int nl = 0;
    AcquireSRWLockExclusive(&g_peers_lock);
    for (int i = 0; i < g_npeers; i++) {
        Peer *q = &g_peers[i];
        if (q->state == PS_DIRECT && t - q->last_ack >= FRESH_MS) {
            q->state = PS_RELAYED; q->since = t;
            snprintf(lines[nl++], sizeof lines[0], "direct path to %s went quiet: through the lobby", q->name);
        } else if (q->state == PS_PUNCHING && t - q->since >= PUNCH_FOR_MS) {
            q->state = PS_RELAYED;
            snprintf(lines[nl++], sizeof lines[0], "no direct path to %s (router or firewall): through the lobby", q->name);
        }
        if (t >= q->next_hello) {
            q->next_hello = t + (q->state == PS_PUNCHING ? 200 : q->state == PS_DIRECT || t - q->since < PUNCH_FOR_MS ? 400 : 5000);
            if (q->state == PS_DIRECT) hello(q, q->via, t);
            else for (int c = 0; c < q->ncand; c++) hello(q, c, t);
        }
    }
    if (g_log >= 1 && t - last_report >= 10000 && (g_out_relay || g_out_direct || g_in_relay || g_in_direct)) {
        last_report = t;
        snprintf(lines[nl++], sizeof lines[0], "traffic: out %lld relayed + %lld direct, in %lld relayed + %lld direct; %d peer(s)%s",
                 (long long)g_out_relay, (long long)g_out_direct, (long long)g_in_relay, (long long)g_in_direct, g_npeers,
                 g_npeers ? (fresh(&g_peers[0], t) ? ", first direct" : ", first relayed") : "");
    }
    ReleaseSRWLockExclusive(&g_peers_lock);
    for (int i = 0; i < nl; i++) say("%s", lines[i]);
}

/* (peers lock held) the introduced player whose secret this is, if it came from one of its addresses */
static Peer *peer_at(uint64_t secret, const struct sockaddr_in *from, int *cand) {
    for (int i = 0; i < g_npeers; i++) {
        if (g_peers[i].secret != secret) continue;
        for (int c = 0; c < g_peers[i].ncand; c++) if (same_at(&g_peers[i].cand[c].at, from)) { *cand = c; return &g_peers[i]; }
        return NULL;
    }
    return NULL;
}
/* (2026-11-11, a Linux friend: 176 ms through the lobby, "straight to the opponent sent 16853, received 0") a router that
 * gives every destination its own outside port (his game's UDP 39530 was 9454 toward the lobby): his punches reached the
 * other game from ANOTHER port than the lobby had announced, and were dropped here (peer_at knew only the announced one), and
 * the answers sent to the announced port never got through his router. Now a punch with the right secret, from the
 * player's own address and the public IP the lobby gave, but from a new port, makes that port a candidate (cand[2]): it is
 * answered there, and his router lets the answer in (it is the reply to his own packets). (peers lock held) */
static Peer *learn_cand(uint64_t secret, uint32_t from_ip, uint32_t to_ip, const struct sockaddr_in *from, int *cand) {
    for (int i = 0; i < g_npeers; i++) {
        Peer *q = &g_peers[i];
        if (q->secret != secret) continue;
        if (q->ip != from_ip || to_ip != g_ip || q->cand[0].at.sin_addr.s_addr != from->sin_addr.s_addr) return NULL;
        Cand *k = &q->cand[2];
        if (q->ncand == 3 && q->state == PS_DIRECT && q->via == 2) return NULL;     /* a working learnt port is not replaced */
        memset(k, 0, sizeof *k);
        k->at = *from;
        q->ncand = 3;
        *cand = 2;
        return q;
    }
    return NULL;
}

static void from_player(const uint8_t *p, int n, const struct sockaddr_in *from) {
    uint64_t t = ms_now();
    int c = 0;
    if (n < 12) return;
    uint64_t secret = g64(p + 4);
    if (p[3] == T_DIRECT && n >= 12 + 12) {
        const uint8_t *b = p + 12;
        uint32_t src = g32(b), dst = g32(b + 4);
        uint16_t sport = g16(b + 8), dport = g16(b + 10);
        int ok;
        AcquireSRWLockShared(&g_peers_lock);
        Peer *q = peer_at(secret, from, &c);
        ok = q && q->ip == src && (dst == g_ip || dst == VNET_BROADCAST || dst == 0xFFFFFFFFu) && sport != VNET_LDN_PORT && dport != VNET_LDN_PORT;
        ReleaseSRWLockShared(&g_peers_lock);
        if (ok && nnldn_has_node(src)) {
            InterlockedIncrement64(&g_in_direct);
            nnldn_deliver(src, sport, dst, dport, b + 12, (uint32_t)(n - 24));
        }
        return;
    }
    if (p[3] != T_PUNCH || n < 29) return;
    uint32_t from_ip = g32(p + 12), to_ip = g32(p + 16);
    int ack = p[20];
    uint64_t word = g64(p + 21);
    char line[160] = "", learnt[160] = "";
    AcquireSRWLockExclusive(&g_peers_lock);
    Peer *q = peer_at(secret, from, &c);
    if (!q && (q = learn_cand(secret, from_ip, to_ip, from, &c)) != NULL) {
        char at[24], was[24];
        snprintf(learnt, sizeof learnt, "%s: its punches come from %s, not %s (its router changes the port per destination): answered there", q->name, at_text(from, at), at_text(&q->cand[0].at, was));
    }
    if (q && q->ip == from_ip && to_ip == g_ip) {
        Cand *k = &q->cand[c];
        if (ack) {
            uint64_t asked = word == k->hello ? k->hello_at : word == k->prev ? k->prev_at : 0;
            if (word && asked && t - asked < 2000) {
                if (word == k->hello) k->hello = 0; else k->prev = 0;
                q->rtt = (int)(t - asked);
                q->last_ack = t;
                if (q->state != PS_DIRECT || (c == 1 && q->via == 0)) {
                    char at[24];
                    q->state = PS_DIRECT;
                    q->via = c;
                    snprintf(line, sizeof line, "%s: direct path via %s %s (%d ms)", q->name, c == 1 ? "LAN" : c == 2 ? "learnt" : "public", at_text(&k->at, at), q->rtt);
                }
            }
        } else {
            if (t - q->acks_window >= 1000) { q->acks_window = t; q->acks = 0; }
            if (q->acks++ < 10) {
                punch(q, c, 1, word);
                if (q->state != PS_DIRECT) hello(q, c, t);
            }
        }
    }
    ReleaseSRWLockExclusive(&g_peers_lock);
    if (learnt[0]) say("%s", learnt);
    if (line[0]) say("%s", line);
}

/* ---------------------------------------------------------------- sending */
void net_send(uint32_t src, uint16_t sport, uint32_t dst, uint16_t dport, const void *data, uint32_t len) {
    if (!g_joined || g_sock == INVALID_SOCKET || len > 65000) return;
    enum { HEAD_ROOM = 4 + 1 + 4 * MAX_PEERS };
    uint8_t stack[2048], *buf = HEAD_ROOM + 12 + len <= sizeof stack ? stack : malloc(HEAD_ROOM + 12 + len);
    if (!buf) return;
    uint8_t *body = buf + HEAD_ROOM, *h;
    s32(body, src); s32(body + 4, dst); s16(body + 8, sport); s16(body + 10, dport);
    memcpy(body + 12, data, len);
    int n = 12 + (int)len, bcast = dst == VNET_BROADCAST || dst == 0xFFFFFFFFu, nd = 0;
    struct { struct sockaddr_in at; uint64_t secret; uint32_t ip; } direct[MAX_PEERS];
    if (sport != VNET_LDN_PORT && dport != VNET_LDN_PORT) {
        uint64_t t = ms_now();
        AcquireSRWLockShared(&g_peers_lock);
        for (int i = 0; i < g_npeers; i++) {
            Peer *q = &g_peers[i];
            if (!bcast && q->ip != dst) continue;
            if (fresh(q, t)) { direct[nd].at = q->cand[q->via].at; direct[nd].secret = q->secret; direct[nd++].ip = q->ip; }
        }
        ReleaseSRWLockShared(&g_peers_lock);
    }
    for (int i = 0; i < nd; i++) {
        h = body - 12;
        hdr(h, T_DIRECT);
        s64(h + 4, direct[i].secret);
        tx(h, n + 12, &direct[i].at);
        InterlockedIncrement64(&g_out_direct);
    }
    if (!nd || bcast) {                         /* a broadcast also reaches the room's players not reached directly: the lobby sends it on */
        if (nd) {
            h = body - (5 + 4 * nd);
            hdr(h, T_BCAST);
            h[4] = (uint8_t)nd;
            for (int i = 0; i < nd; i++) s32(h + 5 + 4 * i, direct[i].ip);
        } else {
            h = body - 4;
            hdr(h, T_DATA);
        }
        tx(h, (int)(body - h) + n, &g_lobby);
        InterlockedIncrement64(&g_out_relay);
    }
    if (g_log >= 3) printf("[online] send %u bytes 10.13.%u.%u:%u -> %u.%u.%u.%u:%u (%d direct)\n", len, src >> 8 & 255, src & 255, sport,
                           dst >> 24, dst >> 16 & 255, dst >> 8 & 255, dst & 255, dport, nd);
    if (buf != stack) free(buf);
}

static volatile LONG64 g_rooms_wanted;                /* O1: when the room browser or the game's Rooms List last asked */
void net_list_rooms(uint32_t seq) {
    if (!g_joined) return;
    uint8_t p[17];
    hdr(p, T_LIST);
    s64(p + 4, g_cookie);
    s32(p + 12, seq);
    p[16] = (uint8_t)(g_list_other ? 1 : 0);        /* O1: also the rooms of other builds (an older lobby ignores the byte) */
    tx(p, sizeof p, &g_lobby);
    InterlockedExchange64(&g_rooms_wanted, (LONG64)ms_now());
}

/* ---------------------------------------------------------------- O1: the room browser (every room of this lobby code) */
void menu_popup(const char *title, const char *text);   /* menu.cpp (menu_stub.c: the log only) */
#define ROOMS_MAX 32
static SRWLOCK g_rooms_lock = SRWLOCK_INIT;
static NetRoom g_room_list[ROOMS_MAX], g_room_next[ROOMS_MAX];
static int g_nroom_list, g_nroom_next, g_rooms_answered;
static uint32_t g_rooms_seq;
static uint64_t g_rooms_sent, g_rooms_at;
static struct { uint32_t ip; char build[BUILD_LEN + 1]; } g_other[24];   /* the last game list's rooms of other builds */
static int g_nother;

static const char *build_version(const char *b, char *out, size_t n) {   /* "ssbu-recomp-ldn1-13.0.5+m..." -> "13.0.5" */
    const char *plus = strchr(b, '+'), *end = plus ? plus : b + strlen(b), *dash = end;
    while (dash > b && dash[-1] != '-') dash--;
    snprintf(out, n, "%.*s", (int)(end - dash), dash);
    return out;
}
static int build_base_len(const char *b) { const char *plus = strchr(b, '+'); return (int)(plus ? plus - b : (ptrdiff_t)strlen(b)); }
/* a mod-set block (count u8, count x (hash u32, length u8, name)) into entries; -1 if it is not one */
static int mods_read(const uint8_t *p, int n, ModEntry *out, int max) {
    if (n < 1 || p[0] > MODS_MAX) return -1;
    int count = p[0], k = 0, o = 1;
    for (int i = 0; i < count; i++) {
        if (o + 5 > n || p[o + 4] > MOD_NAME || o + 5 + p[o + 4] > n) return -1;
        if (k < max) {
            out[k].hash = g32(p + o);
            int l = p[o + 4];
            for (int c = 0; c < l; c++) out[k].name[c] = p[o + 5 + c] >= 0x20 && p[o + 5 + c] < 0x7f ? (char)p[o + 5 + c] : '?';
            out[k].name[l] = 0;
            k++;
        }
        o += 5 + p[o + 4];
    }
    return k;
}
static void list_join(char *out, size_t n, const char *what) {
    size_t t = strlen(out);
    snprintf(out + t, n - t, "%s%s", t ? ", " : "", what);
}
/* why this game cannot join a room of build b with mods m (known: the room's game named its mods); 0 = it can */
static int room_why(const char *b, int known, const ModEntry *m, int nm, char *out, size_t n) {
    out[0] = 0;
    if (!strcmp(b, g_build)) return 0;
    char theirs[24], mine[24];
    if (build_base_len(b) != build_base_len(g_build) || strncmp(b, g_build, (size_t)build_base_len(b))) {
        build_version(b, theirs, sizeof theirs); build_version(g_build, mine, sizeof mine);
        if (theirs[0] && mine[0] && strcmp(theirs, mine) && !strncmp(b, g_build, (size_t)(build_base_len(b) - (int)strlen(theirs))))
            snprintf(out, n, "Different version: this room is %s, you have %s", theirs, mine);
        else snprintf(out, n, "Different game build: this room is %.*s, you have %.*s", build_base_len(b), b, build_base_len(g_build), g_build);
        return 1;
    }
    if (!strchr(b, '+')) { known = 1; nm = 0; }      /* the room's game loads no mods */
    if (known < 0) { snprintf(out, n, "Different mods: this room uses another set of mods (F1 > Online names them)"); return 1; }
    if (!known) { snprintf(out, n, "Different mods: this room's game uses other mods (it is an older version that does not name them)"); return 1; }
    char missing[256] = "", other[256] = "", extra[256] = "";
    for (int i = 0; i < nm; i++) {
        int found = -1;
        for (int k = 0; k < g_nmods && found < 0; k++) if (!_stricmp(m[i].name, g_mods[k].name)) found = k;
        if (found < 0) list_join(missing, sizeof missing, m[i].name);
        else if (g_mods[found].hash != m[i].hash) list_join(other, sizeof other, m[i].name);
    }
    for (int k = 0; k < g_nmods; k++) {
        int found = 0;
        for (int i = 0; i < nm && !found; i++) found = !_stricmp(m[i].name, g_mods[k].name);
        if (!found) list_join(extra, sizeof extra, g_mods[k].name);
    }
    size_t t = 0;
    if (missing[0]) t += (size_t)snprintf(out + t, n - t, "MISSING: %s", missing);
    if (other[0] && t < n) t += (size_t)snprintf(out + t, n - t, "%sANOTHER COPY: %s (yours differs from the room's)", t ? "\n" : "", other);
    if (extra[0] && t < n) t += (size_t)snprintf(out + t, n - t, "%sNOT IN THIS ROOM: %s (turn them off to join)", t ? "\n" : "", extra);
    if (!t) snprintf(out, n, "Different mods (the same names, another set)");
    return 1;
}
static void rooms_ask(uint64_t t) {                 /* (client thread) */
    uint8_t p[16];
    hdr(p, T_ROOMS);
    s64(p + 4, g_cookie);
    s32(p + 12, ++g_rooms_seq);
    g_nroom_next = 0;
    tx(p, sizeof p, &g_lobby);
    g_rooms_sent = t;
}
static void rooms_info(const uint8_t *p, int n) {   /* (client thread) ROOM_INFO body */
    if (n < 4 + 4 + 3 + NAME_LEN + BUILD_LEN + 1 || g32(p) != g_rooms_seq || g_nroom_next >= ROOMS_MAX) return;
    NetRoom *r = &g_room_next[g_nroom_next];
    ModEntry m[MODS_MAX];
    memset(r, 0, sizeof *r);
    r->host = g32(p + 4);
    r->players = p[8]; r->most = p[9];
    r->open = p[10] & 1; r->mine = (p[10] & 2) != 0;
    int known = (p[10] & 4) != 0;
    for (int k = 0; k < NAME_LEN; k++) r->name[k] = p[11 + k] && p[11 + k] < 0x20 ? '?' : (char)p[11 + k];
    memcpy(r->build, p + 11 + NAME_LEN, BUILD_LEN);
    build_version(r->build, r->version, sizeof r->version);
    int nm = known ? mods_read(p + 11 + NAME_LEN + BUILD_LEN, n - (11 + NAME_LEN + BUILD_LEN), m, MODS_MAX) : 0;
    if (nm < 0) { nm = 0; known = 0; }
    r->mods_known = known;
    r->nmods = nm;
    for (int i = 0; i < nm; i++) list_join(r->mods, sizeof r->mods, m[i].name);
    if (!known && strchr(r->build, '+')) snprintf(r->mods, sizeof r->mods, "(not named: an older game)");
    r->joinable = !room_why(r->build, known, m, nm, r->why, sizeof r->why);
    g_nroom_next++;
}
static void rooms_end(const uint8_t *p, int n) {    /* (client thread) ROOMS_END body */
    if (n < 5 || g32(p) != g_rooms_seq) return;
    AcquireSRWLockExclusive(&g_rooms_lock);
    memcpy(g_room_list, g_room_next, sizeof g_room_list[0] * (size_t)g_nroom_next);
    g_nroom_list = g_nroom_next;
    g_rooms_answered = 1;
    g_rooms_at = ms_now();
    ReleaseSRWLockExclusive(&g_rooms_lock);
    static int said = -1;
    if (g_nroom_list != said && g_log >= 1) {
        int other = 0;
        for (int i = 0; i < g_nroom_list; i++) other += !g_room_list[i].joinable && !g_room_list[i].mine;
        say("rooms of this lobby code: %d (%d of another version or mod set)", g_nroom_list, other);
        said = g_nroom_list;
    }
}
static void listing_build(uint32_t host, const char *b) {     /* (client thread) the build of a room of the game's list */
    AcquireSRWLockExclusive(&g_rooms_lock);
    int i = 0;
    while (i < g_nother && g_other[i].ip != host) i++;
    if (strcmp(b, g_build)) {
        if (i == g_nother && g_nother < 24) g_nother++;
        if (i < g_nother) { g_other[i].ip = host; snprintf(g_other[i].build, sizeof g_other[i].build, "%s", b); }
    } else if (i < g_nother) g_other[i] = g_other[--g_nother];
    ReleaseSRWLockExclusive(&g_rooms_lock);
}
int net_rooms_get(NetRoom *out, int max, int *state) {
    InterlockedExchange64(&g_rooms_wanted, (LONG64)ms_now());
    int n = 0;
    if (state) *state = g_cfg <= 0 ? 0 : !g_joined ? 1 : g_rooms_answered ? 3 : g_rooms_sent && ms_now() - g_rooms_sent > 3000 ? 2 : 1;
    if (g_cfg <= 0) return 0;
    AcquireSRWLockShared(&g_rooms_lock);
    n = g_nroom_list < max ? g_nroom_list : max;
    memcpy(out, g_room_list, sizeof *out * (size_t)n);
    ReleaseSRWLockShared(&g_rooms_lock);
    return n;
}
const char *net_build_id(void) { configure(); return g_build; }
const char *net_my_name(void) { configure(); return g_name; }      /* (2026-12-05) replay.c: the name a replay keeps */
const char *net_mods_text(void) { configure(); return g_mods_text; }
/* nnldn.c join(): 1 = this game must not join the room of host (another build): why says the cause, the popup shows it */
int net_room_refusal(uint32_t host, char *why, size_t n) {
    char b[BUILD_LEN + 1] = "", name[NAME_LEN + 1] = "";
    int found = 0;
    if (!n || g_cfg <= 0) return 0;
    why[0] = 0;
    AcquireSRWLockShared(&g_rooms_lock);
    for (int i = 0; i < g_nroom_list && !found; i++)
        if (g_room_list[i].host == host && !g_room_list[i].mine) {
            found = 1;
            if (!g_room_list[i].joinable) { snprintf(why, n, "%s", g_room_list[i].why); snprintf(name, sizeof name, "%s", g_room_list[i].name); snprintf(b, sizeof b, "%s", g_room_list[i].build); }
        }
    for (int i = 0; i < g_nother && !found; i++) if (g_other[i].ip == host) snprintf(b, sizeof b, "%s", g_other[i].build);
    ReleaseSRWLockShared(&g_rooms_lock);
    if (!b[0]) return 0;
    if (!found || !why[0]) room_why(b, -1, NULL, 0, why, n);
    if (!why[0]) return 0;
    char title[80];
    snprintf(title, sizeof title, "Cannot join %s's room", name[0] ? name : "this");
    say("refused to join the room of 10.13.%u.%u (build %s): %s", host >> 8 & 255, host & 255, b, why);
    menu_popup(title, why);
    return 1;
}

/* ---------------------------------------------------------------- O2: matchmaking ("Find an opponent", F1 > Online)
 * net_match_find() starts a search: the client thread sends MATCH (op 1, a new search id) every 2 s while it searches or
 * is matched; the lobby answers each with MATCH_STATE (and sends one by itself when something changes). The lobby picks
 * the host. Nothing is driven in the game's menus: the host is told to create a room (Local Wireless > Create Room), the
 * other to open Local Wireless > Rooms List, where nnldn.c puts the host's room first (net_match_host). A popup says
 * each step over the game; F1 > Online shows the state. TEST SWITCH SSBU_MATCH_TEST=1 (default off): the search starts
 * by itself once the lobby answered (log "[online] match: ..."; input marks @match:host, @match:join, @match:room-open,
 * @match:together for an input sequence). */
void input_mark(const char *what);                      /* nnhid.c */
static SRWLOCK g_mm_lock = SRWLOCK_INIT;
static NetMatch g_mm = {MM_IDLE};
static volatile LONG g_mm_want, g_mm_cancel;            /* searching / matched (MATCH op 1 every 2 s); cancels left to send */
static uint32_t g_mm_id;
static volatile LONG g_mm_kind = 1;                     /* (R3 net3) MATCH op of the search: 1 a Local Wireless search, 2 a rollback-match search */
static uint64_t g_mm_tx, g_mm_asked;                    /* (client thread) last MATCH sent; when the search was asked (no answer yet) */
static int g_mm_room_said;
static const char *mm_name(int st) {
    static const char *n[] = {"idle", "searching", "matched", "timeout", "the other player left", "together", "expired", "asking", "older lobby", "off"};
    return st >= 0 && st <= MM_OFFLINE ? n[st] : "?";
}
static void mm_find(int kind) {
    if (!net_online()) return;
    AcquireSRWLockExclusive(&g_mm_lock);
    g_mm_id = (uint32_t)rnd64() | 1;
    memset(&g_mm, 0, sizeof g_mm);
    g_mm.state = MM_ASKING;
    g_mm.kind = kind;
    g_mm_room_said = 0;
    InterlockedExchange(&g_mm_kind, kind);
    g_rb_match_peer = 0;                                /* (a new search: the last opponent's messages are not taken any more) */
    ReleaseSRWLockExclusive(&g_mm_lock);
    InterlockedExchange(&g_mm_cancel, 0);
    InterlockedExchange(&g_mm_want, 1);
    g_mm_tx = 0;
    say("match: searching for an opponent%s (build %s, code %s)", kind == 2 ? " for a rollback match (Smash versus)" : "", g_build, g_code);
}
void net_match_find(void) { mm_find(1); }
static volatile LONG64 g_mm_key;                       /* (2026-11-02) a Battle Arena's key (its gathering id): sent with MATCH op 2 */
void net_match_find_rb(void) { InterlockedExchange64(&g_mm_key, 0); mm_find(2); }
void net_match_find_rb_key(uint64_t key) { InterlockedExchange64(&g_mm_key, (LONG64)key); mm_find(2); say("match: the search carries the key %llu (a Battle Arena of the game's Online menu: paired only with its other player)", (unsigned long long)key); }
void net_match_cancel(void) {
    AcquireSRWLockExclusive(&g_mm_lock);
    int was = g_mm.state;
    if (was == MM_SEARCHING || was == MM_MATCHED || was == MM_ASKING) g_mm.state = MM_IDLE;
    ReleaseSRWLockExclusive(&g_mm_lock);
    if (InterlockedExchange(&g_mm_want, 0)) { InterlockedExchange(&g_mm_cancel, 3); g_mm_tx = 0; say("match: cancelled (%s)", mm_name(was)); }
}
uint32_t net_match_host(void) {
    AcquireSRWLockShared(&g_mm_lock);
    uint32_t h = g_mm.state == MM_MATCHED && g_mm.role == MM_ROLE_JOIN ? g_mm.peer : 0;
    ReleaseSRWLockShared(&g_mm_lock);
    return h;
}
void net_match_get(NetMatch *o) {
    if (g_cfg <= 0) { memset(o, 0, sizeof *o); o->state = MM_OFFLINE; o->players = o->searching = o->code_players = -1; return; }
    AcquireSRWLockShared(&g_mm_lock);
    *o = g_mm;
    ReleaseSRWLockShared(&g_mm_lock);
    if (!g_joined) { o->players = o->searching = o->code_players = -1; if (o->state == MM_IDLE) o->state = MM_OFFLINE; return; }
    if (o->state != MM_SEARCHING && o->state != MM_MATCHED) {   /* (the lobby's own counts between searches: PONG) */
        o->players = (int)g_players; o->searching = (int)g_searching; o->code_players = (int)g_code_players;
    } else o->code_players = (int)g_code_players;
}
static void mm_send(int op) {                           /* (client thread) */
    uint8_t p[4 + 8 + 1 + 4 + 8];
    hdr(p, T_MATCH);
    s64(p + 4, g_cookie);
    p[12] = (uint8_t)op;
    s32(p + 13, g_mm_id);
    uint64_t key = op == 2 ? (uint64_t)g_mm_key : 0;      /* (a key only with a rollback search; older lobbies read 17 bytes and pair as before) */
    s64(p + 17, key);
    tx(p, key ? sizeof p : 17, &g_lobby);
}
static void mm_tick(uint64_t t) {                       /* (client thread, joined) */
    static int test = -1;
    if (test < 0) { const char *e = getenv("SSBU_MATCH_TEST"); test = e && e[0] == '1'; if (test) { say("match: TEST: searching by itself (SSBU_MATCH_TEST=1)"); net_match_find(); } }
    if (g_mm_cancel > 0) {
        if (t - g_mm_tx >= 300) { mm_send(0); g_mm_tx = t; InterlockedDecrement(&g_mm_cancel); }
        return;
    }
    if (!g_mm_want || t - g_mm_tx < 2000) return;
    if (!g_mm_tx) g_mm_asked = t;
    mm_send((int)g_mm_kind);
    g_mm_tx = t;
    AcquireSRWLockExclusive(&g_mm_lock);
    int old = g_mm.state == MM_ASKING && t - g_mm_asked > 6500;
    if (old) g_mm.state = MM_OLD_LOBBY;
    ReleaseSRWLockExclusive(&g_mm_lock);
    if (old) {
        InterlockedExchange(&g_mm_want, 0);
        say("match: the lobby does not answer MATCH%s (an older lobby server): no matchmaking there", g_mm_kind == 2 ? " for a rollback match" : "");
        if (g_mm_kind != 2) menu_popup("Find an opponent", "This lobby server is an older version: it cannot find opponents.\nCreate a room yourself (Local Wireless > Create Room) or look at F1 > Online.");
    }
}
/* ---------------------------------------------------------------- Arena (lobby 1.6, F1 > Arena; tools/net/ssbu_lobby.py)
 * The players who joined the arena wait in a queue at the lobby; the first two take their turn at a rollback match (Smash
 * versus: rbn_handshake searches the lobby by itself during the turn, MATCH op 2, and the lobby pairs only the two), the
 * winner stays. The client thread sends ARENA (op 1 = in the queue, 2 = only looking) every second while this player is
 * in the arena or F1 > Arena is shown; the lobby answers each with ARENA_STATE and sends one by itself at each change.
 *   24 ARENA        client: cookie u64, op u8 (0 leave, 1 join / stay in, 2 look only)
 *   25 ARENA_STATE  lobby:  version u32, status u8, place u8, streak u8, streak limit u8, opponent name[32], seconds u16,
 *                           match count u8 (+ name[32] x 2, streak u8 x 2, state u8), queue count u8 (+ (name[32], streak u8) each) */
#define T_ARENA 24
#define T_ARENA_STATE 25
static SRWLOCK g_ar_lock = SRWLOCK_INIT;
static NetArena g_ar;                                   /* (g_ar_lock) the lobby's last ARENA_STATE */
static volatile LONG g_ar_in, g_ar_leave;               /* in the queue (op 1 every second); leaves left to send */
static volatile LONG64 g_ar_watch;                      /* when F1 > Arena last asked (op 2 while it is shown) */
static uint64_t g_ar_tx;                                /* (client thread) */
/* (room, 2026-10-30) ARENA op 3 make a room, 4 close it, 5 remove a player (+ name[32]): sent a few times (UDP) by the client
 * thread. Making a room in LAN mode first makes this game the network's lobby, with priority: its beacon carries 'R' and
 * every other game (and the lobby before it) moves to it, so the host's PC carries everyone's connection. */
static volatile LONG g_ar_op, g_ar_op_left;             /* the command to send, sends left */
static char g_ar_kick[NAME_LEN + 1];
static volatile LONG g_lan_room_want;                   /* make this game the network's lobby for a room (client thread) */
static volatile LONG g_lan_room_prio;                   /* this game's lobby has (or is getting) a room: its beacon has priority */
static volatile LONG g_ar_making;                       /* a room being made here (until the lobby says it is open) */
static volatile LONG64 g_lan_lobby_id;                  /* (below: our own in-game lobby, 0 none) */
static void ar_command(int op, int sends) { InterlockedExchange(&g_ar_op, op); InterlockedExchange(&g_ar_op_left, sends); g_ar_tx = 0; }
void net_arena_join(int in) {
    if (!net_online()) return;
    InterlockedExchange(&g_ar_in, in ? 1 : 0);
    InterlockedExchange(&g_ar_leave, in ? 0 : 3);
    g_ar_tx = 0;
    say("arena: %s", in ? "joining the queue" : "leaving the arena");
}
void net_arena_get(NetArena *o) {
    InterlockedExchange64(&g_ar_watch, (LONG64)ms_now());
    AcquireSRWLockShared(&g_ar_lock);
    *o = g_ar;
    ReleaseSRWLockShared(&g_ar_lock);
    o->in = (int)g_ar_in;
    o->making = (int)g_ar_making;
    if (!g_joined) o->known = 0;
}
static int hall_seat(void), hall_raw(void);                             /* (lobby 1.9) 0 at no station, 1 alone at one, 2 with a rival */
int net_arena_turn(void) {
    AcquireSRWLockShared(&g_ar_lock);
    int t = g_ar_in && g_ar.known && (g_ar.status == NET_ARENA_TURN || g_ar.status == NET_ARENA_PLAYING);
    ReleaseSRWLockShared(&g_ar_lock);
    return t || hall_seat() == 2 || (!hall_raw() && net_tourney_turn());     /* (a hall's full station / a tournament set both ready: the match is searched now) */
}
int net_arena_queued(void) {
    AcquireSRWLockShared(&g_ar_lock);
    int q = g_ar_in && g_ar.known && g_ar.status != NET_ARENA_OUT;
    ReleaseSRWLockShared(&g_ar_lock);
    return q || hall_seat() > 0 || (!hall_raw() && net_tourney_queued());     /* (seated in a hall / a tournament set: a Smash match waits for the rival) */
}
void net_arena_create(void) {
    if (!net_online()) return;
    InterlockedExchange(&g_ar_in, 1); InterlockedExchange(&g_ar_leave, 0);
    InterlockedExchange(&g_ar_making, 1);
    if (g_mode == NET_MODE_LAN && !g_lan_lobby_id) InterlockedExchange(&g_lan_room_want, 1);   /* (the client thread becomes the lobby first) */
    else InterlockedExchange(&g_lan_room_prio, 1);
    ar_command(3, 5);
    say("arena: making a room");
    menu_popup("Room", "Making your room...\nYour PC now carries the connection of everyone in it (a few seconds).");
}
void net_arena_close(void) { if (net_online()) { ar_command(4, 3); say("arena: closing the room"); } }
void net_arena_kick(const char *name) {
    if (!net_online() || !name || !name[0]) return;
    snprintf(g_ar_kick, sizeof g_ar_kick, "%s", name);
    ar_command(5, 3);
    say("arena: removing %s from the room", name);
}
/* ---------------------------------------------------------------- (2026-11-21, lobby 1.9) HALL: several pairs at once
 * net_stats.h NetHall; tools/net/ssbu_lobby.py (HALL 41: cookie u64, op u8, argument u32, code[5]; HALL_STATE 42:
 * hall_send). While this game asks to be in a hall, op 1 goes out every second with the hall's code (it enters, and the
 * lobby answers with the state; the lobby also sends the state to every member at each change). A command (make,
 * challenge, accept, decline, sit, stand, take back, leave) is sent 3 times, 300 ms apart: every one of them is harmless
 * when it arrives twice. An older lobby never answers: `known` stays 0 and F1 says so. */
#define T_HALL 41
#define T_HALL_STATE 42
#define T_HALL_ROSTER 46                                /* (2026-12-05, lobby 2.5) the whole room: page u8, pages u8, members u8, n u8, n x {address u32, name[32], state u8, station u8, rank u8, rating u16} */
#define T_HALL_LIST 45                                  /* (2026-12-04, lobby 2.1) the open halls: n u8 + n x {code[5], members u8, playing u8, name length u8, name} */
#define T_HALL_CHAT 47                                  /* (2026-12-08, lobby 3.4) a chat message: cookie u64, nonce u32, length u8, UTF-8 */
#define T_HALL_CHAT_LOG 48                              /* (lobby 3.4) chat lines: epoch u32, latest u32, n u8, n x {number u32, kind u8, name length u8, name, text length u8, text} */
static SRWLOCK g_chat_lock = SRWLOCK_INIT;
static NetChatLine g_chat[NET_CHAT_KEEP];               /* (g_chat_lock) oldest first */
static int g_chat_n;
static uint32_t g_chat_epoch, g_chat_max;               /* (g_chat_lock) the lobby's chat epoch, the highest line number held */
static volatile LONG g_chat_ver;
static char g_chat_out[256];                            /* (g_chat_lock) the message being sent, its nonce, sends left */
static uint32_t g_chat_nonce;
static volatile LONG g_chat_out_left;
static uint64_t g_chat_tx;
static SRWLOCK g_hall_lock = SRWLOCK_INIT;
static NetHall g_hall;                                  /* (g_hall_lock) the lobby's last HALL_STATE */
static char g_hall_want[6];                             /* (g_hall_lock) the hall this game is in or asks for ("" = the one it makes) */
static volatile LONG g_hall_in;                         /* this game asks to be in a hall */
static volatile LONG g_hall_op, g_hall_op_left;         /* a command, sends left */
static uint32_t g_hall_arg;
static volatile LONG64 g_hall_rx;                       /* when the last HALL_STATE came */
static uint64_t g_hall_tx;                              /* (client thread) */
int gfx_hall(void);                                     /* gfx_options.c: hall = on (OFF by default): nothing below runs without it */
static char g_hall_pick[24];                            /* (g_hall_lock) the fighter chosen in the hall's screen ("" none) */
static volatile LONG64 g_hall_pick_chara;
void net_hall_pick_set(const char *internal) {
    uint64_t v = 0;
    char nm[48];
    if (internal && (!strcmp(internal, "element") || !strcmp(internal, "eflame_first"))) internal = "flame_first";      /* (2026-12-05) the panel is no fighter: Pyra (the match got Mario); (2026-12-09) the game's names are flame_first / light_first (eflame_first got Mario too) */
    if (internal && !strcmp(internal, "elight_first")) internal = "light_first";
    if (internal && !strcmp(internal, "ptrainer")) internal = "pzenigame";        /* (2026-12-06, Laslow) the same with Pokemon Trainer: the trainer who starts with Squirtle (the game's own order) */
    AcquireSRWLockExclusive(&g_hall_lock);
    snprintf(g_hall_pick, sizeof g_hall_pick, "%s", internal ? internal : "");
    if (g_hall_pick[0]) {                               /* the game's hash of "ui_chara_<name>": crc32 | length << 32, in a 0xc1 id (debug_mode.c hash40) */
        snprintf(nm, sizeof nm, "ui_chara_%s", g_hall_pick);
        uint32_t crc = 0xffffffffu; size_t n = strlen(nm);
        for (size_t i = 0; i < n; i++) { crc ^= (uint8_t)nm[i]; for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1))); }
        v = 0xc100000000000000ull | ((uint64_t)n << 32) | (uint32_t)~crc;
    }
    ReleaseSRWLockExclusive(&g_hall_lock);
    InterlockedExchange64(&g_hall_pick_chara, (LONG64)v);
    say("hall: fighter for this player's matches: %s", internal && internal[0] ? internal : "(the one of the game's character select)");
}
static volatile LONG g_hall_ctl = -1;                   /* (2026-12-04) the name-tag profile chosen in the hall's screen (-1 none) */
static char g_hall_ctl_name[32];                        /* (g_hall_lock) its name */
void net_hall_ctl_set(int profile, const char *name) {
    AcquireSRWLockExclusive(&g_hall_lock); snprintf(g_hall_ctl_name, sizeof g_hall_ctl_name, "%s", profile >= 0 && name ? name : ""); ReleaseSRWLockExclusive(&g_hall_lock);
    InterlockedExchange(&g_hall_ctl, profile);
    say("hall: controls for this player's matches: %s", profile >= 0 && name ? name : "the default ones");
}
int net_hall_ctl(void) { return (int)g_hall_ctl; }
const char *net_hall_ctl_name(void) { static char out[32]; AcquireSRWLockShared(&g_hall_lock); memcpy(out, g_hall_ctl_name, sizeof out); ReleaseSRWLockShared(&g_hall_lock); return out; }
static char g_hall_stage[24];                           /* (g_hall_lock, 2026-12-04) the stage chosen in the hall's screen ("" none) */
static volatile LONG64 g_hall_stage_v;
/* the legal stages (menu.cpp k_hall_stages has the same, with their names): "random" takes one of these for every match */
static const char *const k_legal_stages[] = {"battle_field", "end", "animal_village", "battle_field_s", "poke_stadium2", "poke_kalos", "animal_city", "trail_castle"};
/* (2026-12-04) the values the game's Stage screen writes for them (stage choice + 0 and + 0x10, from the handshake lines of
 * matches played through that screen, 13.0.5): the stage id with its table index in bits 40..55, and tracks of its music
 * (0xd9 ui_bgm ids, also with their index). Without a track (d9ffff0000000000, what the jump left) the fight has no music. */
static const struct { const char *name; uint64_t id; uint64_t bgm[5]; } k_stage_music[] = {
    {"battle_field",   0x690004154b5c4392ull, {0xd900ab1c531575ffull, 0xd901ad1b3b7156ffull, 0xd9036c1fa56fb34cull, 0xd9041f1c3fc64096ull, 0xd904851f6cd5bd2aull}},
    {"end",            0x6900060c40bf5050ull, {0xd90001163820810full}},
    {"animal_village", 0x69002f17d35a2eabull, {0xd9022e14c2fcf718ull}},
    {"battle_field_s", 0x690088171954c00cull, {0xd9001a15d83f9d6full}},
    {"poke_stadium2",  0x69002b16c133cba8ull, {0xd9018a1a34ea7616ull, 0xd9019024df53a09dull, 0xd9019d1c94daf36eull, 0xd9019f1c76867addull}},
    {"poke_kalos",     0x6900521397e2df75ull, {0xd901911cf444ca38ull}},
    {"animal_city",    0x690058144e6d100cull, {0xd9022918c48d1ea9ull}},
    {"trail_castle",   0x690087159ba9e93eull, {0xd904ce1c238d97dfull, 0xd904d81ef602289cull}},
};
/* (owner 2026-12-04: "the music should be random from all the game's music") any song of the game, whatever the stage */
static const uint64_t k_all_bgm[] = {
#include "hall_bgm.inc"
};
uint64_t net_hall_stage_music(uint64_t id) {             /* a random song (0 = not a hall stage: left as it is) */
    int legal = 0;
    for (size_t i = 0; i < sizeof k_stage_music / sizeof k_stage_music[0]; i++) if ((k_stage_music[i].id & 0xff000000ffffffffull) == (id & 0xff000000ffffffffull)) legal = 1;
    if (!legal) return 0;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    uint64_t x = (uint64_t)t.QuadPart * 0x9e3779b97f4a7c15ull; x ^= x >> 29;
    return k_all_bgm[x % (sizeof k_all_bgm / sizeof k_all_bgm[0])];
}
static uint64_t stage_value(const char *name) {         /* "ui_stage_<name>": crc32 | length << 32, in a 0x69 id (as the fighter's) */
    for (size_t i = 0; i < sizeof k_stage_music / sizeof k_stage_music[0]; i++) if (!strcmp(k_stage_music[i].name, name)) return k_stage_music[i].id;      /* (with the table index, as the Stage screen) */
    char nm[48];
    snprintf(nm, sizeof nm, "ui_stage_%s", name);
    uint32_t crc = 0xffffffffu; size_t n = strlen(nm);
    for (size_t i = 0; i < n; i++) { crc ^= (uint8_t)nm[i]; for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1))); }
    return 0x6900000000000000ull | ((uint64_t)n << 32) | (uint32_t)~crc;
}
void net_hall_stage_set(const char *internal) {
    uint64_t v = 0;
    AcquireSRWLockExclusive(&g_hall_lock);
    snprintf(g_hall_stage, sizeof g_hall_stage, "%s", internal ? internal : "");
    if (!strcmp(g_hall_stage, "random")) v = 1;         /* (2026-12-04) one of the legal ones, drawn for each match (net_hall_stage_id) */
    else if (g_hall_stage[0]) v = stage_value(g_hall_stage);
    ReleaseSRWLockExclusive(&g_hall_lock);
    InterlockedExchange64(&g_hall_stage_v, (LONG64)v);
    say("hall: stage for this player's matches: %s", internal && internal[0] ? internal : "(none)");
}
const char *net_hall_stage(void) { static char out[24]; AcquireSRWLockShared(&g_hall_lock); memcpy(out, g_hall_stage, sizeof out); ReleaseSRWLockShared(&g_hall_lock); return out; }
static volatile LONG g_pick_colour = -1;               /* (2026-12-05, owner: choose the fighter's colour in the Custom Room and the tournament) */
int net_pick_colour(void) { return (int)g_pick_colour; }
void net_pick_colour_set(int colour) { InterlockedExchange(&g_pick_colour, colour < 0 ? -1 : colour & 7); }
const char *net_hall_pick(void) { static char out[24]; AcquireSRWLockShared(&g_hall_lock); memcpy(out, g_hall_pick, sizeof out); ReleaseSRWLockShared(&g_hall_lock); return out; }
static int hall_seat(void), hall_raw(void);
static volatile LONG g_hall_ready = 1, g_hall_parked, g_hall_by_pilot;      /* (2026-11-22) rematch said; the game has waited for a hall match; the pilot took it there */
static volatile LONG g_hall_played;                     /* the rival of the station's last match (its address): the same one again needs the word, another does not */
static volatile LONG g_hall_playing_opp;                /* (2026-12-04) the rival while the station plays (the lobby may seat the next one before the game's match is over) */
static volatile LONG64 g_hall_own_chara;                /* the fighter of the game's own character select when the player went there himself */
static int hall_raw(void);
static int tourney_pick(uint64_t *chara, char *stage, int n);     /* (2026-12-05) a tournament set being played: its fighter and stage */
int net_hall_stage_random(void) { return hall_raw() && (uint64_t)g_hall_stage_v == 1; }      /* (2026-12-05) this player chose Random in the hall's screen */
uint64_t net_hall_stage_id(void) {
    uint64_t v = hall_raw() ? (uint64_t)g_hall_stage_v : 0;
    if (!hall_raw()) { char st[24]; uint64_t c; return tourney_pick(&c, st, sizeof st) && st[0] ? stage_value(st) : 0; }   /* (tournament: the set's stage) */
    if (v == 1) {                                       /* Random: this game's pick for this match (the handshake then draws one of the two players' picks) */
        const char *nm = k_legal_stages[(GetTickCount64() ^ (uint64_t)rand() * 2654435761u) % (sizeof k_legal_stages / sizeof k_legal_stages[0])];
        say("hall: random stage for this match: %s", nm);
        v = stage_value(nm);
    }
    return v;
}
uint64_t net_hall_chara(void) {                         /* the hall's screen's fighter; with none, and the pilot at the select screen, the player's own last one */
    {   static const char *t = (const char *)1; if (t == (const char *)1) { t = getenv("SSBU_HALL_TEST_LOCAL_PICK"); if (t && *t) net_hall_pick_set(t); }      /* (test) a local / loop match with this hall pick, through net_hall_pick_set */
        if (t && *t) return (uint64_t)g_hall_pick_chara; }
    if (!hall_raw()) { uint64_t c = 0; return tourney_pick(&c, NULL, 0) ? c : 0; }     /* (tournament: the fighter it is ready with) */
    uint64_t v = (uint64_t)g_hall_pick_chara;
    return v ? v : g_hall_by_pilot ? (uint64_t)g_hall_own_chara : 0;
}
int net_hall_member(void) { return hall_raw() > 0; }
/* (2026-12-04) the name of player idx (0 / 1) of this player's station (or the one whose line it is in): its seats' order is
 * the match's (player 1 = the station's first player); "" unknown */
int net_hall_fighter_name(int idx, char out[33]) {
    out[0] = 0;
    if (!hall_raw() || idx < 0 || idx > 1) return 0;
    AcquireSRWLockShared(&g_hall_lock);
    int sn = g_hall.station ? g_hall.station : g_hall.sp_known ? g_hall.sp_station : 0;
    for (int i = 0; sn && i < g_hall.nstations; i++) if (g_hall.stations[i].number == sn) {
        uint32_t ip = idx ? g_hall.stations[i].p2 : g_hall.stations[i].p1;
        snprintf(out, 33, "%s", net_hall_name(&g_hall, ip));
    }
    ReleaseSRWLockShared(&g_hall_lock);
    return out[0] != 0;
}
int net_hall_watch(uint32_t *gid, int *seat, int *nq, int *go) {
    if (!hall_raw()) return 0;
    AcquireSRWLockShared(&g_hall_lock);
    int k = g_hall.sp_known && g_hall.sp_seat != 255;
    if (k) { *gid = g_hall.sp_gid; *seat = g_hall.sp_seat; *nq = g_hall.sp_nq; *go = g_hall.sp_seat < 2 ? (g_hall.sp_playing || g_hall.sp_both) : g_hall.sp_watch; }
    ReleaseSRWLockShared(&g_hall_lock);
    return k;
}
static int hall_word(void) {                            /* 1 = the station's next match may start as far as this player goes */
    if (g_hall_ready) return 1;
    AcquireSRWLockShared(&g_hall_lock); uint32_t opp = g_hall.opp; ReleaseSRWLockShared(&g_hall_lock);
    return opp != (uint32_t)g_hall_played;
}
int net_hall_ready(void) { return hall_word(); }
void net_hall_ready_set(int on) { if (InterlockedExchange(&g_hall_ready, on ? 1 : 0) != (on ? 1 : 0)) say("hall: %s", on ? "this player wants the rematch" : "the next match of this station waits for this player's word"); }
int nnhid_pilot_on(void), rbn_hs_waiting(void); void nnhid_pilot(int mode);
void net_hall_parked(uint64_t chara, int by_pilot) {
    InterlockedExchange(&g_hall_parked, 1); InterlockedExchange(&g_hall_by_pilot, by_pilot ? 1 : 0);
    nnhid_pilot(-1);                                    /* (the pilot's work is done: nothing more is pressed) */
    if (!by_pilot) InterlockedExchange64(&g_hall_own_chara, (LONG64)chara);
}

static int tourney_match_over(void);
void net_hall_match_over(void) {                        /* a rollback match ended: in a hall the game goes back to waiting by itself */
    if (!hall_raw() && tourney_match_over()) return;    /* (2026-12-05) a tournament game: back to the main menu (its Tournament screen) */
    {   int rbn_spectating(void); int r = hall_raw();
        AcquireSRWLockShared(&g_hall_lock); int queued = g_hall.state == NET_HP_QUEUED; ReleaseSRWLockShared(&g_hall_lock);
        if (rbn_spectating() && r == 2) {                /* (2026-12-04, owner: froze after the 2nd match) watched from the line, and seated at the station meanwhile:
                                                          * its first match there (no rematch word asked; the rival of an older match is not this one's) */
            InterlockedExchange(&g_hall_played, 0); InterlockedExchange(&g_hall_playing_opp, 0);
            int match_start_back(void);
            if (match_start_back()) say("hall: the watched match is over: this player sits at the station now: its match next");
            nnhid_pilot(1);
            return;
        }
        if (r == 1 && (rbn_spectating() || queued)) {    /* (lobby 2.2) a match watched (or not) from a station's line: back to waiting for its next one */
            int match_start_back(void);
            if (match_start_back()) say("hall: the watched match is over: waiting in line for the next one");
            nnhid_pilot(1);
            return;
        }
        if (r == 1) {                                    /* (2.2) the loser went to the back of the line: it waits (and watches) there */
            AcquireSRWLockShared(&g_hall_lock); int q = g_hall.state == NET_HP_QUEUED; ReleaseSRWLockShared(&g_hall_lock);
            if (q) { int match_start_back(void); if (match_start_back()) say("hall: lost: to the back of the line, watching the next match"); nnhid_pilot(1); return; }
        } }
    if (hall_raw() != 2) return;                        /* (only a hall station's match) */
    {   LONG po = g_hall_playing_opp;                   /* (2026-12-04, owner: the winner froze after the line's rotation: the new rival was taken for the last one, a rematch word waited for) */
        AcquireSRWLockShared(&g_hall_lock); InterlockedExchange(&g_hall_played, po ? po : (LONG)g_hall.opp); ReleaseSRWLockShared(&g_hall_lock);
        InterlockedExchange(&g_hall_playing_opp, 0); }
    net_hall_ready_set(0);
    {   int match_start_back(void);                    /* match_start.c: after the results, straight to the next fight's handshake (no Stage / Character screens) */
        if (match_start_back()) say("hall: after the results: back to the main menu, the next match starts from there"); }
    nnhid_pilot(1);                                     /* (A through the results; it stops by itself when the game waits in the handshake) */
}
void net_hall_get_ready(void) {                         /* the hall's screen: the game is not waiting for the hall's matches */
    if (!hall_raw() || rbn_hs_waiting() || nnhid_pilot_on()) return;
    {   int match_start_now(void);                      /* (2026-12-04) match_start.c: on the main menu the game is asked for Smash's fight directly, no menus walked */
        if (match_start_now()) { say("hall: the game goes from the main menu straight to the match (no menus walked)"); return; } }
    say("hall: getting the game ready by itself (%s)", g_hall_parked ? "from the select screens" : "from the main menu");
    nnhid_pilot(g_hall_parked ? 3 : 2);
}
const char *net_hall_name(const NetHall *h, uint32_t ip) {
    for (int i = 0; ip && i < h->nmembers; i++) if (h->members[i].ip == ip) return h->members[i].name;
    return "";
}
/* (2026-12-05, owner: "every connected player with their medal and rating, with a scrollbar") lobby 2.5 HALL_ROSTER: the
 * whole room in pages of 30; once all pages of a set came it replaces the short member list (this player first) */
static void hall_name(char *out, const uint8_t *p);
static NetHallMember g_ro_stage[NET_HALL_MEMBERS], g_ro[NET_HALL_MEMBERS];
static int g_ro_n, g_ro_stage_n, g_ro_mask, g_ro_pages;
static uint64_t g_ro_at;
static void hall_roster(const uint8_t *p, int n) {     /* (client thread) */
    if (n < 4) return;
    int page = p[0], pages = p[1], total = p[2], k = p[3];
    if (pages < 1 || pages > 8 || page >= pages) return;
    if (page == 0 || pages != g_ro_pages) { g_ro_mask = 0; g_ro_pages = pages; g_ro_stage_n = total > NET_HALL_MEMBERS ? NET_HALL_MEMBERS : total; memset(g_ro_stage, 0, sizeof g_ro_stage); }
    for (int i = 0, o = 4; i < k && o + 41 <= n; i++, o += 41) {
        int at = page * 30 + i;
        if (at >= g_ro_stage_n) break;
        NetHallMember *m = &g_ro_stage[at];
        m->ip = g32(p + o); hall_name(m->name, p + o + 4); m->state = p[o + 36]; m->station = p[o + 37]; m->rank = p[o + 38]; m->rating = g16(p + o + 39);
    }
    g_ro_mask |= 1 << page;
    if (g_ro_mask != (1 << pages) - 1) return;
    AcquireSRWLockExclusive(&g_hall_lock);
    g_ro_n = 0;
    for (int i = 0; i < g_ro_stage_n; i++) if (g_ro_stage[i].ip == g_ip) g_ro[g_ro_n++] = g_ro_stage[i];       /* (this player first) */
    for (int i = 0; i < g_ro_stage_n; i++) if (g_ro_stage[i].ip != g_ip && g_ro_n < NET_HALL_MEMBERS) g_ro[g_ro_n++] = g_ro_stage[i];
    g_ro_at = GetTickCount64();
    ReleaseSRWLockExclusive(&g_hall_lock);
    g_ro_mask = 0;
}
void net_hall_get(NetHall *o) {
    AcquireSRWLockShared(&g_hall_lock);
    *o = g_hall;
    if (g_ro_n && GetTickCount64() - g_ro_at < 25000 && g_hall.status == NET_HALL_IN) {       /* (the whole room, newer lobby) */
        o->nmembers = g_ro_n; memcpy(o->members, g_ro, sizeof g_ro[0] * (size_t)g_ro_n);
        if (o->total < g_ro_n) o->total = g_ro_n;
    }
    ReleaseSRWLockShared(&g_hall_lock);
    o->asked = (int)g_hall_in;
    o->me = g_ip;
    if (!gfx_hall()) { memset(o, 0, sizeof *o); return; }
    if (!g_joined || ms_now() - (uint64_t)g_hall_rx > 5000) o->known = 0;
    if (!o->known || o->status != NET_HALL_IN) { o->state = NET_HP_FREE; o->station = 0; o->nmembers = o->nstations = 0; o->from = o->to = o->opp = 0; }
}
/* 0 = not in a hall (or halls off); 1 = in one, no rival yet (a Smash match started now WAITS: the player sits or challenges
 * in the hall's screen meanwhile, owner 2026-11-21: "nothing outside that screen"); 2 = at a station with a rival */
static int hall_raw(void) {
    if (!gfx_hall() || !g_hall_in || !g_joined || ms_now() - (uint64_t)g_hall_rx > 5000) return 0;
    AcquireSRWLockShared(&g_hall_lock);
    int in = g_hall.known && g_hall.status == NET_HALL_IN, s = in ? g_hall.state : NET_HP_FREE;
    ReleaseSRWLockShared(&g_hall_lock);
    return !in ? 0 : s == NET_HP_MATCHED || s == NET_HP_PLAYING ? 2 : 1;
}
static int hall_seat(void) { int r = hall_raw(); return r == 2 && !hall_word() ? 1 : r; }      /* (2026-11-22) after a match: the rematch only once this player said so */
static NetHallList g_hall_list;                         /* (g_hall_lock) the lobby's last HALL_LIST */
static volatile LONG64 g_hall_list_rx;
void net_hall_list(NetHallList *o) {
    AcquireSRWLockShared(&g_hall_lock); *o = g_hall_list; ReleaseSRWLockShared(&g_hall_lock);
    o->age_ms = o->known ? ms_now() - (uint64_t)g_hall_list_rx : 0;
}
static void hall_list(const uint8_t *p, int n) {        /* (client thread) a HALL_LIST body */
    NetHallList l; memset(&l, 0, sizeof l);
    l.known = 1;
    int o = 1, k = n >= 1 ? p[0] : 0;
    for (int i = 0; i < k && o + 8 <= n && l.n < 20; i++) {
        NetHallListEntry *e = &l.halls[l.n++];
        int len = p[o + 7]; if (o + 8 + len > n) { l.n--; break; }
        memcpy(e->code, p + o, 5); e->code[5] = 0; e->members = p[o + 5]; e->playing = p[o + 6];
        memcpy(e->owner, p + o + 8, len > 32 ? 32 : len); e->owner[len > 32 ? 32 : len] = 0;
        o += 8 + len;
    }
    AcquireSRWLockExclusive(&g_hall_lock); g_hall_list = l; ReleaseSRWLockExclusive(&g_hall_lock);
    InterlockedExchange64(&g_hall_list_rx, (LONG64)ms_now());
}
void net_hall_op(int op, uint32_t arg, const char *code) {
    if (!net_online() || (!gfx_hall() && op != NET_HALL_LEAVE)) return;
    if (op == NET_HALL_BACK && !hall_raw()) return;    /* (2026-12-05) a tournament game's results pilot: not in a hall, nothing to tell it */
    if (op == NET_HALL_ENTER || op == NET_HALL_MAKE) {
        AcquireSRWLockExclusive(&g_hall_lock);
        memset(g_hall_want, 0, sizeof g_hall_want);
        if (op == NET_HALL_ENTER && code) for (int k = 0; k < 5 && code[k]; k++) g_hall_want[k] = (char)toupper((unsigned char)code[k]);
        g_hall.known = 0;
        ReleaseSRWLockExclusive(&g_hall_lock);
        InterlockedExchange(&g_hall_in, 1);
        say("hall: %s%s", op == NET_HALL_MAKE ? "making a hall" : "entering the hall ", op == NET_HALL_MAKE ? "" : g_hall_want);
        if (op == NET_HALL_ENTER) { g_hall_tx = 0; return; }
    } else if (op == NET_HALL_LEAVE) {
        InterlockedExchange(&g_hall_in, 0);
        AcquireSRWLockExclusive(&g_hall_lock); memset(g_hall_want, 0, sizeof g_hall_want); g_hall.status = NET_HALL_OUT; ReleaseSRWLockExclusive(&g_hall_lock);
        /* (2026-12-05, owner: "leaving clears everything") no rematch word, rival, parked game or pilot left over */
        InterlockedExchange(&g_hall_ready, 1); InterlockedExchange(&g_hall_played, 0); InterlockedExchange(&g_hall_playing_opp, 0);
        InterlockedExchange(&g_hall_parked, 0); InterlockedExchange(&g_hall_by_pilot, 0);
        nnhid_pilot(-1);
        say("hall: leaving");
    }
    g_hall_arg = arg;
    InterlockedExchange(&g_hall_op, op); InterlockedExchange(&g_hall_op_left, op == NET_HALL_MAKE ? 6 : 3);
    g_hall_tx = 0;
}
static void hall_send(int op, uint32_t arg) {           /* (client thread) */
    uint8_t p[4 + 8 + 1 + 4 + 5 + 8];                   /* (lobby 3.4: + the last chat line held and the chat's epoch: the lobby sends the ones missing) */
    hdr(p, T_HALL);
    s64(p + 4, g_cookie);
    p[12] = (uint8_t)op;
    s32(p + 13, arg);
    AcquireSRWLockShared(&g_hall_lock); memcpy(p + 17, g_hall_want, 5); ReleaseSRWLockShared(&g_hall_lock);
    AcquireSRWLockShared(&g_chat_lock); s32(p + 22, g_chat_max); s32(p + 26, g_chat_epoch); ReleaseSRWLockShared(&g_chat_lock);
    tx(p, sizeof p, &g_lobby);
}
/* ---------------------------------------------------------------- (2026-12-08, lobby 3.4) the Ranked Room's chat */
int net_hall_chat_say(const char *utf8) {
    static uint32_t ctr;
    if (!net_online() || !g_hall_in || !utf8 || !utf8[0]) return 0;
    AcquireSRWLockExclusive(&g_chat_lock);
    size_t n = strlen(utf8);
    if (n > 250) { n = 250; while (n && ((unsigned char)utf8[n] & 0xc0) == 0x80) n--; }      /* (cut on a character's start) */
    memcpy(g_chat_out, utf8, n); g_chat_out[n] = 0;
    g_chat_nonce = (uint32_t)ms_now() * 2654435761u ^ (++ctr * 40503u) ^ (uint32_t)GetCurrentProcessId();
    ReleaseSRWLockExclusive(&g_chat_lock);
    g_chat_tx = 0; InterlockedExchange(&g_chat_out_left, 3);      /* (3 times, 300 ms apart: the lobby keeps it once) */
    say("hall chat: sending \"%.120s\"", utf8);
    return 1;
}
static void chat_send(void) {                           /* (client thread) */
    uint8_t p[4 + 8 + 4 + 1 + 256];
    hdr(p, T_HALL_CHAT);
    s64(p + 4, g_cookie);
    AcquireSRWLockShared(&g_chat_lock);
    size_t n = strlen(g_chat_out);
    s32(p + 12, g_chat_nonce); p[16] = (uint8_t)n; memcpy(p + 17, g_chat_out, n);
    ReleaseSRWLockShared(&g_chat_lock);
    tx(p, (int)(17 + n), &g_lobby);
}
static void chat_log(const uint8_t *p, int n) {         /* (client thread) a HALL_CHAT_LOG body */
    if (n < 9) return;
    uint32_t ep = g32(p);
    int k = p[8], o = 9, added = 0;
    AcquireSRWLockExclusive(&g_chat_lock);
    if (ep != g_chat_epoch) { g_chat_epoch = ep; g_chat_n = 0; g_chat_max = 0; }      /* (the lobby started again: its lines only) */
    for (int i = 0; i < k; i++) {
        if (o + 6 > n) break;
        NetChatLine L; memset(&L, 0, sizeof L);
        L.seq = g32(p + o); L.kind = p[o + 4];
        int nl = p[o + 5]; o += 6;
        if (o + nl + 1 > n) break;
        memcpy(L.name, p + o, nl > 32 ? 32 : nl); o += nl;
        int tl = p[o++];
        if (o + tl > n) break;
        memcpy(L.text, p + o, tl > 255 ? 255 : tl); o += tl;
        for (char *c = L.name; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
        for (char *c = L.text; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
        int at = g_chat_n;                              /* where it goes: after every numbered line below it (a line to this player only: at the end) */
        if (L.seq) {
            int dup = 0;
            for (int j = 0; j < g_chat_n; j++) if (g_chat[j].seq == L.seq) dup = 1;
            if (dup) continue;
            if (L.seq < g_chat_max) { at = 0; for (int j = 0; j < g_chat_n; j++) if (g_chat[j].seq && g_chat[j].seq < L.seq) at = j + 1; }
            if (L.seq > g_chat_max) g_chat_max = L.seq;
        }
        if (g_chat_n == NET_CHAT_KEEP) { memmove(g_chat, g_chat + 1, sizeof g_chat[0] * (NET_CHAT_KEEP - 1)); g_chat_n--; if (at > 0) at--; }
        memmove(g_chat + at + 1, g_chat + at, sizeof g_chat[0] * (size_t)(g_chat_n - at));
        g_chat[at] = L; g_chat_n++; added++;
        say("hall chat: %s%s%s", L.name, L.name[0] ? ": " : "", L.text);
    }
    ReleaseSRWLockExclusive(&g_chat_lock);
    if (added) InterlockedIncrement(&g_chat_ver);
}
int net_hall_chat_get(NetChatLine *out, int max) {
    AcquireSRWLockShared(&g_chat_lock);
    int n = g_chat_n < max ? g_chat_n : max;
    memcpy(out, g_chat + (g_chat_n - n), sizeof g_chat[0] * (size_t)n);
    ReleaseSRWLockShared(&g_chat_lock);
    return n;
}
long net_hall_chat_version(void) { return g_chat_ver; }
/* TEST ONLY: SSBU_HALL_TEST=make | <code> | list (this game makes a hall / enters that one / (2026-12-04) the first one of the
 * lobby's list of open halls, as soon as it is in the lobby), SSBU_HALL_TEST_READY=<s> (its station full, it gets ready
 * s seconds later, as + on the hall's screen),
 * SSBU_HALL_TEST_SIT=<station> (it sits there 2 s after it is in), SSBU_HALL_TEST_REMATCH=<s> (it says "rematch" s seconds
 * after a match). Nothing without the variables. */
static void hall_test(uint64_t t) {
    static int init, step, readied; static const char *e, *sit, *re, *rd; static uint64_t at, unready, looked, matched;
    if (!init) { init = 1; e = getenv("SSBU_HALL_TEST"); sit = getenv("SSBU_HALL_TEST_SIT"); re = getenv("SSBU_HALL_TEST_REMATCH"); rd = getenv("SSBU_HALL_TEST_READY"); }
    if (!e || !e[0] || !gfx_hall()) return;
    AcquireSRWLockShared(&g_hall_lock); int in = g_hall.known && g_hall.status == NET_HALL_IN, st = g_hall.state; ReleaseSRWLockShared(&g_hall_lock);
    if (step == 0 && !strcmp(e, "list")) {           /* (the list first: the first open hall) */
        NetHallList l; net_hall_list(&l);
        if (l.known && l.n > 0) { say("hall test: entering %s (%s's) from the list", l.halls[0].code, l.halls[0].owner); if (getenv("SSBU_HALL_TEST_PICK")) net_hall_pick_set(getenv("SSBU_HALL_TEST_PICK")); if (getenv("SSBU_HALL_TEST_STAGE")) net_hall_stage_set(getenv("SSBU_HALL_TEST_STAGE")); net_hall_op(NET_HALL_ENTER, 0, l.halls[0].code); step = 1; }
        else if (t - looked > 1500) { looked = t; net_hall_op(NET_HALL_LOOK, 0, ""); }
    }
    else if (step == 0) { step = 1; if (getenv("SSBU_HALL_TEST_PICK")) net_hall_pick_set(getenv("SSBU_HALL_TEST_PICK")); if (getenv("SSBU_HALL_TEST_STAGE")) net_hall_stage_set(getenv("SSBU_HALL_TEST_STAGE")); if (!strcmp(e, "make")) net_hall_op(NET_HALL_MAKE, 0, ""); else net_hall_op(NET_HALL_ENTER, 0, e); }
    else if (step == 1 && in) { step = 2; at = t; }
    else if (step == 2 && t - at > 2000) { step = 3; if (sit && st == NET_HP_FREE) net_hall_op(NET_HALL_SIT, (uint32_t)atoi(sit), ""); }
    if (rd && !readied && in && st == NET_HP_MATCHED) { if (!matched) matched = t; else if (t - matched > (uint64_t)(atof(rd) * 1000.0)) { readied = 1; say("hall test: ready (+)"); net_hall_op(NET_HALL_READY, 0, ""); } }
    if (re && in && st == NET_HP_MATCHED && !hall_word()) { if (!unready) unready = t; else if (t - unready > (uint64_t)(atof(re) * 1000.0)) { unready = 0; net_hall_ready_set(1); } } else unready = 0;
}
static void hall_tick(uint64_t t) {                     /* (client thread, joined) */
    hall_test(t);
    if (g_chat_out_left > 0 && g_hall_in && t - g_chat_tx >= 300) { chat_send(); g_chat_tx = t; InterlockedDecrement(&g_chat_out_left); }      /* (lobby 3.4) */
    if (!gfx_hall() && g_hall_in) net_hall_op(NET_HALL_LEAVE, 0, "");      /* (turned off in F1 while in a hall: out of it) */
    if (g_hall_op_left > 0) {
        if (t - g_hall_tx >= 300) { hall_send((int)g_hall_op, g_hall_arg); g_hall_tx = t; InterlockedDecrement(&g_hall_op_left); }
        return;
    }
    if (!g_hall_in || t - g_hall_tx < 1000) return;
    AcquireSRWLockShared(&g_hall_lock); int have = g_hall_want[0] != 0; ReleaseSRWLockShared(&g_hall_lock);
    if (!have) return;                                  /* (a hall being made: its code comes with the state) */
    hall_send(1, (uint32_t)(uint64_t)g_hall_pick_chara);      /* (lobby 2.8) with this player's fighter: the others see it on its station */
    g_hall_tx = t;
}
static void hall_name(char *out, const uint8_t *p) { memcpy(out, p, NAME_LEN); out[NAME_LEN] = 0; }
uint32_t g_hall_ok_gid;                                  /* (2.2) the hall match this player may watch (in line before it started, or asked to) */
volatile LONG g_hall_watch_now;                          /* (2.2) the player asked to watch the match already on (the next state takes it) */
static uint32_t g_hall_late_gid;                         /* (2026-12-08) the match id watched late (already on when this player came): its MATCH wait is short */
uint32_t net_hall_late_gid(void) { return g_hall_late_gid; }
void net_hall_watch_now(void) { InterlockedExchange(&g_hall_watch_now, 1); say("hall: watch the match already on (asked)"); }
static void hall_state(const uint8_t *p, int n) {       /* (client thread) a HALL_STATE body */
    if (n < 91 || !gfx_hall()) return;
    NetHall h, old;
    memset(&h, 0, sizeof h);
    h.known = 1; h.status = p[4];
    memcpy(h.code, p + 5, 5);
    h.state = p[10]; h.station = p[11]; h.opp = g32(p + 12); hall_name(h.opp_name, p + 16); h.secs = g16(p + 48);
    h.from = g32(p + 50); hall_name(h.from_name, p + 54); h.to = g32(p + 86);
    int o = 91, k = p[90];
    for (int i = 0; i < k && o + 38 <= n; i++, o += 38) if (h.nmembers < NET_HALL_MEMBERS) {
        NetHallMember *m = &h.members[h.nmembers++];
        m->ip = g32(p + o); hall_name(m->name, p + o + 4); m->state = p[o + 36]; m->station = p[o + 37];
    }
    if (o < n) { k = p[o++];
        for (int i = 0; i < k && o + 14 <= n; i++, o += 14) if (h.nstations < NET_HALL_STATIONS) {
            NetHallStation *s = &h.stations[h.nstations++];
            s->number = p[o]; s->playing = p[o + 1]; s->p1 = g32(p + o + 2); s->p2 = g32(p + o + 6); s->w1 = g16(p + o + 10); s->w2 = g16(p + o + 12);
        } }
    h.ready_me = h.ready_opp = -1;
    if (o + 4 <= n && p[o] == 'R' && p[o + 1] == 'D') { h.ready_me = p[o + 2]; h.ready_opp = p[o + 3]; o += 4; }      /* (lobby 2.1) */
    if (o + 11 <= n && p[o] == 'S' && p[o + 1] == 'P') {      /* (lobby 2.2) this player's station or line */
        h.sp_known = 1; h.sp_gid = g32(p + o + 2); h.sp_seat = p[o + 6]; h.sp_station = p[o + 7]; h.sp_playing = p[o + 8]; h.sp_both = p[o + 9]; h.sp_nq = p[o + 10];
        o += 11;
    }
    {   /* (2026-12-04, owner: a spectator who got in line during a match waited for it, then got a fight with CPUs) only a
         * match that starts while this player is already in line is watched (the fighters send its start once, at its
         * start, as in a Battle Arena): the id of the next match is noted while it is not on yet */
        extern uint32_t g_hall_ok_gid; extern volatile LONG g_hall_watch_now;
        uint32_t ok_gid = g_hall_ok_gid;
        if (h.sp_known && h.sp_seat >= 2 && h.sp_seat != 255 && !h.sp_playing) ok_gid = h.sp_gid;      /* (2026-12-04: "both ready" too: since lobby 2.2+ the winner and the one from the line are ready at once, and the loser, put in line at that moment, missed the match) */
        if (g_hall_watch_now && h.sp_known && h.sp_seat >= 2 && h.sp_seat != 255) {      /* (the player chose to watch the match already on) */
            if (h.sp_playing || h.sp_both) { ok_gid = h.sp_gid; if (h.sp_playing) g_hall_late_gid = h.sp_gid; say("hall %s: the match on at station %d is watched from its start (the view catches up)", h.code, h.sp_station); }
            InterlockedExchange(&g_hall_watch_now, 0);
        }
        g_hall_ok_gid = ok_gid;
        h.sp_watch = h.sp_known && h.sp_seat >= 2 && h.sp_seat != 255 && (h.sp_playing || h.sp_both) && h.sp_gid == ok_gid;
    }
    if (o + 3 <= n && p[o] == 'Q' && p[o + 1] == 'U') {      /* (lobby 2.2) every station's line */
        int ls = p[o + 2]; o += 3;
        for (int i = 0; i < ls && o + 2 <= n; i++) {
            int sn = p[o], len = p[o + 1]; o += 2;
            NetHallStation *s = NULL; for (int j = 0; j < h.nstations; j++) if (h.stations[j].number == sn) s = &h.stations[j];
            for (int k = 0; k < len && o + 4 <= n; k++, o += 4) if (s && s->nq < 6) s->q[s->nq++] = g32(p + o);
        }
    }
    if (o + 3 <= n && p[o] == 'S' && p[o + 1] == 'T') {      /* (lobby 2.3) every station: its players' and its line's flags (the hall screen's animations) */
        int ns = p[o + 2]; o += 3;
        for (int i = 0; i < ns && o + 4 <= n; i++) {
            int sn = p[o], len = p[o + 3];
            NetHallStation *s = NULL; for (int j = 0; j < h.nstations; j++) if (h.stations[j].number == sn) s = &h.stations[j];
            if (s) { s->fl_known = 1; s->fl[0] = p[o + 1]; s->fl[1] = p[o + 2]; for (int k = 0; k < len && k < 6 && o + 4 + k < n; k++) s->qf[k] = p[o + 4 + k];
                     s->left = o + 4 + len < n ? p[o + 4 + len] : 0; }      /* (the seconds left to press +, 0: no countdown) */
            o += 5 + len;
        }
    }
    h.total = h.nmembers;
    if (o + 3 <= n && p[o] == 'N' && p[o + 1] == 'M') { h.total = p[o + 2]; o += 3; }      /* (lobby 2.4) everyone in the hall */
    if (h.total < h.nmembers) h.total = h.nmembers;
    if (o + 3 <= n && p[o] == 'C' && p[o + 1] == 'H') {      /* (lobby 2.8) every station's fighters */
        int ns = p[o + 2]; o += 3;
        for (int i = 0; i < ns && o + 9 <= n; i++, o += 9) {
            NetHallStation *s = NULL; for (int j = 0; j < h.nstations; j++) if (h.stations[j].number == p[o]) s = &h.stations[j];
            if (s) { s->ch[0] = g32(p + o + 1); s->ch[1] = g32(p + o + 5); }
        }
    }
    if (o + 3 <= n && p[o] == 'W' && p[o + 1] == 'A') {      /* (lobby 3.0) every station's watchers: a mask over its line */
        int ns = p[o + 2]; o += 3;
        for (int j = 0; j < h.nstations; j++) h.stations[j].wa_known = 1;
        for (int i = 0; i < ns && o + 2 <= n; i++, o += 2) {
            for (int j = 0; j < h.nstations; j++) if (h.stations[j].number == p[o]) h.stations[j].wmask = p[o + 1];
        }
    }
    if (o + 3 <= n && p[o] == 'W' && p[o + 1] == 'N') {      /* (lobby 3.1) every station's whole count of watchers (QU lists only the first 6) */
        int ns = p[o + 2]; o += 3;
        for (int j = 0; j < h.nstations; j++) h.stations[j].wn_known = 1;
        for (int i = 0; i < ns && o + 2 <= n; i++, o += 2) {
            for (int j = 0; j < h.nstations; j++) if (h.stations[j].number == p[o]) h.stations[j].nwatch = p[o + 1];
        }
    }
    if (!g_hall_in && h.status == NET_HALL_IN) return;  /* (a state of the hall this game just left) */
    AcquireSRWLockExclusive(&g_hall_lock);
    old = g_hall;
    g_hall = h;
    if (h.status == NET_HALL_IN) memcpy(g_hall_want, h.code, 6);
    ReleaseSRWLockExclusive(&g_hall_lock);
    InterlockedExchange64(&g_hall_rx, (LONG64)ms_now());
    int was_in = old.known && old.status == NET_HALL_IN;
    char t[256];
    if (h.status == NET_HALL_IN && !was_in) {
        if (g_hall_op == NET_HALL_MAKE) InterlockedExchange(&g_hall_op_left, 0);
        say("hall %s: in it (%d player(s), %d station(s))", h.code, h.nmembers, h.nstations);
        snprintf(t, sizeof t, "You are in the hall %s (%d player%s).\nF1 > Arena: sit at a station or challenge a player.", h.code, h.nmembers, h.nmembers == 1 ? "" : "s");
        menu_popup("Hall", t);
    } else if (h.status == NET_HALL_NONE || h.status == NET_HALL_FULL) {
        if (g_hall_in) { InterlockedExchange(&g_hall_in, 0); say("hall: %s", h.status == NET_HALL_NONE ? "no hall with that code" : "no room in it");
            menu_popup("Hall", h.status == NET_HALL_NONE ? "There is no hall with that code (it closes when everyone leaves)." : "That hall is full (or the lobby has too many halls)."); }
    } else if (h.status == NET_HALL_OUT && was_in && g_hall_in && !g_hall_op_left) {
        say("hall %s: the lobby does not have this game in it any more: entering again", old.code);     /* (a lobby that started again: op 1 goes on) */
    }
    if (h.status != NET_HALL_IN) return;
    if (h.from && h.from != old.from) {
        say("hall %s: %s challenges this player", h.code, h.from_name);
        snprintf(t, sizeof t, "%s challenges you!\nF1 > Arena: Accept or Decline.", h.from_name);
        menu_popup("Hall", t);
    }
    if (h.to == 0 && old.to && was_in && h.state == old.state && h.state != NET_HP_MATCHED) {
        snprintf(t, sizeof t, "%s did not take your challenge.", net_hall_name(&old, old.to)[0] ? net_hall_name(&old, old.to) : "The other player");
        menu_popup("Hall", t);
    }
    if (h.state == NET_HP_MATCHED && (!was_in || old.state == NET_HP_FREE || old.state == NET_HP_SEATED || old.opp != h.opp)) {
        say("hall %s: station %d: the rival is %s", h.code, h.station, h.opp_name);
        snprintf(t, sizeof t, "Station %d: your rival is %s.\nIn the game: Smash, choose your fighter and start.\nThe match begins when both have.", h.station, h.opp_name);
        menu_popup("Hall", t);
    } else if (h.state == NET_HP_SEATED && was_in && (old.state == NET_HP_MATCHED || old.state == NET_HP_PLAYING)) {
        snprintf(t, sizeof t, "%s left station %d. You keep the seat: the next rival sits there.", old.opp_name[0] ? old.opp_name : "Your rival", h.station);
        menu_popup("Hall", t);
    } else if (h.state == NET_HP_FREE && was_in && old.state != NET_HP_FREE) say("hall %s: at no station now", h.code);
    else if (h.state == NET_HP_PLAYING && old.state != NET_HP_PLAYING) say("hall %s: station %d: playing against %s", h.code, h.station, h.opp_name);
    if (h.state == NET_HP_PLAYING && h.opp) InterlockedExchange(&g_hall_playing_opp, (LONG)h.opp);
    /* (2026-12-04, owner: "a queue as in Battle Arenas; the ones in it watch the match") in a station's line: its match starts
     * (both ready, or playing): this game goes to the fight too, as a spectator (net_session.c: the handshake watches it) */
    if (h.sp_watch && !(old.sp_watch && old.sp_gid == h.sp_gid)) {
        say("hall %s: station %d's match starts: this player (place %d in its line) watches it", h.code, h.sp_station, h.sp_seat - 1);
        net_hall_get_ready();
    }
    if (h.state == NET_HP_QUEUED && old.state != NET_HP_QUEUED) say("hall %s: in line at station %d (place %d)", h.code, h.sp_station, h.sp_seat >= 2 && h.sp_seat != 255 ? h.sp_seat - 1 : 0);
    /* (2026-12-04, owner: "the first one ready waits for the other") both players of the station ready: both games start the match now */
    if (h.state == NET_HP_MATCHED && h.ready_me == 1 && h.ready_opp == 1 && (!h.sp_known || h.sp_both)      /* (lobby 2.3: both = and everyone back) */
        && !(old.state == NET_HP_MATCHED && old.ready_me == 1 && old.ready_opp == 1 && (!old.sp_known || old.sp_both) && old.opp == h.opp)) {
        say("hall %s: station %d: %s and this player are both ready: the match starts", h.code, h.station, h.opp_name);
        /* (2026-12-05, owner: "after the first match the screen went black and we could not go on") + is the rematch's word
         * now: without it the station's full seat stayed "waiting for this player's word" (hall_seat 1) and neither game
         * asked the lobby for the match: both waited on a black screen */
        net_hall_ready_set(1);
        net_hall_get_ready();
    }
}

static void arena_send(int op) {                        /* (client thread) */
    uint8_t p[4 + 8 + 1 + NAME_LEN];
    int n = 13;
    hdr(p, T_ARENA);
    s64(p + 4, g_cookie);
    p[12] = (uint8_t)op;
    if (op == 5) { memset(p + 13, 0, NAME_LEN); memcpy(p + 13, g_ar_kick, strlen(g_ar_kick)); n += NAME_LEN; }
    tx(p, n, &g_lobby);
}
static void arena_tick(uint64_t t) {                    /* (client thread, joined) */
    static int test = -1;                               /* TEST SWITCH SSBU_ARENA_TEST=1 (default off): into the queue by itself */
    if (test < 0) { const char *e = getenv("SSBU_ARENA_TEST"); test = e && e[0] == '1'; if (test) { say("arena: TEST: joining the queue by itself (SSBU_ARENA_TEST=1)"); net_arena_join(1); } }
    {   static uint64_t made_at;                       /* TEST SWITCH SSBU_ROOM_TEST=<seconds> (default off): make a room that long after joining */
        static double after = -2; if (after == -2) { const char *e = getenv("SSBU_ROOM_TEST"); after = e && *e ? atof(e) : -1; }
        if (after >= 0 && !made_at) made_at = t + (uint64_t)(after * 1000);
        if (after >= 0 && made_at > 1 && t >= made_at) { made_at = 1; say("arena: TEST: making a room (SSBU_ROOM_TEST)"); net_arena_create(); } }
    {   static int told;                                /* (room) once a session, 3+ players on this network and no room: how to take turns */
        if (!told && g_mode == NET_MODE_LAN && g_players >= 3 && !g_ar_in && !g_ar_making) {
            AcquireSRWLockShared(&g_ar_lock); int known = g_ar.known, open = g_ar.has_room; char host[NAME_LEN + 1]; memcpy(host, g_ar.host, sizeof host); ReleaseSRWLockShared(&g_ar_lock);
            if (!known) InterlockedExchange64(&g_ar_watch, (LONG64)t);       /* (ask the lobby once: is a room open?) */
            else {
                char m[300]; told = 1;
                if (open) snprintf(m, sizeof m, "%s has a room open to take turns (the winner stays).\nTo play: F1 > Arena > Join the queue.", host);
                else snprintf(m, sizeof m, "3 or more players online: you can take turns (the winner stays).\nOne player opens F1 > Arena > Create a room; the others: F1 > Arena > Join the queue.");
                menu_popup("Room", m);
            }
        } }
    if (g_ar_op_left > 0 && !g_lan_room_want) {        /* (a command: a few times, 300 ms apart) */
        if (t - g_ar_tx >= 300) { arena_send((int)g_ar_op); g_ar_tx = t; InterlockedDecrement(&g_ar_op_left); }
        return;
    }
    if (g_ar_leave > 0) {
        if (t - g_ar_tx >= 300) { arena_send(0); g_ar_tx = t; InterlockedDecrement(&g_ar_leave); }
        return;
    }
    int watched = t - (uint64_t)g_ar_watch < 2000;
    if ((!g_ar_in && !watched) || t - g_ar_tx < 1000) return;
    arena_send(g_ar_in ? 1 : 2);
    g_ar_tx = t;
}
static void arena_name(const uint8_t *p, char *out) {
    for (int k = 0; k < NAME_LEN; k++) out[k] = p[k] && p[k] < 0x20 ? '?' : (char)p[k];
    out[NAME_LEN] = 0;
}
static void arena_state(const uint8_t *p, int n) {      /* (client thread) an ARENA_STATE body */
    if (n < 4 + 4 + NAME_LEN + 2 + 1) return;
    NetArena a; memset(&a, 0, sizeof a);
    a.known = 1;
    a.status = p[4]; a.place = p[5]; a.streak = p[6]; a.streak_limit = p[7];
    arena_name(p + 8, a.opponent);
    a.secs = g16(p + 8 + NAME_LEN);
    int o = 8 + NAME_LEN + 2;
    if (p[o] && o + 1 + 2 * NAME_LEN + 3 <= n) {
        a.has_match = 1;
        arena_name(p + o + 1, a.match[0].name); arena_name(p + o + 1 + NAME_LEN, a.match[1].name);
        a.match[0].streak = p[o + 1 + 2 * NAME_LEN]; a.match[1].streak = p[o + 2 + 2 * NAME_LEN]; a.match_state = p[o + 3 + 2 * NAME_LEN];
        o += 1 + 2 * NAME_LEN + 3;
    } else o += 1;
    if (o < n) {
        int q = p[o++];
        for (int i = 0; i < q && i < 16 && o + NAME_LEN + 1 <= n; i++, o += NAME_LEN + 1) { arena_name(p + o, a.queue[i].name); a.queue[i].streak = p[o + NAME_LEN]; a.nqueue = i + 1; }
    }
    if (o + 4 + NAME_LEN <= n && p[o] == 'H') {           /* (room) the host's block (net_minilobby.c ml_arena_send) */
        a.has_room = p[o + 1] & 1; a.is_host = (p[o + 1] & 2) != 0;
        arena_name(p + o + 2, a.host);
        a.room_players = p[o + 2 + NAME_LEN]; a.why = p[o + 3 + NAME_LEN];
    }
    AcquireSRWLockExclusive(&g_ar_lock);
    NetArena old = g_ar;
    int was = g_ar.known ? g_ar.status : NET_ARENA_OUT;
    g_ar = a;
    ReleaseSRWLockExclusive(&g_ar_lock);
    char t[400];
    /* (room) the instructions the players see, at each change (2026-10-30, owner: "the users should be able to do it without help") */
    if (a.has_room && a.is_host && g_ar_making) {
        InterlockedExchange(&g_ar_making, 0);
        say("arena: our room is open");
        menu_popup("Your room is open", "Your friends: F1 > Arena > Join the queue.\nYou are in the queue too: close F1, go to Smash, choose your fighter and press start.\nYour game waits for your turn and starts the match by itself.");
    } else if (a.has_room && !a.is_host && g_ar_making) {                  /* (someone else's room was open already) */
        InterlockedExchange(&g_ar_making, 0); InterlockedExchange(&g_lan_room_prio, 0);
        snprintf(t, sizeof t, "%s already has a room open (only one at a time).\nF1 > Arena > Join the queue to play in it.", a.host);
        menu_popup("Room", t);
    } else if (a.has_room && !old.has_room && !a.is_host && !g_ar_in) {
        snprintf(t, sizeof t, "%s opened a room to take turns (winner stays).\nTo play: F1 > Arena > Join the queue.", a.host);
        menu_popup("Room", t);
    }
    if (!a.has_room && old.has_room && old.is_host) InterlockedExchange(&g_lan_room_prio, 0);     /* (our room is closed: a normal lobby again) */
    if (!g_ar_in || a.status == was) return;
    if (a.status == NET_ARENA_TURN && was == NET_ARENA_PLAYING) {        /* (won: the winner stays) */
        snprintf(t, sizeof t, "You won (%d in a row)! You stay.\nNext: against %s. At the character select press start again.", a.streak, a.opponent);
        say("arena: won, next against %s", a.opponent);
        menu_popup("Room", t);
    } else if (a.status == NET_ARENA_TURN) {
        snprintf(t, sizeof t, "YOUR TURN against %s!\nIf you are not waiting at the start already: go to Smash, choose your fighter and press start (you have 2 minutes).", a.opponent);
        say("arena: our turn against %s", a.opponent);
        menu_popup("Room", t);
    } else if (a.status == NET_ARENA_PLAYING) say("arena: playing against %s", a.opponent);
    else if (a.status == NET_ARENA_WAITING && was == NET_ARENA_PLAYING) {
        snprintf(t, sizeof t, "You lost: you go to the back of the queue (place %d).\nAt the character select press start again: your game waits for your next turn.", a.place);
        say("arena: lost, place %d", a.place);
        menu_popup("Room", t);
    } else if (a.status == NET_ARENA_WAITING && was == NET_ARENA_OUT) {
        snprintf(t, sizeof t, "You are in %s's room (place %d in the queue).\nNow close F1, go to Smash, choose your fighter and press start.\nYour game waits for your turn and starts the match by itself.", a.host, a.place);
        say("arena: in the queue, place %d", a.place);
        menu_popup("Room", t);
    } else if (a.status == NET_ARENA_WAITING) say("arena: in the queue, place %d", a.place);
    else if (a.status == NET_ARENA_OUT && was != NET_ARENA_OUT) {
        InterlockedExchange(&g_ar_in, 0);
        say("arena: taken out of the room (%d)", a.why);
        if (a.why == 1) snprintf(t, sizeof t, "The host (%s) removed you from the room.\nF1 > Arena > Join the queue to come back.", old.host);
        else if (a.why == 2 && old.is_host) snprintf(t, sizeof t, "You closed your room.");
        else if (a.why == 2) snprintf(t, sizeof t, "%s closed the room.\nAnyone can open a new one: F1 > Arena > Create a room.", old.host[0] ? old.host : "The host");
        else if (a.why == 3) snprintf(t, sizeof t, "You are out of the room: your turn was not started within 2 minutes.\nF1 > Arena > Join the queue to come back.");
        else snprintf(t, sizeof t, "The room is gone: %s closed the game (the room lived on that PC).\nAnyone can open a new one: F1 > Arena > Create a room.", old.host[0] ? old.host : "its host");
        menu_popup("Room", t);
    }
}

/* ---------------------------------------------------------------- tournaments (lobby 2.6, tools/net/ssbu_lobby.py TOURNEY; ported 2026-12-05 from feature/torneos-ladder)
 * TOURNEY 29 = cookie u64 + seq u16 + op u8 + tournament id u32 + bracket version held u32 + the op's arguments: a request
 * (a new seq) is sent every 400 ms until a TOURNEY_STATE 30 acknowledges its seq; between requests op 0 (look) goes every
 * second while the Tournament screen is shown or this player is in a tournament that is not over. TOURNEY_STATE is text lines (this
 * player's view, ssbu_lobby.py t_state); TOURNEY_DOC 31 (tournament id u32, version u32, chunk u8, chunks u8, text) carries
 * the bracket (t_doc) when ours is older. */
#define T_TOURNEY 29
#ifndef _WIN32
#define strtok_s strtok_r                              /* (Linux / Mac: the same, by another name) */
#endif
#define T_TOURNEY_STATE 30
#define T_TOURNEY_DOC 31
#define TD_CHUNKS 64
#define TD_CHUNK 1000
static SRWLOCK g_t_lock = SRWLOCK_INIT;
static NetTourney g_t;                                  /* (g_t_lock) */
static volatile LONG64 g_t_watch;                       /* when the Tournament screen last asked */
static volatile LONG g_t_watch_stop;                    /* (lobby 2.7) this player stopped watching (no "set over" popup) */
static uint32_t g_t_watched_gid;                        /* (lobby 2.7) the watched game whose start this game went to (0: none since its go ended) */
static uint32_t g_t_wpend_gid; static int g_t_wpend_seat;      /* (lobby 2.7) this game's fight watches that game (0: no) */
/* (2026-12-09, owner: "join a set's game in the middle, as in the ranked matches") a watcher who comes while the set's game
 * is on ("wt" on, not go) goes to it at once: the fighters (this version on) always feed the game's group, the lobby keeps
 * its MATCH, and the view catches up at x4 as a Ranked Room late watcher's does. A game is entered once (a view that ended
 * or failed never goes back to the same game). SSBU_TOURNEY_LATE_WATCH=0: off (the next game, as before). */
static uint32_t g_t_entered_gid;                        /* the last set's game this game went to (never cleared: one try per game) */
static uint32_t g_t_late_gid;                           /* that game, when it was already on (rbs_spectate: a short MATCH wait) */
static int net_tourney_late_on(void) { const char *e = getenv("SSBU_TOURNEY_LATE_WATCH"); return !(e && e[0] == '0'); }
static uint8_t g_t_req[96]; static int g_t_req_n;      /* (g_t_lock) the request waiting for its acknowledgement: op + its arguments */
static uint16_t g_t_seq; static int g_t_req_tid;        /* (g_t_lock) */
static volatile LONG g_t_focus_want;
static uint64_t g_t_tx;                                 /* (client thread) */
static uint64_t g_t_ready_chara; static int g_t_ready_confirm = -1;   /* the last ready asked (net_tourney_ready is called in a loop) */
static uint32_t g_td_id, g_td_ver; static int g_td_n, g_td_got;       /* (client thread) the bracket being put together */
static int g_td_len[TD_CHUNKS]; static uint8_t g_td_buf[TD_CHUNKS][TD_CHUNK];
static const char *const k_t_stage[][2] = {          /* (the game's 8 legal stages: k_legal_stages) */
    {"battle_field", "Battlefield"}, {"battle_field_s", "Small Battlefield"}, {"end", "Final Destination"}, {"poke_stadium2", "Pokemon Stadium 2"},
    {"animal_village", "Smashville"}, {"animal_city", "Town and City"}, {"poke_kalos", "Kalos Pokemon League"}, {"trail_castle", "Hollow Bastion"}};
const char *net_tourney_stage_name(const char *stage) {
    for (size_t i = 0; i < sizeof k_t_stage / sizeof k_t_stage[0]; i++) if (!strcmp(stage, k_t_stage[i][0])) return k_t_stage[i][1];
    return stage;
}
static void t_request(int tid, const uint8_t *op_args, int n) {      /* (any thread) a new request: op u8 + its arguments */
    if (!net_online() || n > (int)sizeof g_t_req) return;
    AcquireSRWLockExclusive(&g_t_lock);
    memcpy(g_t_req, op_args, (size_t)n); g_t_req_n = n; g_t_req_tid = tid ? tid : g_t.focus;
    g_t_seq = (uint16_t)(g_t_seq + 1 ? g_t_seq + 1 : 1);
    g_t.pending = 1;
    ReleaseSRWLockExclusive(&g_t_lock);
    g_t_tx = 0;
}
static void tourney_send(uint64_t t) {                  /* (client thread) */
    uint8_t p[4 + 8 + 2 + 1 + 4 + 4 + sizeof g_t_req];
    AcquireSRWLockShared(&g_t_lock);
    int req = g_t.pending, n = 23, tid = req ? g_t_req_tid : (g_t_focus_want ? (int)g_t_focus_want : g_t.focus);
    hdr(p, T_TOURNEY); s64(p + 4, g_cookie); s16(p + 12, g_t_seq);
    s32(p + 15, (uint32_t)tid); s32(p + 19, (uint32_t)(tid && tid == g_t.focus ? g_t.version : 0));
    if (req) { p[14] = g_t_req[0]; memcpy(p + 23, g_t_req + 1, (size_t)(g_t_req_n - 1)); n += g_t_req_n - 1; }
    else p[14] = 0;
    ReleaseSRWLockShared(&g_t_lock);
    tx(p, n, &g_lobby);
    g_t_tx = t;
}
static void tourney_tick(uint64_t t) {                  /* (client thread, joined) */
    AcquireSRWLockShared(&g_t_lock);
    int req = g_t.pending, in = 0;
    if (g_t.me >= 0 && strcmp(g_t.tstate, "done") && strcmp(g_t.tstate, "cancelled")) in = 1;
    for (int i = 0; i < g_t.n; i++) if (g_t.list[i].signed_up && strcmp(g_t.list[i].state, "done") && strcmp(g_t.list[i].state, "cancelled")) in = 1;
    if (g_t.own_id && strcmp(g_t.own_state, "done")) in = 1;
    if (g_t.w_tid) in = 1;                              /* (lobby 2.7) watching a set: its game's start comes in time */
    int off = g_t.known && g_t.off;
    ReleaseSRWLockShared(&g_t_lock);
    if (req) { if (t - g_t_tx >= 400) tourney_send(t); return; }
    if ((in || t - (uint64_t)g_t_watch < 2500) && t - g_t_tx >= 1000) tourney_send(t);
    else if (!off && t - g_t_tx >= 5000) tourney_send(t);      /* idle: a new tournament is seen */
}
static int t_words(char *s, char out[][24], int max) {  /* the space-separated words of s into out */
    int n = 0; char *ctx = NULL;
    for (char *w = strtok_s(s, " ", &ctx); w && n < max; w = strtok_s(NULL, " ", &ctx)) snprintf(out[n++], 24, "%s", w);
    return n;
}
static void t_rest(const char *line, int skip, char *out, int n) {   /* the text after `skip` words */
    const char *p = line;
    for (int k = 0; k < skip && p; k++) { p = strchr(p, ' '); if (p) p++; }
    snprintf(out, (size_t)n, "%s", p ? p : "");
}
static void tourney_state(const uint8_t *p, int n) {    /* (client thread) a TOURNEY_STATE body */
    if (n < 2) return;
    uint16_t ack = g16(p);
    static char text[6000]; int len = n - 2 < (int)sizeof text - 1 ? n - 2 : (int)sizeof text - 1;
    memcpy(text, p + 2, (size_t)len); text[len] = 0;
    AcquireSRWLockExclusive(&g_t_lock);
    NetTourney old = g_t;
    NetTourney *a = &g_t;
    a->known = 1; a->off = 0; a->err[0] = 0; a->n = 0; a->me = a->set = -1; a->status[0] = 0; a->place = 0;
    a->phase[0] = 0; a->my_turn = a->left = 0; a->stage[0] = 0; a->npool = a->nstruck = 0; a->first = 0;
    a->ready_me = a->ready_them = 0; a->their_chara = 0; a->their_chara_name[0] = 0; a->go = 0; a->opp[0] = 0;
    a->own_id = a->own_in = 0; a->own_state[0] = a->own_name[0] = 0; a->br = 0; a->round = a->set_bo = 0; a->turn_secs = -1;
    a->next_br = 0; a->next_round = 0; a->next_who[0] = 0;
    a->dcw_who = -1; a->dcw_secs = 0; a->review[0] = 0; a->nlog = 0; a->nflags = 0; a->ns_secs = -1; a->ns_me = 0;
    a->w_tid = 0; a->w_set = -1; a->w_go = a->w_game = a->w_on = 0; a->w_seat = 255; a->w_gid = 0; a->w_names[0] = 0; a->sp_gid = 0; a->sp_n = 0;
    a->cut_secs = -1; a->cut_culprit = 0; a->cut_mine = a->cut_theirs = -1; a->cut_cmine = a->cut_ctheirs = 0; a->cut_why[0] = 0; a->spw_n = a->spw_secs = 0;
    a->nads = 0;
    int focus = 0; char *ctx = NULL;
    for (char *line = strtok_s(text, "\n", &ctx); line; line = strtok_s(NULL, "\n", &ctx)) {
        char *rest = strchr(line, ' '); if (rest) *rest++ = 0; else rest = line + strlen(line);
        char cp[300]; snprintf(cp, sizeof cp, "%s", rest);
        if (!strcmp(line, "acct")) sscanf(rest, "%d %d", &a->account, &a->can_create);
        else if (!strcmp(line, "off")) a->off = 1;
        else if (!strcmp(line, "err")) snprintf(a->err, sizeof a->err, "%s", rest);
        else if (!strcmp(line, "t") && a->n < NET_T_LIST) {
            NetTourneyItem *it = &a->list[a->n];
            if (sscanf(rest, "%d %11s %d %d %d", &it->id, it->state, &it->players, &it->signed_up, &it->organizer) == 5) { t_rest(rest, 5, it->name, sizeof it->name); a->n++; }
        } else if (!strcmp(line, "f")) { int ver = 0, chunks = 0; sscanf(rest, "%d %d %d", &focus, &ver, &chunks); }
        else if (!strcmp(line, "me")) {
            char w[6][24]; int k = t_words(cp, w, 6);
            if (k >= 3) {
                a->me = atoi(w[0]); a->set = atoi(w[1]);
                if (a->set >= 0 && k >= 5) { a->side = atoi(w[3]); a->host = atoi(w[4]); }
                else if (a->set < 0) { snprintf(a->status, sizeof a->status, "%s", w[2]); if (k >= 4) a->place = atoi(w[3]); }
            }
        } else if (!strcmp(line, "opp")) snprintf(a->opp, sizeof a->opp, "%s", rest);
        else if (!strcmp(line, "score")) sscanf(rest, "%d %d %d %d", &a->mine, &a->theirs, &a->need, &a->game);
        else if (!strcmp(line, "rules")) sscanf(rest, "%d", &a->rule_stocks);
        else if (!strcmp(line, "phase")) { if (sscanf(rest, "%7s %d %d %d", a->phase, &a->my_turn, &a->left, &a->turn_secs) < 4) a->turn_secs = -1; }
        else if (!strcmp(line, "mt")) {                  /* (2026-11-02) the player's own tournament: id, state, checked in, name */
            if (sscanf(rest, "%d %11s %d", &a->own_id, a->own_state, &a->own_in) == 3) t_rest(rest, 3, a->own_name, sizeof a->own_name);
        }
        else if (!strcmp(line, "ns")) { if (sscanf(rest, "%d %d", &a->ns_secs, &a->ns_me) != 2) a->ns_secs = -1; }   /* (2026-12-05) */
        else if (!strcmp(line, "wt")) {                  /* (lobby 2.7) the set this game watches */
            unsigned g = 0;
            if (sscanf(rest, "%d %d %x %d %d %d %d", &a->w_tid, &a->w_set, &g, &a->w_go, &a->w_game, &a->w_on, &a->w_seat) == 7) { a->w_gid = g; t_rest(rest, 7, a->w_names, sizeof a->w_names); }
            else a->w_tid = 0;
        }
        else if (!strcmp(line, "sp")) { unsigned g = 0; if (sscanf(rest, "%x %d", &g, &a->sp_n) == 2) a->sp_gid = g; }   /* (lobby 2.7) this player's set's watchers */
        else if (!strcmp(line, "dcw")) { if (sscanf(rest, "%d %d", &a->dcw_who, &a->dcw_secs) != 2) a->dcw_who = -1; }   /* (2.6) */
        else if (!strcmp(line, "review")) snprintf(a->review, sizeof a->review, "%s", rest);
        else if (!strcmp(line, "cut")) {                 /* (2.9) a cut game: s left, culprit, stocks, choices, why */
            if (sscanf(rest, "%d %d %d %d %d %d", &a->cut_secs, &a->cut_culprit, &a->cut_mine, &a->cut_theirs, &a->cut_cmine, &a->cut_ctheirs) == 6) t_rest(rest, 6, a->cut_why, sizeof a->cut_why);
            else a->cut_secs = -1;
        }
        else if (!strcmp(line, "an") && a->nads < NET_ADS) {      /* (2026-12-08) a main-menu banner: id tid when style signed art titlelinechips.. */
            NetAd *d = &a->ads[a->nads]; memset(d, 0, sizeof *d);
            if (sscanf(rest, "%d %d %lld %11s %d %43s", &d->id, &d->tid, &d->when, d->style, &d->signed_up, d->art) == 6) {
                static char txt[700]; t_rest(rest, 6, txt, sizeof txt);
                if (!strcmp(d->art, "-")) d->art[0] = 0;
                char *p = txt;
                for (int k = 0; p; k++) {
                    char *e = strchr(p, ''); if (e) *e++ = 0;
                    if (k == 0) snprintf(d->title, sizeof d->title, "%s", p);
                    else if (k == 1) snprintf(d->sub, sizeof d->sub, "%s", p);
                    else if (d->nchips < 3 && p[0]) snprintf(d->chips[d->nchips++], sizeof d->chips[0], "%s", p);
                    p = e;
                }
                if (d->title[0]) a->nads++;
            }
        }
        else if (!strcmp(line, "spw")) { if (sscanf(rest, "%d %d", &a->spw_n, &a->spw_secs) != 2) a->spw_n = 0; }   /* (2.9) */
        else if (!strcmp(line, "log") && a->nlog < 3) snprintf(a->log[a->nlog++], sizeof a->log[0], "%s", rest);
        else if (!strcmp(line, "rv") && a->nflags < NET_T_FLAGS) {     /* (2.6) the organizer: tournament, set, in review, text */
            NetTourneyFlag *f = &a->flags[a->nflags];
            if (sscanf(rest, "%d %d %d", &f->tid, &f->set, &f->review) == 3) { t_rest(rest, 3, f->text, sizeof f->text); a->nflags++; }
        }
        else if (!strcmp(line, "round")) { char br[4] = ""; if (sscanf(rest, "%3s %d %d", br, &a->round, &a->set_bo) == 3) a->br = br[0]; }
        else if (!strcmp(line, "next")) {
            char br[4] = ""; if (sscanf(rest, "%3s %d", br, &a->next_round) == 2 && br[0] != '-') { a->next_br = br[0]; t_rest(rest, 2, a->next_who, sizeof a->next_who); }
        }
        else if (!strcmp(line, "stage")) { snprintf(a->stage, sizeof a->stage, "%s", strcmp(rest, "-") ? rest : ""); }
        else if (!strcmp(line, "pool")) a->npool = t_words(cp, a->pool, NET_T_STAGES);
        else if (!strcmp(line, "struck")) a->nstruck = t_words(cp, a->struck, NET_T_STAGES);
        else if (!strcmp(line, "first")) sscanf(rest, "%d", &a->first);
        else if (!strcmp(line, "ready")) {
            char hex[24] = ""; sscanf(rest, "%d %d %23s", &a->ready_me, &a->ready_them, hex);
            if (strcmp(hex, "-")) { a->their_chara = strtoull(hex, NULL, 16); t_rest(rest, 3, a->their_chara_name, sizeof a->their_chara_name); }
        } else if (!strcmp(line, "go")) sscanf(rest, "%d", &a->go);
    }
    if (focus != a->focus) { a->focus = focus; a->version = 0; a->nent = a->nsets = a->nplaces = a->nprizes = 0; a->tstate[0] = 0; }
    if (a->own_id != focus) a->me = a->set = -1;          /* ("me" is about the player's own tournament: not another one the list looks at) */
    if (ack == g_t_seq) a->pending = 0;
    NetTourney now = *a;
    ReleaseSRWLockExclusive(&g_t_lock);
    /* the player's steps, as popups at each change (owner: every feature for the friends comes with on-screen steps) */
    char m[400];
    if (now.err[0] && strcmp(now.err, old.err)) {
        say("tournament: %s", now.err);
        if (strstr(now.err, "not counted") || strstr(now.err, "connection") || strstr(now.err, "review") || strstr(now.err, "choice") || strstr(now.err, "decides")) menu_popup("Tournament", now.err);
    }
    if (now.set >= 0 && (old.set != now.set || old.game != now.game)) say("tournament: set %d, game %d against %s", now.set, now.game, now.opp);
    if (!now.w_go) g_t_watched_gid = 0;                 /* (lobby 2.7) the watched game's start is over: its next start may be watched */
    if (now.w_tid && (old.w_tid != now.w_tid || old.w_set != now.w_set)) {      /* (lobby 2.7) watching a set now: the steps */
        say("tournament: watching set %d of tournament %d (%s; seat %d)", now.w_set, now.w_tid, now.w_names, now.w_seat);
        if (now.w_on && net_tourney_late_on()) snprintf(m, sizeof m, "You are watching %s.\nTheir game %d is already on: your game joins it now and plays it fast\nuntil it reaches them (a few seconds behind, as in the Ranked Room).\nTo stop: hold B, or Tournament > Bracket > the set > Y.", now.w_names, now.w_game);
        else if (now.w_on) snprintf(m, sizeof m, "You are watching %s.\nTheir game %d is already on: you watch from their next game.\nStay on the main menu (or in the Tournament screen): your game goes to the fight by itself.\nTo stop: Tournament > Bracket > the set > Y.", now.w_names, now.w_game);
        else snprintf(m, sizeof m, "You are watching %s.\nWhen their next game starts your game goes to the fight by itself.\nStay on the main menu (or in the Tournament screen).\nTo stop: Tournament > Bracket > the set > Y.", now.w_names);
        menu_popup("Tournament", m);
    }
    if (old.w_tid && !now.w_tid && old.known) {
        if (InterlockedExchange(&g_t_watch_stop, 0)) say("tournament: stopped watching %s", old.w_names);
        else { say("tournament: the watched set (%s) is over", old.w_names); snprintf(m, sizeof m, "The set %s is over: you are not watching it any more.\nTo watch another one: Tournament > Bracket > a LIVE set > Y.", old.w_names); menu_popup("Tournament", m); }
    }
    if (now.review[0] && !old.review[0]) say("tournament: in review by the organizer: %s", now.review);
    if (now.set >= 0 && now.cut_secs >= 0 && old.cut_secs < 0 && !strcmp(now.phase, "cut")) {      /* (2026-12-06, lobby 2.9) a cut game: the players choose */
        say("tournament: game %d was cut (%s): culprit %d, stocks %d / %d", now.game, now.cut_why, now.cut_culprit, now.cut_mine, now.cut_theirs);
        snprintf(m, sizeof m, "Game %d was cut: %s.\nOpen the Tournament screen and choose:\n  A: play the game again (both of you must choose it)\n  X: dispute it (the organizer or a mod decides)\nIf nobody chooses in %d:%02d, the lobby decides by the stocks and who cut the game.",
                 now.game, now.cut_why[0] ? now.cut_why : "the connection was lost", now.cut_secs / 60, now.cut_secs % 60);
        menu_popup("Tournament", m);
    }
    if (now.nflags > old.nflags && old.known) {          /* the organizer: a set waits for a decision */
        snprintf(m, sizeof m, "A set needs you: %s\nOpen the Tournament screen > Organizer to decide.", now.flags[now.nflags - 1].text);
        menu_popup("Tournament", m);
    }
    if (now.set < 0 && now.me >= 0 && strcmp(now.status, old.status) && old.known) {
        if (!strcmp(now.status, "wait") && old.set >= 0) { snprintf(m, sizeof m, "Set over (%d - %d). Stay in the Tournament screen: your next set appears there when it is ready.", old.mine, old.theirs); menu_popup("Tournament", m); }
        else if (!strcmp(now.status, "out") && old.set >= 0) { snprintf(m, sizeof m, "Set over (%d - %d). You are out of the tournament: thanks for playing!", old.mine, old.theirs); menu_popup("Tournament", m); }
        else if (!strcmp(now.status, "dq")) menu_popup("Tournament", "You were disqualified by the organizer.");
        else if (!strcmp(now.status, "done")) { snprintf(m, sizeof m, "The tournament is over: you placed %d.", now.place); menu_popup("Tournament", m); }
    }
}
static void tourney_doc_parse(int tid, uint32_t ver, char *text) {   /* (client thread) the whole bracket */
    static NetTourney d;                                /* (only its bracket fields are used) */
    memset(&d, 0, sizeof d);
    char *ctx = NULL;
    for (char *line = strtok_s(text, "\n", &ctx); line; line = strtok_s(NULL, "\n", &ctx)) {
        char cp[400]; snprintf(cp, sizeof cp, "%s", line + (line[0] && line[1] ? 2 : 1));
        const char *rest = line[0] && line[1] ? line + 2 : "";
        switch (line[0]) {
        case 'T': { int id; if (sscanf(rest, "%d %11s %9s %d %d %d %d %d", &id, d.tstate, d.seed_mode, &d.bo, &d.bo_top8, &d.bo_finals, &d.bans, &d.stocks) == 8) t_rest(rest, 8, d.organizer, sizeof d.organizer); break; }
        case 'N': snprintf(d.name, sizeof d.name, "%s", rest); break;
        case 'W': d.start_at = strtoll(rest, NULL, 10); break;      /* (2026-12-05) its start time */
        case 'Z': d.nprizes = sscanf(rest, "%d %d %d", &d.prizes[0], &d.prizes[1], &d.prizes[2]); if (d.nprizes < 0) d.nprizes = 0; break;      /* (2026-12-08) its prizes */
        case 'P': if (rest[0] == 's') d.nstarters = t_words(cp + 2, d.starters, NET_T_STAGES); else d.ncps = t_words(cp + 2, d.cps, NET_T_STAGES); break;
        case 'E': if (d.nent < NET_T_MAX) { NetTourneyEntrant *e = &d.ent[d.nent]; int idx; char r[16];
                      if (sscanf(rest, "%d %d %15s", &idx, &e->dq, r) == 3) { e->rating = strcmp(r, "-") ? atoi(r) : -1; t_rest(rest, 3, e->name, sizeof e->name); d.nent++; } } break;
        case 'S': if (d.nsets < NET_T_SETS) { NetTourneySet *s = &d.sets[d.nsets]; char br[4];
                      if (sscanf(rest, "%d %3s %d %d %d %9s %d %d %d %d", &s->id, br, &s->round, &s->p[0], &s->p[1], s->state, &s->winner, &s->score[0], &s->score[1], &s->bo) == 10) { s->br = br[0]; d.nsets++; } } break;
        case 'G': if (d.ngames < NET_T_GAMES) { NetTourneyGame *g = &d.games[d.ngames]; char c0[24], c1[24];       /* (2.6) a game played */
                      if (sscanf(rest, "%d %d %d %23s %23s %23s", &g->set, &g->game, &g->winner, g->stage, c0, c1) == 6) {
                          if (!strcmp(g->stage, "-")) g->stage[0] = 0;
                          g->chara[0] = strcmp(c0, "-") ? strtoull(c0, NULL, 16) : 0; g->chara[1] = strcmp(c1, "-") ? strtoull(c1, NULL, 16) : 0;
                          d.ngames++; } } break;
        case 'L': { int sid, game; char ph[8], st[24];                                         /* (2.6) a set being played now */
                    if (sscanf(rest, "%d %d %7s %23s", &sid, &game, ph, st) == 4)
                        for (int k = 0; k < d.nsets; k++) if (d.sets[k].id == sid) { d.sets[k].live = 1; d.sets[k].live_game = game;
                            snprintf(d.sets[k].live_phase, sizeof d.sets[k].live_phase, "%s", ph); snprintf(d.sets[k].live_stage, sizeof d.sets[k].live_stage, "%s", strcmp(st, "-") ? st : ""); }
                    break; }
        case 'X': { int sid; if (sscanf(rest, "%d", &sid) == 1) for (int k = 0; k < d.nsets; k++) if (d.sets[k].id == sid) d.sets[k].flag = 1; break; }   /* (2.6) waits for the organizer */
        case 'R': if (d.nplaces < NET_T_MAX && sscanf(rest, "%d %d", &d.places[d.nplaces][0], &d.places[d.nplaces][1]) == 2) d.nplaces++; break;
        }
    }
    AcquireSRWLockExclusive(&g_t_lock);
    if (g_t.focus == tid) {
        g_t.version = (int)ver;
        memcpy(g_t.tstate, d.tstate, sizeof d.tstate); memcpy(g_t.seed_mode, d.seed_mode, sizeof d.seed_mode);
        memcpy(g_t.organizer, d.organizer, sizeof d.organizer); memcpy(g_t.name, d.name, sizeof d.name); g_t.start_at = d.start_at;
        g_t.nprizes = d.nprizes; memcpy(g_t.prizes, d.prizes, sizeof d.prizes);
        g_t.bo = d.bo; g_t.bo_top8 = d.bo_top8; g_t.bo_finals = d.bo_finals; g_t.bans = d.bans; g_t.stocks = d.stocks;
        g_t.nstarters = d.nstarters; g_t.ncps = d.ncps; memcpy(g_t.starters, d.starters, sizeof d.starters); memcpy(g_t.cps, d.cps, sizeof d.cps);
        g_t.nent = d.nent; memcpy(g_t.ent, d.ent, sizeof d.ent);
        g_t.nsets = d.nsets; memcpy(g_t.sets, d.sets, sizeof d.sets);
        g_t.ngames = d.ngames; memcpy(g_t.games, d.games, sizeof d.games);
        g_t.nplaces = d.nplaces; memcpy(g_t.places, d.places, sizeof d.places);
    }
    ReleaseSRWLockExclusive(&g_t_lock);
}
static void tourney_doc(const uint8_t *p, int n) {      /* (client thread) a TOURNEY_DOC body: a chunk of the bracket */
    if (n < 10) return;
    uint32_t tid = g32(p), ver = g32(p + 4); int i = p[8], cnt = p[9], len = n - 10;
    if (cnt < 1 || cnt > TD_CHUNKS || i >= cnt || len > TD_CHUNK) return;
    if (tid != g_td_id || ver != g_td_ver || cnt != g_td_n) { g_td_id = tid; g_td_ver = ver; g_td_n = cnt; g_td_got = 0; for (int k = 0; k < TD_CHUNKS; k++) g_td_len[k] = -1; }
    if (g_td_len[i] < 0) { memcpy(g_td_buf[i], p + 10, (size_t)len); g_td_len[i] = len; g_td_got++; }
    if (g_td_got != g_td_n) return;
    static char text[TD_CHUNKS * TD_CHUNK + 1];
    int o = 0;
    for (int k = 0; k < g_td_n; k++) { memcpy(text + o, g_td_buf[k], (size_t)g_td_len[k]); o += g_td_len[k]; }
    text[o] = 0;
    g_td_got = -1;                                      /* (done: the same version again is ignored) */
    tourney_doc_parse((int)tid, ver, text);
}
void net_tourney_get(NetTourney *o) {
    InterlockedExchange64(&g_t_watch, (LONG64)ms_now());
    AcquireSRWLockShared(&g_t_lock);
    *o = g_t;
    ReleaseSRWLockShared(&g_t_lock);
    if (!g_joined) o->known = 0;
}
void net_tourney_peek(NetTourney *o) {
    AcquireSRWLockShared(&g_t_lock);
    *o = g_t;
    ReleaseSRWLockShared(&g_t_lock);
    if (!g_joined) o->known = 0;
}
void net_tourney_look(int tid) { InterlockedExchange(&g_t_focus_want, tid); g_t_tx = 0; }
void net_tourney_create(const char *name, int bo, int bo_top8, int bo_finals, int bans, int stocks, int noshow_min) {
    uint8_t a[1 + 32 + 6]; memset(a, 0, sizeof a);   /* (2026-11-03) + the no-show minutes (0: never); an older lobby ignores it */
    a[0] = 3; memcpy(a + 1, name, strlen(name) < 32 ? strlen(name) : 32);
    a[33] = (uint8_t)bo; a[34] = (uint8_t)bo_top8; a[35] = (uint8_t)bo_finals; a[36] = (uint8_t)bans; a[37] = (uint8_t)stocks;
    a[38] = (uint8_t)(noshow_min < 0 ? 0 : noshow_min > 120 ? 120 : noshow_min);
    say("tournament: making \"%s\"", name);
    t_request(0, a, sizeof a);
}
void net_tourney_simple(int op, int tid) { uint8_t a[1] = {(uint8_t)op}; t_request(tid, a, 1); }
void net_tourney_seed_mode(int tid, int mode) { uint8_t a[2] = {6, (uint8_t)mode}; t_request(tid, a, 2); }
void net_tourney_move(int tid, int from, int to) { uint8_t a[3] = {7, (uint8_t)from, (uint8_t)to}; t_request(tid, a, 3); }
void net_tourney_dq(int tid, int entrant) { uint8_t a[2] = {8, (uint8_t)entrant}; t_request(tid, a, 2); }
void net_tourney_result(int tid, int set, int winner) { uint8_t a[4] = {9, 0, 0, (uint8_t)(int8_t)winner}; s16(a + 1, (uint16_t)set); t_request(tid, a, 4); }
void net_tourney_decide(int tid, int set, int side) { uint8_t a[4] = {17, 0, 0, (uint8_t)(int8_t)side}; s16(a + 1, (uint16_t)set); say("tournament: the organizer's decision on set %d: %d", set, side); t_request(tid, a, 4); }
void net_tourney_hold(int tid, int set) { uint8_t a[3] = {19, 0, 0}; s16(a + 1, (uint16_t)set); t_request(tid, a, 3); }
void net_tourney_cut(int tid, int choice) { uint8_t a[2] = {21, (uint8_t)choice}; say("tournament: the cut game: %s", choice == 1 ? "play it again" : "dispute it"); t_request(tid, a, 2); }
void net_tourney_problem(int reason) {
    AcquireSRWLockShared(&g_t_lock); int tid = g_t.focus; ReleaseSRWLockShared(&g_t_lock);
    uint8_t a[2] = {18, (uint8_t)reason}; say("tournament: reporting a problem (%d)", reason); t_request(tid, a, 2);
}
void net_tourney_stage(int tid, int set, const char *stage) {
    uint8_t a[4 + 32]; int l = (int)strlen(stage); if (l > 32) l = 32;
    a[0] = 10; s16(a + 1, (uint16_t)set); a[3] = (uint8_t)l; memcpy(a + 4, stage, (size_t)l);
    t_request(tid, a, 4 + l);
}
int net_tourney_queued(void) {
    AcquireSRWLockShared(&g_t_lock);
    int q = g_joined && g_t.known && g_t.set >= 0;
    ReleaseSRWLockShared(&g_t_lock);
    return q;
}
int net_tourney_turn(void) {
    AcquireSRWLockShared(&g_t_lock);
    int t = g_joined && g_t.known && g_t.set >= 0 && g_t.go;
    ReleaseSRWLockShared(&g_t_lock);
    return t;
}
void net_tourney_ready(uint64_t chara, int confirm) {
    AcquireSRWLockShared(&g_t_lock);
    int same = g_t.ready_me && g_t_ready_chara == chara && g_t_ready_confirm == confirm, busy = g_t.pending, tid = g_t.focus;
    ReleaseSRWLockShared(&g_t_lock);
    if (same || (busy && g_t_ready_chara == chara && g_t_ready_confirm == confirm)) return;
    g_t_ready_chara = chara; g_t_ready_confirm = confirm;
    uint8_t a[10]; a[0] = 11; s64(a + 1, chara); a[9] = (uint8_t)(confirm != 0);
    say("tournament: ready with fighter %016llx%s", (unsigned long long)chara, confirm ? " (seen the other player's)" : "");
    t_request(tid, a, sizeof a);
}
void net_tourney_unready(void) {
    g_t_ready_confirm = -1;
    AcquireSRWLockShared(&g_t_lock); int tid = g_t.focus; ReleaseSRWLockShared(&g_t_lock);
    uint8_t a[1] = {12}; t_request(tid, a, 1);
}
int net_tourney_match(char *stage, int n, int *stocks) {
    AcquireSRWLockShared(&g_t_lock);
    int ok = g_t.known && g_t.set >= 0 && g_t.stage[0];
    if (ok) { snprintf(stage, (size_t)n, "%s", g_t.stage); *stocks = g_t.rule_stocks > 0 ? g_t.rule_stocks : 3; }
    ReleaseSRWLockShared(&g_t_lock);
    return ok;
}

/* (2026-12-05) the match plumbing of a tournament set, the Ranked Room's way: both ready in the Tournament screen (go),
 * the game goes from the main menu straight to the fight (match_start_now); the handshake searches the lobby by itself
 * (net_arena_queued / net_arena_turn) and the lobby pairs the set's two players; after the game the results, then the
 * main menu again (match_start_back), where the Tournament screen shows the next game's stage step. */
static volatile LONG g_t_in_match;                      /* a tournament game was started from here (until its end) */
static volatile LONG64 g_t_over_at;                     /* when the last one ended (the screen opens again on the main menu) */
static int tourney_pick(uint64_t *chara, char *stage, int n) {
    AcquireSRWLockShared(&g_t_lock);
    int ok = g_joined && g_t.known && g_t.set >= 0 && strcmp(g_t.phase, "review") && g_t_ready_chara;
    if (ok) { *chara = g_t_ready_chara; if (stage) snprintf(stage, (size_t)n, "%s", g_t.stage); }
    ReleaseSRWLockShared(&g_t_lock);
    return ok;
}
int net_tourney_start(void) {                           /* (menu.cpp) both ready: the fight now (1: asked for) */
    int match_start_now(void);
    if (rbn_hs_waiting() || nnhid_pilot_on() || !net_tourney_turn()) return 0;
    if (!match_start_now()) return 0;
    InterlockedExchange(&g_t_in_match, 1);
    say("tournament: both ready: the game goes from the main menu straight to the fight");
    return 1;
}
int net_tourney_in_match(void) { return g_t_in_match != 0; }
/* (2026-12-05, owner: "pick a set in the bracket and watch it, as in the Ranked rooms"; lobby 2.7) any player watches a set
 * being played from the Tournament screen (Bracket > the set > Y). When the set's next game starts (both its players
 * ready: "wt" go) this game goes from the main menu straight to a fight, as a tournament player's does, and its handshake
 * watches the game fed by the fighters through the lobby's group of that game (net_session.c rbs_spectate, the Ranked
 * Room line's way); after it, the main menu and the Tournament screen again, until the set is over. */
static volatile LONG g_t_wready = 1;                   /* (lobby 2.9) this game can go to the watched fight now (the lobby was told) */
void net_tourney_watch(int tid, int set) {
    uint8_t a[4] = {20, 0, 0, (uint8_t)g_t_wready}; s16(a + 1, (uint16_t)(set < 0 ? 0xFFFF : set));
    if (set < 0) { AcquireSRWLockShared(&g_t_lock); tid = g_t.w_tid ? g_t.w_tid : tid; ReleaseSRWLockShared(&g_t_lock); InterlockedExchange(&g_t_watch_stop, 1); }
    say("tournament: %s", set < 0 ? "stop watching" : "watch a set");
    t_request(tid, a, sizeof a);
}
/* (2026-12-06, lobby 2.9, owner: "the others have to wait 1 min for the spectators") the watched set's players wait (up
 * to the tournament's watch_wait) until its watchers are on the main menu, able to go to its next game: the lobby is told
 * whenever that changes (the Tournament screen's frame) */
void net_tourney_watch_ready(int ready) {
    ready = ready ? 1 : 0;
    if (InterlockedExchange(&g_t_wready, ready) == ready) return;
    AcquireSRWLockShared(&g_t_lock); int tid = g_t.w_tid, set = g_t.w_set; ReleaseSRWLockShared(&g_t_lock);
    if (!tid || set < 0) return;
    uint8_t a[4] = {20, 0, 0, (uint8_t)ready}; s16(a + 1, (uint16_t)set);
    say("tournament: the watched set: this game is %s", ready ? "ready for its next game" : "not on the main menu (its players wait up to a minute)");
    t_request(tid, a, sizeof a);
}
int net_tourney_watch_start(void) {
    int match_start_now(void);
    AcquireSRWLockShared(&g_t_lock);
    int late = g_t.w_on && !g_t.w_go && net_tourney_late_on();      /* (2026-12-09) the set's game is on already: joined, caught up at x4 */
    int ok = g_joined && g_t.known && g_t.w_tid && (g_t.w_go || late) && g_t.w_gid && g_t.set < 0;
    uint32_t gid = g_t.w_gid; int seat = g_t.w_seat, game = g_t.w_game; char names[80]; snprintf(names, sizeof names, "%s", g_t.w_names);
    ReleaseSRWLockShared(&g_t_lock);
    if (!ok || g_t_in_match || gid == g_t_watched_gid || gid == g_t_entered_gid || rbn_hs_waiting() || nnhid_pilot_on()) return 0;
    g_t_wpend_gid = gid; g_t_wpend_seat = seat;
    g_t_late_gid = late ? gid : 0;
    if (!match_start_now()) { g_t_wpend_gid = 0; g_t_late_gid = 0; return 0; }
    g_t_watched_gid = g_t_entered_gid = gid;
    InterlockedExchange(&g_t_in_match, 1);
    if (late) say("tournament: game %d of %s is on already: this game goes from the main menu to join it in progress (group %08x, seat %d; it plays fast until it reaches the players)", game, names, gid, seat);
    else say("tournament: game %d of %s starts: this game goes from the main menu to watch it (group %08x, seat %d)", game, names, gid, seat);
    return 1;
}
uint32_t net_tourney_late_gid(void) { return g_t_late_gid; }
int net_tourney_watch_pending(uint32_t *gid, int *seat) {
    if (!g_t_in_match || !g_t_wpend_gid) return 0;
    *gid = g_t_wpend_gid; *seat = g_t_wpend_seat;
    return 1;
}
int net_tourney_spec(uint32_t *gid, int *n) {
    AcquireSRWLockShared(&g_t_lock);
    int ok = g_joined && g_t.known && g_t.set >= 0 && g_t.sp_gid;
    if (ok) { *gid = g_t.sp_gid; *n = g_t.sp_n; }
    ReleaseSRWLockShared(&g_t_lock);
    return ok;
}
long long net_tourney_over_ms(void) { return g_t_over_at ? (long long)(ms_now() - (uint64_t)g_t_over_at) : -1; }
static int tourney_match_over(void) {
    if (!InterlockedExchange(&g_t_in_match, 0)) return 0;
    g_t_wpend_gid = 0;                                  /* (lobby 2.7) a watched game: over too */
    InterlockedExchange64(&g_t_over_at, (LONG64)ms_now());
    g_t_ready_confirm = -1;                             /* (the next game: ready again) */
    int match_start_back(void);
    if (match_start_back()) say("tournament: the game is over: after the results, back to the main menu (the Tournament screen)");
    nnhid_pilot(1);                                     /* (A through the results, as in the Ranked Room: the next game is set up on the Tournament screen) */
    g_t_tx = 0;
    return 1;
}
static void mm_state(const uint8_t *p, int n, uint64_t t) {    /* (client thread) a MATCH_STATE body (n bytes) */
    uint32_t id = g32(p);
    int st = p[4], role = p[5], flags = p[6];
    if (id != g_mm_id || st > MM_EXPIRED) return;
    char name[NAME_LEN + 1];
    for (int k = 0; k < NAME_LEN; k++) name[k] = p[11 + k] && p[11 + k] < 0x20 ? '?' : (char)p[11 + k];
    name[NAME_LEN] = 0;
    if (!name[0]) snprintf(name, sizeof name, "the other player");
    AcquireSRWLockExclusive(&g_mm_lock);
    int was = g_mm.state, want = g_mm_want;
    if (!want) {                                        /* cancelled (or over): the lobby's IDLE ends the cancel; anything else is late */
        if (st == MM_IDLE) InterlockedExchange(&g_mm_cancel, 0);
        ReleaseSRWLockExclusive(&g_mm_lock);
        return;
    }
    int open_before = g_mm.room_open;
    g_mm.state = st;
    g_mm.role = role;
    g_mm.room_open = flags & 1;
    g_mm.peer = g32(p + 7);
    memcpy(g_mm.peer_name, name, sizeof g_mm.peer_name);
    g_mm.searching = g16(p + 43);
    g_mm.players = g16(p + 45);
    g_mm.waited_s = g16(p + 47);
    int room_new = st == MM_MATCHED && role == MM_ROLE_JOIN && g_mm.room_open && (!open_before || was != MM_MATCHED) && !g_mm_room_said;
    if (room_new) g_mm_room_said = 1;
    int rbk = g_mm.kind == 2;
    if (rbk && (st == MM_MATCHED || st == MM_TOGETHER) && g_mm.peer) g_rb_match_peer = g_mm.peer;
    int direct_at = rbk && st == MM_MATCHED && g_mm.peer && n >= 49 + 7 && p[49] == 'A';
    ReleaseSRWLockExclusive(&g_mm_lock);
    if (direct_at) rbd_set(g32(p + 7), g32(p + 50), g16(p + 54));     /* (the opponent's address: the match goes player to player) */
    if (rbk && st == MM_MATCHED && was != MM_MATCHED) {          /* (2026-11-03) every rollback pairing says whether the lobby gave the address */
        char a[16];
        if (direct_at) say("match: the lobby gave the opponent's address %s:%u (direct path %s now)", ip_text(g32(p + 50), a), g16(p + 54), net_rb_direct() ? "answering" : "not answering yet");
        else say("match: the lobby gave NO address for a direct connection (this match goes through the lobby until the old direct path answers)");
    }
    if (st >= MM_TIMEOUT) InterlockedExchange(&g_mm_want, 0);
    (void)t;
    if (rbk) {                                          /* (R3 net3) a rollback-match search: rb_net.c's box shows every step; log lines + a mark only */
        if (st == MM_MATCHED && was != MM_MATCHED) { uint32_t ip = g32(p + 7);
            say("match: matched with %s (10.13.%u.%u) for a rollback match: this game is player %d", name, ip >> 8 & 255, ip & 255, role == MM_ROLE_HOST ? 1 : 2); input_mark("match:rb"); }
        else if (st != was && st >= MM_TIMEOUT) {
            static const char *line[] = {"", "", "", "no opponent found in time", "the other player cancelled or left", "both games exchange rollback messages", "the match expired"};
            say("match (rollback): %s%s%s", line[st], st == MM_TIMEOUT ? "" : ": ", st == MM_TIMEOUT ? "" : name);
        } else if (st == MM_SEARCHING && was == MM_ASKING) say("match: the lobby is searching for a rollback match (%d of %d players of this build searching)", g16(p + 43), g16(p + 45));
        return;
    }
    char text[256], title[96];
    if (st == MM_MATCHED && was != MM_MATCHED) {
        uint32_t ip = g32(p + 7);
        say("match: matched with %s (10.13.%u.%u): %s", name, ip >> 8 & 255, ip & 255, role == MM_ROLE_HOST ? "this game hosts" : "this game joins their room");
        snprintf(title, sizeof title, "Matched with %s", name);
        if (role == MM_ROLE_HOST) {
            snprintf(text, sizeof text, "You host: Local Wireless > Create Room (or keep your open room).\nAccept %s's request when it appears.", name);
            input_mark("match:host");
        } else if (flags & 1) {
            snprintf(text, sizeof text, "%s hosts and their room is open:\nLocal Wireless > Rooms List, their room is first. Join it.", name);
            input_mark("match:join");
        } else {
            snprintf(text, sizeof text, "%s hosts: open Local Wireless > Rooms List,\ntheir room will be first as soon as they create it.", name);
            input_mark("match:join");
        }
        menu_popup(title, text);
        if (room_new) { say("match: %s's room is open", name); input_mark("match:room-open"); }
    } else if (room_new) {
        say("match: %s's room is open", name);
        snprintf(title, sizeof title, "%s's room is open", name);
        menu_popup(title, "Local Wireless > Rooms List: their room is first. Join it.");
        input_mark("match:room-open");
    } else if (st != was && st >= MM_TIMEOUT) {
        static const char *line[] = {"", "", "", "no opponent found in time", "the other player cancelled or left", "both in the same room", "the match expired (no room together in time)"};
        say("match: %s%s%s", line[st], st == MM_TIMEOUT ? "" : ": ", st == MM_TIMEOUT ? "" : name);
        if (st == MM_TIMEOUT) menu_popup("No opponent found", "Nobody with your version and mods searched in time.\nTry again later (F1 > Online > Find an opponent), or create a room.");
        else if (st == MM_PEER_LEFT) { snprintf(title, sizeof title, "Match with %s cancelled", name); menu_popup(title, "They cancelled or left the lobby. F1 > Online > Find an opponent searches again."); }
        else if (st == MM_TOGETHER) { snprintf(title, sizeof title, "In a room with %s", name); menu_popup(title, "Have a good match!"); input_mark("match:together"); }
        else { snprintf(title, sizeof title, "Match with %s expired", name); menu_popup(title, "You did not meet in a room in time. F1 > Online > Find an opponent searches again."); }
    } else if (st == MM_SEARCHING && was == MM_ASKING) say("match: the lobby is searching (%d of %d players of this build searching)", g16(p + 43), g16(p + 45));
}

/* ---------------------------------------------------------------- the client thread */
static uint32_t outbound_ip(void) {                 /* the address this PC goes out on (no packet is sent) */
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {0};
    int len = sizeof a;
    uint32_t ip = 0;
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    inet_pton(AF_INET, "192.0.2.1", &a.sin_addr);  /* (TEST-NET-1: only the route is looked up) */
    if (s != INVALID_SOCKET && !connect(s, (struct sockaddr *)&a, sizeof a) && !getsockname(s, (struct sockaddr *)&a, &len)) ip = ntohl(a.sin_addr.s_addr);
    if (s != INVALID_SOCKET) closesocket(s);
    return ip;
}

static int lookup(const char *text, uint16_t default_port, struct sockaddr_in *out) {     /* "host[:port]" */
    char host[256];
    snprintf(host, sizeof host, "%s", text);
    uint16_t port = default_port;
    char *colon = strrchr(host, ':');
    if (colon) { *colon = 0; if (atoi(colon + 1) > 0) port = (uint16_t)atoi(colon + 1); }
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) || !res) return 0;
    *out = *(struct sockaddr_in *)res->ai_addr;
    out->sin_port = htons(port);
    freeaddrinfo(res);
    return 1;
}
static int test_loopback(void) {                /* SSBU_ONLINE_LOOPBACK=1 (test runs): every socket on 127.0.0.1 only, so the many
                                                 * test exes of one PC do not each raise the Windows firewall prompt */
    static int v = -1; if (v < 0) { const char *e = getenv("SSBU_ONLINE_LOOPBACK"); v = e && e[0] == '1'; } return v;
}
static void bind_client(int loopback_only) {    /* (client thread) binds g_sock; loopback_only: the lobby is on this PC */
    if (test_loopback()) loopback_only = 1;
    g_loopback = loopback_only;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(g_local_port);
    a.sin_addr.s_addr = loopback_only ? htonl(INADDR_LOOPBACK) : INADDR_ANY;
    if (bind(g_sock, (struct sockaddr *)&a, sizeof a)) say("cannot bind UDP port %u (error %d)", g_local_port, WSAGetLastError());
    int len = sizeof a;
    if (!getsockname(g_sock, (struct sockaddr *)&a, &len)) g_lan_port = ntohs(a.sin_port);
    g_lan_ip = loopback_only ? INADDR_LOOPBACK : outbound_ip();
}
static int resolve(void) {
    if (!lookup(g_server, VNET_DEFAULT_PORT, &g_lobby)) return 0;
    bind_client((ntohl(g_lobby.sin_addr.s_addr) >> 24) == 127);      /* (lobby on this PC: loopback only) */
    return 1;
}

/* ---------------------------------------------------------------- no server: room codes, STUN, the in-game lobby */
#include "net_minilobby.c"                      /* the lobby of tools_net/ssbu_lobby.py in C: runs inside the host's game */
#ifdef _WIN32
#include "net_upnp.c"                           /* UPnP-IGD port mapping (HOST mode, online_upnp) */
#else
#include "net_upnp_posix.c"                     /* no UPnP here: the port is forwarded by hand */
#endif

/* A room code is an IPv4 address and a UDP port (6 bytes) in Crockford base32: 10 characters, shown as XXXXX-XXXXX.
 * Reading it ignores '-', spaces and case; O reads as 0, I and L as 1. "a.b.c.d:port" is accepted as well. */
static const char B32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
static void code_of(uint32_t ip, uint16_t port, char *out) {   /* out: 12 bytes */
    uint64_t v = (uint64_t)ip << 16 | port;
    char t[10];
    for (int i = 9; i >= 0; i--) { t[i] = B32[v & 31]; v >>= 5; }
    memcpy(out, t, 5); out[5] = '-'; memcpy(out + 6, t + 5, 5); out[11] = 0;
}
static int code_read(const char *s, struct sockaddr_in *out) {
    if (strchr(s, '.')) return lookup(s, VNET_DEFAULT_PORT, out);
    uint64_t v = 0;
    int n = 0;
    for (; *s; s++) {
        int c = toupper((unsigned char)*s), d;
        if (c == '-' || c == ' ') continue;
        if (c == 'O') c = '0'; else if (c == 'I' || c == 'L') c = '1';
        const char *k = strchr(B32, c);
        if (!k || !c) return 0;
        d = (int)(k - B32);
        v = v << 5 | (uint64_t)d;
        n++;
    }
    if (n != 10 || !(v & 0xffff)) return 0;
    memset(out, 0, sizeof *out);
    out->sin_family = AF_INET;
    out->sin_addr.s_addr = htonl((uint32_t)(v >> 16));
    out->sin_port = htons((uint16_t)v);
    return 1;
}
static char g_room_code[64];
static char g_lan_code[16], g_upnp_text[192];           /* U1 (the Online page of the settings menu): HOST mode's code for the same network, the UPnP result */
const char *net_room_code(void) { return g_room_code; }
const char *net_lan_code(void) { return g_lan_code; }
const char *net_upnp_result(void) { return g_upnp_text; }
int net_mode(void) { configure(); return g_mode; }

/* STUN (RFC 5389) Binding request from socket s: the public address the router gives that socket's port. 0 = no answer. */
static int stun_query(SOCKET s, uint32_t *ip, uint16_t *port) {
    struct sockaddr_in srv;
    if (!g_stun[0] || !lookup(g_stun, 3478, &srv)) return 0;
    uint8_t q[20] = {0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42}, r[512];
    for (int i = 8; i < 20; i++) q[i] = (uint8_t)rnd64();
    for (int tries = 0; tries < 3; tries++) {
        sendto(s, (const char *)q, sizeof q, 0, (struct sockaddr *)&srv, sizeof srv);
        uint64_t until = ms_now() + 700;
        while (ms_now() < until) {
            struct sockaddr_in from; int fl = sizeof from;
            int n = recvfrom(s, (char *)r, sizeof r, 0, (struct sockaddr *)&from, &fl);
            if (n < 20 || r[0] != 1 || r[1] != 1 || memcmp(r + 4, q + 4, 16)) continue;
            for (int o = 20; o + 4 <= n;) {                 /* attributes: 0x20 XOR-MAPPED-ADDRESS, 0x01 MAPPED-ADDRESS */
                int type = g16(r + o), len = g16(r + o + 2);
                if (o + 4 + len > n) break;
                if ((type == 0x20 || type == 0x01) && len >= 8 && r[o + 5] == 1) {
                    *port = g16(r + o + 6); *ip = g32(r + o + 8);
                    if (type == 0x20) { *port ^= 0x2112; *ip ^= 0x2112a442u; }
                    return 1;
                }
                o += 4 + ((len + 3) & ~3);
            }
        }
    }
    return 0;
}
static SOCKET udp_socket(uint32_t ip, uint16_t port, int timeout_ms) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(ip); a.sin_port = htons(port);
    DWORD to = (DWORD)timeout_ms, bytes = 0; BOOL off = FALSE;
    net_set_rcvtimeo(s, to);
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &bytes, NULL, NULL);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { closesocket(s); return INVALID_SOCKET; }
    return s;
}
static const char *ip_text(uint32_t ip, char *b) { snprintf(b, 16, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255); return b; }

static uint16_t g_upnp_mapped;
static void upnp_cleanup(void) { if (g_upnp_mapped) upnp_unmap_udp(g_upnp_mapped); }
/* (2026-11-11) LOBBY mode: the router is asked (UPnP) to forward this game's UDP port too. A router that lets in only the
 * address and port this game sent to dropped every packet of a player whose own router changes the port per destination
 * (a Linux friend: "straight to the opponent sent 1080, received 0", the whole match through the lobby at 177 ms): with
 * the port forwarded, his packets arrive from whatever port, and learn_cand answers there. In a thread of its own (the
 * router's answer takes up to seconds; the lobby is joined meanwhile). online_upnp = off: not asked. */
static DWORD WINAPI lobby_upnp_thread(LPVOID arg) {
    (void)arg;
    char why[128] = "", ext[32] = "";
    uint16_t port = g_lan_port;
    if (upnp_map_udp(port, g_lan_ip, "SSBU online", ext, sizeof ext, why, sizeof why)) {
        g_upnp_mapped = port; atexit(upnp_cleanup);
        say("lobby: UPnP: the router forwards UDP port %u to this PC%s%s (other players reach this game directly, whatever their router does)", port, ext[0] ? ", public address " : "", ext);
        snprintf(g_upnp_text, sizeof g_upnp_text, "UPnP: the router forwards UDP port %u to this PC", port);
    } else {
        say("lobby: UPnP: %s (direct paths by punching only)", why);
        snprintf(g_upnp_text, sizeof g_upnp_text, "UPnP: %s", why);
    }
    return 0;
}
/* (2026-11-11, second try) asked from a thread of its own after the JOIN, the router answered "port in use": it keeps the
 * port of a packet's sender, so the JOIN to the lobby had already taken that outside port for its own NAT entry. Now it
 * is asked here, on the client thread, BEFORE the first packet leaves the socket (at most UPNP_WAIT_MS, while the game is
 * still loading: the lobby is joined that much later, nothing waits for it). */
static void lobby_upnp(void) {
    if (!g_upnp || g_loopback || !g_lan_ip || !g_lan_port) return;
    lobby_upnp_thread(NULL);
}
static int start_host(void) {                   /* HOST mode: the lobby in this game, its code, the NAT opened if we can */
    uint16_t port = g_host_port;
    uint32_t lan = outbound_ip(), pub = 0;
    uint16_t pub_port = 0;
    char a[16], b[16], why[128] = "", ext[32] = "";
    SOCKET probe = udp_socket(test_loopback() ? INADDR_LOOPBACK : 0, port, 300);                  /* STUN from the lobby's own port, before the lobby takes it */
    if (probe == INVALID_SOCKET) { say("host: UDP port %u is in use: set another with online_port", port); return 0; }
    int stun_ok = stun_query(probe, &pub, &pub_port);
    closesocket(probe);
    if (!minilobby_start(test_loopback() ? INADDR_LOOPBACK : 0, port, 1)) { say("host: cannot start the lobby on UDP port %u", port); return 0; }
    int mapped = 0;
    if (g_upnp && lan) {
        mapped = upnp_map_udp(port, lan, "SSBU online room", ext, sizeof ext, why, sizeof why);
        if (mapped) { g_upnp_mapped = port; atexit(upnp_cleanup); say("host: UPnP: the router forwards UDP port %u to this PC%s%s", port, ext[0] ? ", public address " : "", ext);
                      snprintf(g_upnp_text, sizeof g_upnp_text, "UPnP: the router forwards UDP port %u to this PC%s%s", port, ext[0] ? ", public address " : "", ext); }
        else { say("host: UPnP: %s", why); snprintf(g_upnp_text, sizeof g_upnp_text, "UPnP: %s", why); }
        if (mapped && !pub && ext[0] && strcmp(ext, "0.0.0.0")) { struct in_addr x; if (inet_pton(AF_INET, ext, &x) == 1) { pub = ntohl(x.s_addr); pub_port = port; } }
    }
    if (!(g_upnp && lan)) snprintf(g_upnp_text, sizeof g_upnp_text, "UPnP: %s", g_upnp ? "no local address" : "off (online_upnp = off)");
    if (stun_ok) say("host: STUN %s: public address %s:%u", g_stun, ip_text(pub, a), pub_port);
    else if (g_stun[0]) say("host: STUN %s: no answer", g_stun);
    char code[16], lan_code[16];
    code_of(lan ? lan : 0x7f000001u, port, lan_code);
    snprintf(g_lan_code, sizeof g_lan_code, "%s", lan_code);
    if (pub) {
        code_of(pub, mapped ? port : pub_port, code);
        snprintf(g_room_code, sizeof g_room_code, "%s", code);
        say("host: ROOM CODE %s (internet, %s:%u); on the same network: %s (%s:%u)", code, ip_text(pub, a), mapped ? port : pub_port, lan_code, ip_text(lan, b), port);
        if (!mapped && pub != lan)
            say("host: no port mapping: if the other player cannot join, forward UDP port %u to %s on the router, or set online_peer = <the joiner's code>, or use lobby mode", port, ip_text(lan, b));
    } else {
        snprintf(g_room_code, sizeof g_room_code, "%s", lan_code);
        say("host: ROOM CODE %s (this network only, %s:%u: the public address is not known)", lan_code, ip_text(lan ? lan : 0x7f000001u, b), port);
    }
    for (char *s = g_peer; *s;) {                             /* online_peer = code[,code...]: open our NAT towards them */
        char one[64]; size_t k = strcspn(s, ", ;");
        snprintf(one, sizeof one, "%.*s", (int)k, s);
        struct sockaddr_in at;
        if (one[0] && code_read(one, &at)) { minilobby_open_to(&at); say("host: sending NAT-opening datagrams to the joiner %s", one); }
        s += k; while (*s == ',' || *s == ' ' || *s == ';') s++;
    }
    g_lobby.sin_family = AF_INET; g_lobby.sin_addr.s_addr = htonl(INADDR_LOOPBACK); g_lobby.sin_port = htons(port);
    bind_client(1);
    return 1;
}

/* LAN mode: beacon "SU" 1 15: lobby id u64, lobby port u16, code[32], build[40] (multicast + broadcast, every second). */
#define T_BEACON 15
#define BEACON_GROUP "239.255.13.13"
static volatile LONG64 g_lan_lobby_id;          /* our own in-game lobby (0: none) */
static uint16_t g_lan_lobby_port;
static struct { SRWLOCK lock; struct sockaddr_in at; uint64_t id, cur; int pending, prio, cur_prio; } g_switch = {SRWLOCK_INIT};   /* cur: the id of the lobby this game (not a lobby itself) is in or going to */
static SOCKET g_beacon = INVALID_SOCKET;
static SOCKET beacon_socket(void) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    BOOL yes = TRUE; DWORD to = 200, bytes = 0, off = FALSE; int ttl = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof yes);
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof yes);
    net_set_rcvtimeo(s, to);
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &bytes, NULL, NULL);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET; a.sin_port = htons(VNET_BEACON_PORT); a.sin_addr.s_addr = test_loopback() ? htonl(INADDR_LOOPBACK) : INADDR_ANY;
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { closesocket(s); return INVALID_SOCKET; }
    struct ip_mreq m = {0};
    inet_pton(AF_INET, BEACON_GROUP, &m.imr_multiaddr);
    m.imr_interface.s_addr = INADDR_ANY;
    setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&m, sizeof m);
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&ttl, sizeof ttl);
    yes = TRUE; setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, (const char *)&yes, sizeof yes);
    return s;
}
/* After build[40] the beacon may carry 'V' + the lobby game's runtime version[24] (boot.c ssbu_version; an older game sends
 * none and reads only the part before). Different versions still play together; the player is told which one is older. */
#define BEACON_BASE (4 + 8 + 2 + NAME_LEN + BUILD_LEN)
#define VER_LEN 24
static void version_check(const char *theirs) {      /* (beacon thread) the version of the network's lobby game */
    const char *ssbu_version(void), *mine = ssbu_version();
    static char last[VER_LEN + 1];
    static uint64_t next;
    if (!theirs[0] || !strcmp(theirs, "dev") || !strcmp(mine, "dev") || !strncmp(theirs, mine, VER_LEN)) { last[0] = 0; return; }     /* (the beacon carries VER_LEN characters) */
    uint64_t t = ms_now();
    int older_here = strcmp(theirs, mine) > 0;
    /* (tester 2026-10-31: two friends playing on one PC got it every 30 s from another friend's older lobby on Radmin) the
     * lobby's game older: told once (nothing this player can do about it); this game older: again every 10 minutes */
    if (!strcmp(theirs, last) && (!older_here || t < next)) return;
    snprintf(last, sizeof last, "%s", theirs); next = t + 600000;
    char text[400];
    if (older_here)
        snprintf(text, sizeof text, "Your game is OLDER than the lobby's (the player who opened first).\nYours: %s\nLobby: %s\n"
                 "Close the game and open Play SSBU.bat: it updates by itself.", mine, theirs);
    else
        snprintf(text, sizeof text, "The lobby's game (the player who opened first) is OLDER than yours.\nYours: %s\nLobby: %s\n"
                 "That player should close the game and open Play SSBU.bat: it updates by itself.", mine, theirs);
    say("version: the lobby's game is %s, this one %s", theirs, mine);
    menu_popup("Different version", text);
}
/* (room, 2026-10-30) after the 'V' block: 'R' + u8 1 = this lobby has a player's room (or is getting one): the games of its
 * build move to it at once, joined or not, and a lobby without a room hands over to it (the host's PC carries the room) */
static int beacon_read(const uint8_t *p, int n, uint64_t *id, uint16_t *port, char *ver, int *prio) {   /* 1: a lobby of our code and build */
    ver[0] = 0; *prio = 0;
    if (n < BEACON_BASE || p[0] != 'S' || p[1] != 'U' || p[2] != PROTO || p[3] != T_BEACON) return 0;
    char code[NAME_LEN + 1] = "", build[BUILD_LEN + 1] = "";
    memcpy(code, p + 14, NAME_LEN); memcpy(build, p + 14 + NAME_LEN, BUILD_LEN);
    if (strcmp(code, g_code)) return 0;     /* O1: any build (it used to be ours only): its lobby lists the rooms of every build, the
                                               * joins stay within one build (the lobby parts players by build and code) */
    (void)build;
    if (n >= BEACON_BASE + 1 + VER_LEN && p[BEACON_BASE] == 'V') {
        int k = 0;
        for (; k < VER_LEN && p[BEACON_BASE + 1 + k]; k++) ver[k] = p[BEACON_BASE + 1 + k] >= 0x21 && p[BEACON_BASE + 1 + k] < 0x7f ? (char)p[BEACON_BASE + 1 + k] : '?';
        ver[k] = 0;
    }
    if (n >= BEACON_BASE + 1 + VER_LEN + 2 && p[BEACON_BASE + 1 + VER_LEN] == 'R' && !strncmp(build, g_build, BUILD_LEN)) *prio = p[BEACON_BASE + 2 + VER_LEN] == 1;
    *id = g64(p + 4); *port = g16(p + 12);
    return *id != 0 && *port != 0;
}
static DWORD WINAPI beacon_thread(LPVOID unused) {    /* sends our lobby's beacon; hears the others' (one lobby per network) */
    (void)unused;
    const char *ssbu_version(void);
    uint8_t p[BEACON_BASE + 1 + VER_LEN + 2] = {0}, r[256];
    int prio;
    char ver[VER_LEN + 1];
    struct sockaddr_in grp = {0}, bc = {0};
    grp.sin_family = bc.sin_family = AF_INET;
    grp.sin_port = bc.sin_port = htons(VNET_BEACON_PORT);
    inet_pton(AF_INET, BEACON_GROUP, &grp.sin_addr);
    bc.sin_addr.s_addr = INADDR_BROADCAST;
    uint64_t last = 0;
    for (;;) {
        uint64_t t = ms_now(), mine = (uint64_t)g_lan_lobby_id;
        if (mine && t - last >= 1000) {
            hdr(p, T_BEACON); s64(p + 4, mine); s16(p + 12, g_lan_lobby_port);
            memcpy(p + 14, g_code, strlen(g_code)); memcpy(p + 14 + NAME_LEN, g_build, strlen(g_build));
            p[BEACON_BASE] = 'V'; strncpy((char *)p + BEACON_BASE + 1, ssbu_version(), VER_LEN);
            p[BEACON_BASE + 1 + VER_LEN] = 'R'; p[BEACON_BASE + 2 + VER_LEN] = (uint8_t)(g_lan_room_prio ? 1 : 0);
            sendto(g_beacon, (const char *)p, sizeof p, 0, (struct sockaddr *)&grp, sizeof grp);
            sendto(g_beacon, (const char *)p, sizeof p, 0, (struct sockaddr *)&bc, sizeof bc);
            last = t;
        }
        struct sockaddr_in from; int fl = sizeof from; uint64_t id; uint16_t port;
        int n = recvfrom(g_beacon, (char *)r, sizeof r, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0 || !beacon_read(r, n, &id, &port, ver, &prio) || id == mine) continue;
        if (!mine && (!g_switch.cur || id == g_switch.cur)) version_check(ver);      /* the lobby this game is in (or going to) */
        /* another lobby on this network: the one with the smaller id stays; ours goes if nobody but us is in it and we are
         * in no Local Wireless room (otherwise both stay: their rooms are listed by each lobby to its own players) */
        int players = 0, rooms = 0;
        if (mine) minilobby_counts(&players, &rooms);
        /* (room) a lobby with a player's room wins over one without, whatever the ids and the players: they all move to it */
        int mine_prio = mine && g_lan_room_prio;
        if (mine && prio != mine_prio) { if (mine_prio) continue; }
        else if (mine && (id > mine || players > 1 || nnldn_players())) continue;
        /* (2026-10-29: three players, two lobbies on the network) a game that is not a lobby took every beacon it heard as the
         * lobby to join: with two lobbies it went from one to the other at each beacon and was disconnected each time. Now it
         * stays in the lobby it is in while it is joined; not joined, it goes to a lobby of a smaller id (the one that stays,
         * as above) or, when its lobby has not let it in for GONE_AFTER_MS (a firewall in front of that lobby), to another. */
        if (!mine && g_switch.cur && id != g_switch.cur && !(prio && !g_switch.cur_prio) && (g_joined || (id > g_switch.cur && ms_now() - g_unjoined_since < GONE_AFTER_MS))) continue;
        if (!mine && g_switch.cur && id != g_switch.cur && g_switch.cur_prio && !prio) continue;      /* (in a room's lobby: never back to one without) */
        AcquireSRWLockExclusive(&g_switch.lock);
        if (g_switch.id != id) { g_switch.at = from; g_switch.at.sin_port = htons(port); g_switch.id = id; g_switch.prio = prio; g_switch.pending = 1; }
        else if (id == g_switch.cur) g_switch.cur_prio = prio;      /* (the room of our lobby opened or closed) */
        ReleaseSRWLockExclusive(&g_switch.lock);
    }
}
static int lan_become_lobby(void) {             /* (client thread) this game runs the network's lobby and announces it */
    uint16_t port = minilobby_start(test_loopback() ? INADDR_LOOPBACK : 0, 0, 1);
    if (!port) { say("lan: cannot start a lobby"); return 0; }
    g_lan_lobby_port = port;
    InterlockedExchange64(&g_lan_lobby_id, (LONG64)(rnd64() >> 1 | 1));
    g_lobby.sin_family = AF_INET; g_lobby.sin_addr.s_addr = htonl(INADDR_LOOPBACK); g_lobby.sin_port = htons(port);
    say("lan: no lobby on this network: this game is the lobby (UDP port %u, beacon on port %u)", port, VNET_BEACON_PORT);
    return 1;
}
static int start_lan(void) {                    /* LAN mode: find the network's lobby for 1.5 s; none -> run it here */
    char a[16];
    g_beacon = beacon_socket();
    if (g_beacon == INVALID_SOCKET) { say("lan: cannot open the beacon port %u", VNET_BEACON_PORT); return 0; }
    HANDLE th = CreateThread(NULL, 0, beacon_thread, NULL, 0, NULL);
    if (th) { SetThreadDescription(th, L"online lan beacon"); CloseHandle(th); }
    Sleep(1500 + (DWORD)(rnd64() % 500));
    AcquireSRWLockExclusive(&g_switch.lock);
    int found = g_switch.pending;
    if (found) { g_lobby = g_switch.at; g_switch.cur = g_switch.id; g_switch.pending = 0; }
    ReleaseSRWLockExclusive(&g_switch.lock);
    if (found) { bind_client(0); say("lan: found the lobby of this network at %s:%u", ip_text(ntohl(g_lobby.sin_addr.s_addr), a), ntohs(g_lobby.sin_port)); return 1; }
    bind_client(0);
    return lan_become_lobby();
}
static void lan_switch_if_asked(void) {         /* (client thread) another network lobby won: join it */
    if (g_mode != NET_MODE_LAN) return;
    AcquireSRWLockExclusive(&g_switch.lock);
    int go = g_switch.pending;
    struct sockaddr_in at = g_switch.at;
    g_switch.pending = 0;
    if (go) { g_switch.cur = g_switch.id; g_switch.cur_prio = g_switch.prio; }
    int prio = g_switch.prio;
    ReleaseSRWLockExclusive(&g_switch.lock);
    if (!go || same_at(&at, &g_lobby)) return;
    char a[16];
    if (g_lan_lobby_id) { InterlockedExchange64(&g_lan_lobby_id, 0); minilobby_stop(); }
    if (g_lan_room_prio) { InterlockedExchange(&g_lan_room_prio, 0); InterlockedExchange(&g_ar_making, 0); }     /* (another room's lobby won: ours is gone) */
    if (prio) say("lan: a player opened a room: its game is the network's lobby now: moving to it");
    InterlockedExchange(&g_joined, 0);
    g_lobby = at;
    g_unjoined_since = ms_now();
    say("lan: another lobby on this network (%s:%u): joining it", ip_text(ntohl(at.sin_addr.s_addr), a), ntohs(at.sin_port));
}
static void lobby_fallback_to_lan(void) {       /* (client thread) auto mode, the lobby server does not answer */
    say("no answer from the lobby %s: looking for players on this network instead (LAN mode)", g_server);
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return;
    DWORD timeout = 50, bytes = 0; BOOL off = FALSE;
    net_set_rcvtimeo(s, timeout);
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &bytes, NULL, NULL);
    SOCKET old = g_sock;
    g_sock = s;                                 /* (net_send sends nothing until joined) */
    closesocket(old);
    g_mode = NET_MODE_LAN;
    if (!start_lan()) say("lan: online play unavailable");
    g_unjoined_since = ms_now();
}
static int setup(void) {                        /* (client thread) where the lobby is, for this mode */
    char a[16];
    switch (g_mode) {
    case NET_MODE_HOST: return start_host();
    case NET_MODE_LAN: return start_lan();
    case NET_MODE_JOIN:
        if (!code_read(g_join, &g_lobby)) { snprintf(g_reject, sizeof g_reject, "not a room code: %s", g_join); say("%s", g_reject); return 0; }
        bind_client((ntohl(g_lobby.sin_addr.s_addr) >> 24) == 127);
        say("join: the host's game at %s:%u (room code %s)", ip_text(ntohl(g_lobby.sin_addr.s_addr), a), ntohs(g_lobby.sin_port), g_join);
        if (!g_loopback) {                       /* our own code: the host can open its NAT towards it (online_peer) */
            uint32_t pub; uint16_t pp;
            if (stun_query(g_sock, &pub, &pp)) { code_of(pub, pp, g_room_code); say("join: your code (only needed if the host's router blocks you: the host sets online_peer = %s)", g_room_code); }
        }
        return 1;
    default:
        if (resolve()) { lobby_upnp(); return 1; }      /* (before the first JOIN: see lobby_upnp) */
        snprintf(g_reject, sizeof g_reject, "cannot find the lobby %s", g_server);
        return 0;
    }
}

static void send_join(void) {
    enum { BASE = 4 + 8 + 2 * NAME_LEN + BUILD_LEN + 4 + 2 + 1 };
    uint8_t p[BASE + 2 + sizeof g_mods_wire + 3 + LD_ID + 32 + 1 + LD_KEY + 1 + LD_INVITE + 2 + 16] = {0};
    hdr(p, T_JOIN);
    s64(p + 4, g_nonce);
    memcpy(p + 12, g_code, strlen(g_code));
    memcpy(p + 12 + NAME_LEN, g_name, strlen(g_name));
    memcpy(p + 12 + 2 * NAME_LEN, g_build, strlen(g_build));
    s32(p + 12 + 2 * NAME_LEN + BUILD_LEN, g_lan_ip);
    s16(p + 16 + 2 * NAME_LEN + BUILD_LEN, g_lan_port);
    p[18 + 2 * NAME_LEN + BUILD_LEN] = (uint8_t)g_direct;
    p[BASE] = 'M'; p[BASE + 1] = 'S';                  /* O1: this game's mod set (an older lobby reads only BASE bytes) */
    memcpy(p + BASE + 2, g_mods_wire, (size_t)g_mods_wire_len);
    int n = BASE + 2 + g_mods_wire_len;
    n += ladder_block(p + n, p + 4);                   /* ladder (lobby 1.5): who this player is (an older lobby ignores it) */
    tx(p, n, &g_lobby);
}

static DWORD WINAPI client_thread(LPVOID unused) {
    (void)unused;
    static uint8_t buf[65536];
    while (!setup()) {
        if (g_mode == NET_MODE_LOBBY && g_auto && ms_now() - g_unjoined_since > GONE_AFTER_MS) { lobby_fallback_to_lan(); break; }
        Sleep(3000);
    }
    g_reject[0] = 0;
    { char a[16]; say("UDP port %u, lobby %s:%u", g_lan_port, ip_text(ntohl(g_lobby.sin_addr.s_addr), a), ntohs(g_lobby.sin_port)); }
    uint64_t last_join = 0, last_ping = 0, last_tick = 0, said_blocked = 0;
    for (;;) {
        uint64_t t = ms_now();
        if (g_lan_room_want && g_mode == NET_MODE_LAN) {   /* (room) this player makes a room: its game becomes the network's lobby, with priority */
            InterlockedExchange(&g_lan_room_want, 0);
            if (!g_lan_lobby_id) {
                InterlockedExchange(&g_lan_room_prio, 1);
                if (lan_become_lobby()) {
                    InterlockedExchange(&g_joined, 0); g_unjoined_since = t;
                    AcquireSRWLockExclusive(&g_switch.lock); g_switch.cur = (uint64_t)g_lan_lobby_id; g_switch.cur_prio = 1; g_switch.pending = 0; ReleaseSRWLockExclusive(&g_switch.lock);
                    say("lan: this game is the network's lobby now, for its room: the others move to it");
                } else { InterlockedExchange(&g_lan_room_prio, 0); InterlockedExchange(&g_ar_making, 0); menu_popup("Room", "Your room could not be made (this game could not open its lobby). Try again."); }
            }
        }
        lan_switch_if_asked();
        if (!g_joined && g_auto && g_mode == NET_MODE_LOBBY && t - g_unjoined_since > GONE_AFTER_MS) lobby_fallback_to_lan();
        if (!g_joined && g_mode == NET_MODE_JOIN && !said_blocked && t - g_unjoined_since > LOBBY_TIMEOUT_MS) {
            said_blocked = 1;
            say("join: no answer from the host's game: its router or firewall blocks it. The host can forward its UDP port, turn on online_upnp, "
                "or set online_peer = %s; otherwise use lobby mode", g_room_code[0] ? g_room_code : "<your code>");
            snprintf(g_reject, sizeof g_reject, "no answer from the host (router?)");
        }
        if (!g_joined && t - last_join >= 500) { send_join(); last_join = t; }
        if (g_joined && t - last_ping >= 1000) {
            uint8_t p[4 + 8 + 8 + 1];
            int nd = 0;
            hdr(p, T_PING);
            s64(p + 4, g_cookie);
            s64(p + 12, t);
            AcquireSRWLockShared(&g_peers_lock);
            for (int i = 0; i < g_npeers; i++) nd += fresh(&g_peers[i], t);
            ReleaseSRWLockShared(&g_peers_lock);
            p[20] = (uint8_t)nd;
            tx(p, sizeof p, &g_lobby);
            last_ping = t;
        }
        if (g_joined && t - g_last_pong > LOBBY_TIMEOUT_MS) {
            g_unjoined_since = t;
            InterlockedExchange(&g_joined, 0);
            InterlockedExchange(&g_ping, -1);
            AcquireSRWLockExclusive(&g_peers_lock); g_npeers = 0; g_peers_version = 0; ReleaseSRWLockExclusive(&g_peers_lock);
            if (g_mode == NET_MODE_LAN && !g_lan_lobby_id) lan_become_lobby();          /* the network's lobby went away: be it */
            else say("lost the lobby %s: joining again", g_server);
        }
        if (g_joined && t - last_tick >= 50) { peers_tick(t); last_tick = t; }
        if (g_joined && t - (uint64_t)g_rooms_wanted < 5000 && t - g_rooms_sent >= 2000) rooms_ask(t);     /* O1: while someone looks */
        if (g_joined) mm_tick(t);                                                                         /* O2 */
        if (g_joined) ladder_tick(t);                                                                     /* ladder: a match result until acknowledged */
        if (g_joined) hall_tick(t);                                                                       /* hall (lobby 1.9) */
        if (g_joined) tourney_tick(t);                                                                    /* tournaments (lobby 2.6) */
        if (g_joined) arena_tick(t);                                                                      /* arena (lobby 1.6) */
        if (g_joined) rbf_tick(t);                                                                        /* the second port of a rollback match */
        if (g_joined && g_mode == NET_MODE_LOBBY) relay_tick(t);                                           /* (2026-11-27) the relay */
        struct sockaddr_in from;
        int flen = sizeof from;
        int n = recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &flen);
        if (n < 4 || buf[0] != 'S' || buf[1] != 'U' || buf[2] != PROTO) continue;
        if (relay_from(&from)) { relay_rx(buf, n); continue; }          /* (2026-11-27) the relay */
        if (!same_at(&from, &g_lobby)) { if (buf[3] == T_RB_DIRECT) rbd_rx(buf, n, &from); else if (g_joined && g_direct) from_player(buf, n, &from); continue; }
        switch (buf[3]) {
        case T_DATA:
            if (n >= 16 && g_joined) {
                InterlockedIncrement64(&g_in_relay);
                nnldn_deliver(g32(buf + 4), g16(buf + 12), g32(buf + 8), g16(buf + 14), buf + 16, (uint32_t)(n - 16));
            }
            break;
        case T_WELCOME:
            if (n < 24 || g64(buf + 4) != g_nonce) break;
            g_ip = g32(buf + 12);
            g_cookie = g64(buf + 16);
            g_last_pong = ms_now();
            last_ping = 0;
            if (!g_joined) { char a[16]; say("joined the lobby %s:%u as 10.13.%u.%u (code %s)", ip_text(ntohl(g_lobby.sin_addr.s_addr), a), ntohs(g_lobby.sin_port), g_ip >> 8 & 255, g_ip & 255, g_code); }
            {   static int shown; const char *ssbu_version(void);      /* the version on screen once, to compare with the others' */
                if (!g_joined && !shown) { char t[96]; shown = 1; snprintf(t, sizeof t, "Version %s", ssbu_version()); menu_popup("Online: connected", t); } }
            InterlockedExchange(&g_joined, 1);
            if (g_mode == NET_MODE_LOBBY) nat_session_check();      /* (2026-11-27) the router's way, once (see NAT_STUN_B) */
            if (n > 24) {                              /* (ladder: an unknown id signs up at once; a copied one, with its new identity) */
                int reg = g_ld_registered, copied = n - 24 >= 3 && buf[24] == 'L' && buf[25] == 'D' && buf[26] == 3;
                ladder_welcome(buf + 24, n - 24);
                if ((reg && !g_ld_registered) || copied) send_join();
            }
            break;
        case T_RESULT_ACK:
            if (g_joined) ladder_ack(buf + 4, n - 4);
            break;
        case T_LEFT_NOTICE:                              /* (2026-12-09) a game this player lost by leaving it */
            if (g_joined) left_notice_rx(buf + 4, n - 4);
            break;
        case T_SCORE:                                    /* (lobby 1.8) the score of this match's two fighters */
            if (g_joined) score_rx(buf + 4, n - 4);
            break;
        case T_ROOM_SCORE:                               /* (2026-11-22) the Battle Arena's table */
            if (g_joined) room_score_rx(buf + 4, n - 4);
            break;
        case T_REJECT:
            if (n >= 12 && g64(buf + 4) == g_nonce) {
                snprintf(g_reject, sizeof g_reject, "%.64s", (const char *)buf + 12);
                say("the lobby refused: %s", g_reject);
                Sleep(2000);
            }
            break;
        case T_PONG:
            if (n >= 16) {
                g_last_pong = ms_now();
                InterlockedExchange(&g_ping, (LONG)(g_last_pong - g64(buf + 4)));
                InterlockedExchange(&g_players, g16(buf + 12));
                InterlockedExchange(&g_rooms, g16(buf + 14));
                if (n >= 20) { InterlockedExchange(&g_searching, g16(buf + 16)); InterlockedExchange(&g_code_players, g16(buf + 18)); }   /* O2 (a newer lobby) */
                if (n >= 26) open_arenas_block(buf + 20, n - 20);       /* (2026-12-01, lobby 2.0) the open Battle Arenas */
            }
            break;
        case T_MATCH_STATE:
            if (n >= 4 + 49 && g_joined) mm_state(buf + 4, n - 4, ms_now());
            break;
        case T_HALL_STATE:
            if (g_joined) hall_state(buf + 4, n - 4);
            break;
        case T_HALL_LIST:
            if (g_joined) hall_list(buf + 4, n - 4);
            break;
        case T_HALL_CHAT_LOG:                           /* (lobby 3.4) */
            if (g_joined) chat_log(buf + 4, n - 4);
            break;
        case T_HALL_ROSTER:
            if (g_joined) hall_roster(buf + 4, n - 4);
            break;
        case T_TOURNEY_STATE:
            if (g_joined) tourney_state(buf + 4, n - 4);
            break;
        case T_TOURNEY_DOC:
            if (g_joined) tourney_doc(buf + 4, n - 4);
            break;
        case T_ARENA_STATE:
            if (g_joined) arena_state(buf + 4, n - 4);
            break;
        case T_LISTING:
            if (n >= 12 + NI_SIZE && g_joined) {
                if (n >= 12 + NI_SIZE + BUILD_LEN) {         /* O1: the room's build (a LIST with flag 1) */
                    char b[BUILD_LEN + 1] = "";
                    memcpy(b, buf + 12 + NI_SIZE, BUILD_LEN);
                    listing_build(g32(buf + 8), b);
                }
                nnldn_listing(g32(buf + 4), g32(buf + 8), buf + 12);
            }
            break;
        case T_ROOM_INFO:
            if (g_joined) rooms_info(buf + 4, n - 4);
            break;
        case T_ROOMS_END:
            if (g_joined) rooms_end(buf + 4, n - 4);
            break;
        case T_LIST_END:
            if (n >= 9 && g_joined) nnldn_list_end(g32(buf + 4));
            break;
        case T_PEERS:
            if (g_joined && g_direct) read_peers(buf + 4, n - 4);
            break;
        case T_RB_GROUP:                                 /* (2026-11-02) a Battle Arena group's message (fighters <-> spectators) */
            if (n > 8 && g_joined) { uint32_t src = g32(buf + 4); if (src && src != g_ip) rbs_rx(src, buf + 8, n - 8); }
            break;
        case T_RB:                                       /* R3: a rollback message of the other player */
            if (n > 8 && g_joined) { uint32_t src = g32(buf + 4), mp = g_rb_match_peer;
                if (mp && src != mp && !nnldn_other_ip()) { InterlockedIncrement64(&g_rb_rx_other); break; }     /* (R3 net3) not our opponent */
                if (src && src != g_ip && n == 8 + 7 && buf[8] == 0xF5 && buf[9] == 'F' && buf[10] == 'R' && buf[11] == '2') { rbf_peer_port(src, g16(buf + 12), buf[14]); break; }      /* (the opponent's second port) */
                if (src && src != g_ip && n == 8 + 15 && buf[8] == 0xF5 && buf[9] == 'N' && buf[10] == 'A' && buf[11] == 'T') { nat_peer_rx(src, buf + 12); break; }      /* (2026-11-27: its NAT check) */
                if (src && src != g_ip) { g_rb_peer = src; InterlockedIncrement64(&g_rbl_rx); rbd_deaf_count(src); rbn_rx_one(buf + 8, n - 8); } }
            break;
        }
    }
}

static void leave(void) {
    if (!g_joined) return;
    uint8_t p[12];
    hdr(p, T_LEAVE);
    s64(p + 4, g_cookie);
    tx(p, sizeof p, &g_lobby);
}

static BOOL net_start_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    {   /* U1: "Restart the game now" of the settings menu starts this copy while the old one is still closing: wait for it to
         * end first (its UPnP mapping and its lobby place are removed by its exit handlers; at most 15 s) */
        const char *w = getenv("SSBU_RESTART_WAIT_PID");
        if (w && *w) {
            HANDLE ph = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(w, NULL, 10));
            if (ph) { printf("[online] waiting for the previous copy (process %s) to end\n", w); fflush(stdout); WaitForSingleObject(ph, 15000); CloseHandle(ph); }
        }
    }
    if (net_online()) {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        g_nonce = rnd64();
        g_unjoined_since = ms_now();
        g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_sock != INVALID_SOCKET) {
            DWORD timeout = 50, bytes = 0;
            BOOL off = FALSE;
            int big = 1 << 20;
            net_set_rcvtimeo(g_sock, timeout);
            setsockopt(g_sock, SOL_SOCKET, SO_RCVBUF, (const char *)&big, sizeof big);
            WSAIoctl(g_sock, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &bytes, NULL, NULL);   /* (no ICMP errors on receive) */
            sim_init();                                  /* SSBU_NET_SIM (test only) */
            HANDLE th = CreateThread(NULL, 0, client_thread, NULL, 0, NULL);
            if (th) { SetThreadDescription(th, L"online lobby client"); CloseHandle(th); }
            atexit(leave);
        } else say("no UDP socket (error %d): online play unavailable", WSAGetLastError());
    }
    return TRUE;
}
void net_start(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, net_start_once, NULL, NULL);
}

/* net_stats.h: the F2 overlay's online fields, read once per drawn frame on the render thread; never blocks.
 *   state    NET_OFFLINE (online play off), NET_CONNECTING (asked for, no lobby answer yet), NET_CONNECTED (joined the
 *            lobby), NET_DISCONNECTED (no answer from the lobby for GONE_AFTER_MS, or refused)
 *   players  in this player's Local Wireless room (this PC included); 1 while in the lobby but in no room
 *   ping_ms  round trip to the other player of the room: the direct path's last hello answer when the path is direct,
 *            otherwise the round trip to the lobby (relayed: the lobby is in between); -1 = unknown
 *   delay, rollback_*  0: the game's own Local Wireless netcode is delay based and is not ours to measure (rollback, N1). */
void net_stats_get(NetStats *o) {
    memset(o, 0, sizeof *o);
    o->ping_ms = -1;
    if (g_cfg <= 0) { o->state = NET_OFFLINE; return; }
    if (!g_joined) { o->state = net_lobby_gone() || g_reject[0] ? NET_DISCONNECTED : NET_CONNECTING; return; }
    o->state = NET_CONNECTED;
    {   /* R3: an online rollback match (rb_net.c / rb_rollback.c) fills delay and rollback; its own round trip */
        int rbn_started(void), rbn_rtt_ms(void); void rbn_stats(int *delay, int *last, int *maxk);
        if (rbn_started()) { rbn_stats(&o->delay, &o->rollback_last, &o->rollback_max); o->players = 2; o->ping_ms = rbn_rtt_ms(); return; }
    }
    int in_room = nnldn_players();
    o->players = in_room ? in_room : 1;
    o->ping_ms = (int)g_ping;
    if (in_room > 1 && TryAcquireSRWLockShared(&g_peers_lock)) {
        uint64_t t = ms_now();
        for (int i = 0; i < g_npeers; i++) if (fresh(&g_peers[i], t)) { o->ping_ms = g_peers[i].rtt; break; }
        ReleaseSRWLockShared(&g_peers_lock);
    }
}

void net_status(char *out, size_t n) {
    if (!net_online()) { if (n) out[0] = 0; return; }
    if (!g_joined) { snprintf(out, n, "online: %s", g_reject[0] ? g_reject : "connecting to the lobby"); return; }
    static const char *m[] = {"lobby", "LAN", "host", "join"};
    char srch[32] = "";
    if (g_searching >= 0) snprintf(srch, sizeof srch, " (%ld searching)", (long)g_searching);
    snprintf(out, n, "online (%s): %ld players%s, %ld rooms, 10.13.%u.%u, ping %ld ms%s%s", m[g_mode], (long)g_players, srch, (long)g_rooms, g_ip >> 8 & 255, g_ip & 255,
             (long)g_ping, g_mode == NET_MODE_HOST && g_room_code[0] ? ", room code " : "", g_mode == NET_MODE_HOST ? g_room_code : "");
}

/* (2026-12-01) the relay for the game's own player-to-player sockets (nnnet_c4a.inc, "arena relay"): its address once the
 * lobby client found it (relay_tick); 0 = none */
int net_arena_relay_at(struct sockaddr_in *out) {
    if (!g_relay.sin_port) return 0;
    *out = g_relay;
    return 1;
}
