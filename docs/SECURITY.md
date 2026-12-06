# Security

The project runs public servers (the lobby, the Online-menu server, live video) and ships a self-updating game to
friends. This file is the inventory, what protects each part, and the checks to repeat. Started 2026-12-05.

Report a problem privately to the repository owner (GitHub: Rsoto95), not in a public issue.

## What runs where (Oracle VM, Ubuntu 22.04)

| Port | What | Who may use it |
|---|---|---|
| 22/tcp | ssh | keys only; fail2ban (5 tries / 10 min → 1 h ban, growing) |
| 80/tcp, 8443/tcp | Caddy: https for everything below (Let's Encrypt, sslip.io name) | public |
| 8080/tcp | lobby web pages and JSON API (plain http, kept for older games) | public; logins by account code |
| 39500/udp | lobby (the game's online protocol) | public; firewall: 1000 packets/s per address |
| 443/tcp | Online-menu server (nex_server.py): the game's NEX WebSocket, log uploads | public |
| 39599, 10025, 10125/udp | arena queries, NAT checks | public; firewall: 20 packets/s per address |
| 33334, 33335/udp | reachability sinkholes (never answered) | public |
| 1935, 8888, 8889, 8189 | MediaMTX: RTMP / HLS / WebRTC | watching open; publishing checked by the lobby |

The services run as their own users, with systemd sandboxing:
- `ssbu-lobby`, `ssbu-arenas` and `caddy`: ProtectSystem=strict, PrivateTmp, NoNewPrivileges and MemoryMax.
- `ssbu-live` (MediaMTX): DynamicUser.

Unattended security upgrades are on. `ladder.db` is backed up every day at 09:30 UTC to `/var/backups/ssbu`, which keeps 14 copies. The "SSBU backup pull" task on the owner's PC copies them to `C:\Projects\ssbu-backups`, which keeps 30.

## Defences in the code (`tools/net`)
- `ratelimit.py`: per-address token buckets and connection counters, with a cap on the number of addresses they remember.
- **Lobby HTTP:**
  - a 10 s timeout and at most 64 requests at once;
  - bodies of 8 KB or less, never a negative length;
  - limits per address: logins and nonces 20 then 1 every 4 s, POST 2/s, GET 20/s, YouTube look-ups;
  - JSON cached for 1 s;
  - behind Caddy the caller's address comes from `X-Forwarded-For`, which is trusted only from loopback;
  - `/api/stream_auth` is never served through the proxy.
- **Lobby UDP:**
  - new games are limited per address;
  - names and codes lose their control characters, so nobody can forge a log line;
  - a new account is made only after the game answers with the WELCOME cookie, so a forged source makes none.
- **Accounts (`ladder.py`):**
  - logins use HMAC proofs with timing-safe compares;
  - a reinstalled game gets its account back only from a network the account was seen on (a keyed hash of the /24; the address is never stored);
  - organizers are set by account id;
  - organizer and admin web logins last 2 h, others 12 h;
  - `/api/logout`; a banned account's logins end at once.
- **`nex_server.py`:**
  - header up to 16 KB, frames up to 256 KB;
  - 16 connections per address and 300 in all;
  - UDP replies up to 4 KB/s per address, so it can't be used as an amplifier;
  - SALA? is refused for a pid that is online from another address;
  - log uploads are limited per address, and the session tables are capped.
- **Always:**
  - SQL with parameters only;
  - HTML escaped;
  - file names checked;
  - no shell;
  - the public JSON holds names only, never ids, keys or addresses.
- **Tests:** `py -3 tools/net/test_security.py`, plus the other `test_*.py` files.

## Dependencies (checked 2026-12-05)

| What | Version | Pinned by | Status |
|---|---|---|---|
| Python packages (`requirements.txt`: numpy, Pillow, lz4, zstandard, unicorn, capstone, pycryptodome) | pinned versions | version | `pip-audit`: no known vulnerabilities |
| Embedded Python / pip | 3.13.16 / 26.2.1 | SHA-256 | current |
| SDL3 | 3.4.18 | SHA-256 | 3.4.22 out: crash fixes only (Vulkan, Android); update with the next toolchain bump |
| Dear ImGui | 1.91.9b | SHA-256 | 1.93.1 out; local UI only, no network input |
| FFmpeg (LGPL, our build) | 8.1.3 | SHA-256 | 8.1.4 out; decodes only the game's own movies; update at the next media bump |
| Opus | 1.6.1 | SHA-256 | latest |
| LLVM/clang (build tool) | 9.0.0 | SHA-256 | a build tool only, never shipped |
| MediaMTX | 1.22.1 | SHA-256 (deploy_live.sh) | latest |
| Caddy | 2.11.9 | SHA-512 (deploy_caddy.sh) | latest |
| WhatsApp bot (`arena_notify`, Baileys 6.7.24) | lockfile | npm | `npm audit`: 0 vulnerabilities |
| Ubuntu packages | — | apt | unattended-upgrades; reboot when `/var/run/reboot-required` exists |

The lobby server itself uses only the Python standard library.

**GitHub:**
- Secret scanning and push protection are on, with Dependabot alerts and security updates.
- `.github/dependabot.yml` checks Actions and pip every week.
- Workflows are read-only, with actions pinned by commit.
- `main` can't be force-pushed or deleted.

## Repeat every month
1. On the server:
   - `apt list --upgradable`
   - `ls /var/run/reboot-required`: if it exists, reboot when nobody is fighting (`/online.json`)
   - `sudo fail2ban-client status sshd`
   - `ls /var/backups/ssbu`
2. `pip-audit -r requirements.txt` (in a venv) and `npm audit` in `tools/net/arena_notify`.
3. Compare the latest MediaMTX, Caddy, SDL, FFmpeg and ImGui releases with the table above.
4. Check the Dependabot alerts on GitHub.

## Every new endpoint or packet: the checklist
- Who may call it: public, account, organizer or admin? Is that checked on the server?
- Is the input size capped? Are its counts and lengths checked before use?
- Is it rate-limited per address? Does a UDP reply stay small, or require a round trip first?
- What does it expose? Names only: no ids, keys, addresses or PC ids.
- Is the text escaped where it reaches HTML, and stripped of control characters where it reaches a log?
- Is SQL built only with parameters?
- Is there a test in `test_security.py` for its abuse?

## Next (planned, not done yet)
- **Signed updates:** an ed25519 key held only on the owner's PC signs each runtime release and branch head; `update.py` and `run.py` install only what is signed.
- **Game network code:** range checks on everything a peer sends (`RbsMatch`), and fuzzing of the packet parsers (`net_relay.c`, `net_session.c`, `wire_format.c`) with libFuzzer and ASan.
- **Lobby packets:** authenticated with a session key from WELCOME.
- **Privacy:** journal IPs kept 7 days; name history on `/player/<name>.json` only if the owner wants it public.
