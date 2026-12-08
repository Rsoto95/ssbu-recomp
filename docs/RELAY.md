# The relay (Miami)

A rollback match that no direct path carries goes through the lobby, on the Oracle server in Querétaro, Mexico. From
Honduras that is about 90 ms each way, so two players there play at about 200 ms. A relay closer to them carries those
matches instead.

`tools/net/ssbu_relay_v2.py` is that relay. Each game measures its round trip to the relay and to the lobby, and tells the
opponent its own (the NAT message, see `runtime/net_relay.c`, `T_RLY_PING`). (2026-12-02, owner: "nunca se tienen que ir por queretaro: es directa o es miami nada mas") a fight is direct or goes
through the relay, never through the lobby: without a direct path it uses the relay whenever the relay answers, shorter or
not, and the auto delay is taken from the round trip through the relay. The lobby carries a fight only while the relay does
not answer or the opponent has not reached it yet (the first second), and 1 message in 30 so the room sees the fight.

Measured from Honduras (TCP connect, 2026-11-27): Miami 26–34 ms, Atlanta 38–46, Dallas 53–61, Ashburn 59–68,
Bogotá 79–90, Querétaro 87–93, Monterrey 87–97, Mexico City 81–95.

## Where it runs (2026-12-01)

Vultr, Miami: `207.246.69.246`, UDP 39600, plan vc2-1c-1gb ($5 a month), service `ssbu-relay` (user `ssbu-relay`), ufw
open for 22/tcp and 39600/udp only. It is the game's `NET_RELAY_DEFAULT`. Round trips measured from it: the owner's home
(Costa Rica) 55 ms ICMP / 35 ms from the game's own ping, Futabatata (Honduras) 44 ms, the Oracle VM 68 ms.

The owner's rule: **the relay only when the two games have no direct path.** A match with a direct path does not send it
anything, not even a ping: a game pings it only from a pairing until the first rollback message (the NAT message tells the
opponent that round trip) and while the direct path does not answer; its messages go through it only then (and only when it
is the shorter way, see above).

**Battle Arenas too (2026-12-01).** Joining an arena is the game's own Pia connecting straight to the host's public
address; two routers that never let each other's datagrams in made the join fail ("por lo de la IP"). The runtime owns the
game's sockets (`runtime/nnnet_c4a.inc`, "arena relay"): a player that gets nothing straight back from another player's
address for 3 s registers its Pia socket with this relay (`PIA_REG`, answered `PIA_ACK`) and sends that player's
datagrams through it (`PIA_DATA`); they come out at the other side as if straight from the player. Same rule: never while
the player answers directly. The log says `[online-menu] arena relay: ...`. `SSBU_ARENA_RELAY=0` turns it off.

Spending cap: Vultr has none, so `tools/net/vultr_budget_guard.py` runs every hour on the Oracle VM
(`vultr-budget-guard.timer`, key in `/etc/ssbu-vultr.key`; the API key's access control allows the owner's home and
160.34.219.118). At $5.90 of charges in the month it deletes every instance of the account (the relay alone is $5).

## Setting it up

1. A small Linux VPS in Miami (for example Vultr, Miami, the smallest plan): 1 CPU and 512 MB are plenty. A match
   through the relay is about 120 small datagrams a second each way.
2. Open UDP 39600 in the provider's firewall and in the machine's own (`ufw allow 39600/udp`).
3. Copy `tools/net/ssbu_relay_v2.py` to `/opt/ssbu-relay/` and install the service:

```
[Unit]
Description=SSBU relay
After=network-online.target

[Service]
ExecStart=/usr/bin/python3 /opt/ssbu-relay/ssbu_relay_v2.py --port 39600
Restart=always
User=nobody

[Install]
WantedBy=multi-user.target
```

   (`/etc/systemd/system/ssbu-relay.service`, then `systemctl enable --now ssbu-relay`). Every minute the log
   (`journalctl -u ssbu-relay`) shows what was passed.
4. Set the relay in the game: `NET_RELAY_DEFAULT` in `runtime/net_relay.c` (every player, with the next runtime release),
   or `online_relay = <host>:39600` in `build/config/graphics.ini` (one PC, to try it first). `online_relay = off` turns it off.

## What the log says

- `relay: <host> = <address>`: the relay was found.
- `relay: the match goes through the relay ... (round trips: relay A + B ms, lobby C + D ms)`: it carries this match.
- `match: NAT check of the second port ...` and `match: the opponent's NAT check ...`: what each router does. EASY keeps
  one outside port per socket; HARD gives every destination its own (in turn, or at random). One HARD side is helped by
  the spread (`match: NAT spread: ...`); two HARD sides need the lobby or the relay.
- `lobby: NAT check: ...`: the same check once per session, for the statistics.

An older design, `tools/net/ssbu_relay.py` (2026-11-05: the lobby hands out a relay and signs each match), was taken out of
the game the same day; its lobby side is still in `ssbu_lobby.py` (`--relay-secret`). This relay is separate from it.
