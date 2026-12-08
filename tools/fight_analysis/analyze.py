"""Fight analysis of a replay, from the SSBU_FIGHT_HASH frame file of its playback (2026-12-07; skill fight-analysis).
Usage: analyze.py <frames.txt> <game.log> <status.json> <name1> <char1> <name2> <char2> <frames> <stocks1> <stocks2>
(stocks = the stocks each player had left at the end, from the server's replays.db). Writes <frames.txt>.json too."""
import json, os, re, struct, sys, zlib
from collections import Counter, defaultdict

FR, LOG, STJ, N1, C1, N2, C2, NF, S1, S2 = sys.argv[1:11]
NF, S1, S2 = int(NF), int(S1), int(S2)
ST = {int(k): v for k, v in json.load(open(STJ)).items()}


def h40(s):
    return zlib.crc32(s.encode()) | (len(s) << 32)


MOT = {}
base = ['attack_11', 'attack_12', 'attack_13', 'attack_100', 'attack_100_end', 'attack_100_sub', 'attack_dash', 'attack_s3', 'attack_s3_s', 'attack_s3_hi',
        'attack_s3_lw', 'attack_hi3', 'attack_lw3', 'attack_s4', 'attack_s4_s', 'attack_s4_hi', 'attack_s4_lw', 'attack_s4_hold', 'attack_s4_start', 'attack_hi4', 'attack_hi4_hold',
        'attack_hi4_start', 'attack_lw4', 'attack_lw4_hold', 'attack_lw4_start', 'attack_air_n', 'attack_air_f', 'attack_air_b', 'attack_air_hi', 'attack_air_lw',
        'landing_air_n', 'landing_air_f', 'landing_air_b', 'landing_air_hi', 'landing_air_lw', 'throw_f', 'throw_b', 'throw_hi', 'throw_lw', 'catch', 'catch_dash',
        'catch_turn', 'catch_attack', 'catch_wait', 'cliff_attack', 'cliff_attack_quick', 'cliff_attack_slow', 'down_attack_u', 'down_attack_d', 'slip_attack', 'final',
        'escape', 'escape_f', 'escape_b', 'escape_air', 'escape_air_slide', 'guard', 'guard_on', 'guard_off', 'jump_f', 'jump_b', 'jump_aerial_f', 'jump_aerial_b',
        'dash', 'run', 'walk_fast', 'walk_slow', 'walk_middle', 'wait', 'wait_2', 'wait_3', 'squat', 'squat_wait', 'turn', 'turn_dash', 'fall', 'fall_aerial', 'fall_special',
        'cliff_catch', 'cliff_wait', 'cliff_climb_quick', 'cliff_climb_slow', 'cliff_escape_quick', 'cliff_escape_slow', 'cliff_jump_quick1', 'cliff_jump_quick2',
        'down_stand_u', 'down_stand_d', 'down_forward_u', 'down_forward_d', 'down_back_u', 'down_back_d', 'passive', 'passive_stand_f', 'passive_stand_b', 'appeal_hi_r', 'appeal_hi_l',
        'appeal_s_r', 'appeal_s_l', 'appeal_lw_r', 'appeal_lw_l', 'entry_r', 'entry_l', 'win_1', 'win_2', 'win_3', 'lose', 'damage_hi_1', 'damage_hi_2', 'damage_hi_3',
        'damage_n_1', 'damage_n_2', 'damage_n_3', 'damage_lw_1', 'damage_lw_2', 'damage_lw_3', 'damage_air_1', 'damage_air_2', 'damage_air_3', 'damage_fly_hi',
        'damage_fly_n', 'damage_fly_lw', 'damage_fly_top', 'damage_fly_roll', 'landing_light', 'landing_heavy', 'landing_fall_special', 'jump_squat', 'run_brake', 'dash_brake']
for sp in ['special_n', 'special_s', 'special_hi', 'special_lw', 'special_air_n', 'special_air_s', 'special_air_hi', 'special_air_lw']:
    base.append(sp)
    for suf in ['start', 'end', 'hold', 'loop', 'attack', 'shoot', 'fall', 'landing', 'catch', 'throw', 'jump', 'hit', 'charge', 'max', 'f', 'b', '1', '2', '3', 'start_f',
                'start_b', 'attack_f', 'attack_b', 'turn', 'run', 'dash', 'fire', 'jump_end', 'lariat', 'lariat_end', 'judge', 'shoot_end', 'grab', 'throw_f', 'throw_b', 'throw_hi', 'throw_lw', 'cancel', 'wall', 'wall_jump', 'wall_end',
                'wall_attack_f', 'wall_attack_b']:  # wall* = Corrin's Dragon Lunge pinned in the ground / wall, then the kick
        base.append(sp + '_' + suf)
# Marth / Lucina / Roy / Chrom side B (Dancing Blade / Double-Edge Dance): its hits by number and direction
base += [sp + h for sp in ('special_s', 'special_air_s') for h in ('1', '2_hi', '2_lw', '3_hi', '3_s', '3_lw', '4_hi', '4_s', '4_lw')]
for n in base:
    MOT[h40(n)] = n

# ---------------------------------------------------------------- the frames: per replay pass, the 2 fighters in the order of the frame line
rows = defaultdict(list)
for line in open(FR, encoding='utf-8', errors='replace'):
    p = line.split()
    if len(p) < 20 or p[0] != 'F':
        continue
    P = int(p[3])
    if P < 1 or P > NF:
        continue
    st = int(p[8], 16); mot = int(p[10], 16)
    f = lambda h: struct.unpack('<f', struct.pack('<I', int(h, 16)))[0]
    rows[P].append(dict(st=st, mot=mot, mf=f(p[12]), x=f(p[14]), y=f(p[16]), dmg=f(p[18])))
frames = [rows[P] for P in sorted(rows) if len(rows[P]) == 2]
# The frame line does not always run the two fighters in the same order (it changes, e.g. after a respawn): each line
# goes to the fighter it continues (position and damage closest to that fighter's previous frame)
def gap(a, b):
    # (2026-12-07, replay 347: two fighters close together, e.g. a grab or a respawn, were swapped by position alone)
    # the animation is the strongest sign: the same animation one frame further on (0..2 frames, slow motion / hitlag)
    same_anim = a['mot'] == b['mot'] and -0.01 <= b['mf'] - a['mf'] <= 2.01
    return abs(a['x'] - b['x']) + abs(a['y'] - b['y']) + 10 * abs(a['dmg'] - b['dmg']) + (0 if same_anim else 3 if a['mot'] == b['mot'] else 25)
swaps = 0
for i in range(1, len(frames)):
    p, c = frames[i - 1], frames[i]
    if gap(p[0], c[1]) + gap(p[1], c[0]) < gap(p[0], c[0]) + gap(p[1], c[1]):
        frames[i] = [c[1], c[0]]; swaps += 1
T = len(frames)
nm = lambda s: ST.get(s, 'S%X' % s)
mn = lambda m: MOT.get(m, 'mot:%x' % m)

DEAD = {k for k, v in ST.items() if v in ('DEAD', 'STANDBY', 'REBIRTH')}
def trouble(s):
    v = ST.get(s, '')
    return v.startswith(('DAMAGE', 'CAPTURE', 'CATCHED', 'THROWN', 'SHIELD_BREAK', 'FURAFURA', 'BURY', 'SWALLOWED', 'DOWN', 'PASSIVE', 'CLUNG', 'KOOPA_DIVED', 'MISS_FOOT', 'SLIP')) and not v.startswith('DOWN_STAND') and v != 'DOWN_WAIT_CONTINUE'

# which slot is player 1: the slot that died as many times as player 1 lost stocks is found below (deaths), names given by deaths vs the winner
deaths = [[], []]
for i in range(1, T):
    for s in (0, 1):
        a, b = frames[i - 1][s], frames[i][s]
        if b['st'] in DEAD and a['st'] not in DEAD:
            deaths[s].append(dict(t=i, dmg=a['dmg'], x=a['x'], y=a['y'], st=nm(a['st']), mot=mn(a['mot'])))
# the last stock: the fight (and the replay) ends as it is taken, before the loser's DEAD state: flying out at the end
for s in (0, 1):
    e = frames[-1][s]
    out = lambda f: abs(f['x']) > 215 or f['y'] > 165 or f['y'] < -125      # at a blast zone (deaths seen at |x| 237-240, y 169-185, y -142)
    if e['st'] not in DEAD and e['dmg'] > 0 and any(out(frames[j][s]) for j in range(max(0, T - 20), T)):
        deaths[s].append(dict(t=T - 1, dmg=e['dmg'], x=e['x'], y=e['y'], st=nm(e['st']) + ' (game set)', mot=mn(e['mot'])))

# ---------------------------------------------------------------- conversions (openings and what came of them)
conv = [[], []]   # by ATTACKER slot
cur = [None, None]
for i in range(1, T):
    for d in (0, 1):
        at = 1 - d
        a, b = frames[i - 1][d], frames[i][d]
        hit = b['dmg'] > a['dmg'] + 0.05 and b['st'] not in DEAD and a['st'] not in DEAD
        c = cur[d]
        if hit:
            mv = mn(frames[i][at]['mot']) if frames[i][at]['st'] not in DEAD else '?'
            if c is None:
                c = cur[d] = dict(start=i, last=i, d0=a['dmg'], d1=b['dmg'], hits=0, moves=[], opener=mv, neutral=not trouble(a['st']), kill=False,
                                  def_state_before=nm(a['st']), att_state=nm(frames[i][at]['st']))
            c['hits'] += 1; c['last'] = i; c['d1'] = b['dmg']
            if not c['moves'] or c['moves'][-1] != mv:
                c['moves'].append(mv)
        if c is not None:
            if b['st'] in DEAD:
                c['kill'] = True; c['end'] = i; conv[at].append(c); cur[d] = None
            elif not trouble(b['st']) and i - c['last'] > 60:
                c['end'] = i; conv[at].append(c); cur[d] = None
for d in (0, 1):
    if cur[d]:
        cur[d]['end'] = T; cur[d]['kill'] = bool(deaths[d]) and deaths[d][-1]['t'] == T - 1; conv[1 - d].append(cur[d])

# ---------------------------------------------------------------- options: defence, ledge, getup, grabs, throws, moves used
def runs(s):
    out = []
    prev = None
    for i in range(T):
        v = frames[i][s]['st']
        if v != prev:
            out.append((i, v))
        prev = v
    return out

opts = []
for s in (0, 1):
    o = defaultdict(Counter)
    R = runs(s)
    for j, (i, v) in enumerate(R):
        n = nm(v)
        nxt = nm(R[j + 1][1]) if j + 1 < len(R) else ''
        prv = nm(R[j - 1][1]) if j else ''
        if n in ('ESCAPE', 'ESCAPE_F', 'ESCAPE_B', 'ESCAPE_AIR', 'GUARD_ON', 'JUMP', 'JUMP_AERIAL', 'CATCH', 'CATCH_DASH', 'CATCH_TURN'):
            o['defence/movement'][n] += 1
        if n in ('ESCAPE_F', 'ESCAPE_B'):
            me, op = frames[i][s]['x'], frames[i][1 - s]['x']
            e = min(T - 1, i + 25)
            o['rolls'][('toward' if abs(frames[e][s]['x'] - frames[e][1 - s]['x']) < abs(me - op) else 'away')] += 1
        if n == 'CLIFF_WAIT' or (n == 'CLIFF_CATCH' and nxt != 'CLIFF_WAIT'):
            o['ledge'][nxt if n == 'CLIFF_WAIT' else nxt] += 1
        if n in ('DOWN_WAIT', 'DOWN') and nxt:
            o['getup'][nxt] += 1
        if n.startswith('PASSIVE'):
            o['tech'][n] += 1
        if n.startswith('DOWN') and prv.startswith('DAMAGE_FLY'):
            o['tech']['MISSED (knocked down)'] += 1
        if n == 'THROW':
            o['throws'][mn(frames[min(T - 1, i + 1)][s]['mot'])] += 1
        if n.startswith('ATTACK') or n.startswith('SPECIAL') or n.startswith('S1') or ST.get(v) is None:
            o['moves'][mn(frames[min(T - 1, i + 1)][s]['mot'])] += 1
    opts.append(o)

# grabs that caught: the other one entered CAPTURE_*
grabs = [Counter(), Counter()]
for s in (0, 1):
    R = runs(s)
    for j, (i, v) in enumerate(R):
        if nm(v) in ('CATCH', 'CATCH_DASH', 'CATCH_TURN'):
            e = R[j + 1][0] if j + 1 < len(R) else T
            got = any(nm(frames[k][1 - s]['st']).startswith('CAPTURE') for k in range(i, min(T, e + 2)))
            grabs[s]['caught' if got else 'missed'] += 1

# offstage: beyond the ledge (the |x| where this fighter or the other grabbed a ledge), in the air
lx = [abs(frames[i][s]['x']) for i in range(T) for s in (0, 1) if nm(frames[i][s]['st']) in ('CLIFF_CATCH', 'CLIFF_WAIT')]
LEDGE = sorted(lx)[len(lx) // 2] if lx else None
rec = []
for s in (0, 1):
    r = Counter(); out = False; low = 0
    for i in range(T):
        f = frames[i][s]
        if f['st'] in DEAD:
            if out: r['died offstage'] += 1
            out = False; continue
        off = LEDGE and abs(f['x']) > LEDGE + 2
        if off and not out:
            out = True; low = f['y']
        if out:
            low = min(low, f['y'])
            n = nm(f['st'])
            if n in ('CLIFF_CATCH',) or (not off and n in ('LANDING', 'WAIT', 'LANDING_FALL_SPECIAL', 'LANDING_LIGHT', 'WALK', 'DASH', 'RUN')):
                r['came back'] += 1; r['by ledge' if n == 'CLIFF_CATCH' else 'to stage'] += 1; out = False
    rec.append(r)

# ---------------------------------------------------------------- hits on shield: how far, what the defender did, punished or not
# (2026-12-07, owner: "I can't always punish with a grab or up smash: maybe he throws an aerial and lands far from me")
# A shield hit = the defender enters GUARD_DAMAGE. Its distance (|dx| between the two centres, game units; rough: a
# Battlefield is ~144 wide) at the hit and when the shield stun ends; what the defender did first in the 25 frames after;
# punished = the attacker took damage within 45 frames after the stun. Buckets: close <= 18 (grab / out-of-shield up
# smash reach), mid <= 40 (a dash attack, a jump out of shield, a dash grab after dropping shield), far > 40 (spaced:
# little to punish with; a reset).
def dist_bucket(dx): return 'close' if dx <= 18 else 'mid' if dx <= 40 else 'far'
def answer(n):
    if n.startswith('CATCH'): return 'grab'
    if n == 'JUMP_SQUAT' or n.startswith('JUMP'): return 'jump (aerial / up-B out of shield)'
    if n.startswith('ATTACK') or n.startswith('SPECIAL'): return 'attack out of shield'
    if n.startswith('ESCAPE'): return 'roll / spot dodge'
    if n in ('GUARD_OFF', 'WAIT', 'WALK', 'DASH', 'RUN', 'TURN', 'TURN_DASH', 'SQUAT'): return 'dropped shield / moved'
    if n in ('GUARD', 'GUARD_ON'): return 'kept shielding'
    if n == 'GUARD_DAMAGE': return 'hit again (pressure / multi-hit)'
    if n.startswith('CAPTURE'): return 'GRABBED by him'
    if n.startswith('DAMAGE'): return 'HIT by him'
    return n
shield = [[], []]       # by DEFENDER slot
for s in (0, 1):
    at = 1 - s
    R = runs(s)
    for j, (i, v) in enumerate(R):
        if nm(v) != 'GUARD_DAMAGE' or (j and nm(R[j - 1][1]) == 'GUARD_DAMAGE'):
            continue
        e = R[j + 1][0] if j + 1 < len(R) else T
        while j + 1 < len(R) and nm(R[j + 1][1]) == 'GUARD_DAMAGE':      # (a multi-hit move: one event)
            j += 1; e = R[j + 1][0] if j + 1 < len(R) else T
        e = min(e, T - 1)
        dx0 = abs(frames[i][s]['x'] - frames[i][at]['x']); dx1 = abs(frames[e][s]['x'] - frames[e][at]['x'])
        k = j + 1; ans = 'kept shielding'
        while k < len(R) and R[k][0] <= e + 25:
            a = answer(nm(R[k][1]))
            if a != 'kept shielding' or nm(R[k][1]) not in ('GUARD', 'GUARD_ON'):
                ans = a; break
            k += 1
        # the attacker's frame advantage, measured: the frame his attack (and its landing) ends minus the frame the shield
        # stun ends (negative: the defender acts first). Rough: a move cancelled early, or left late, moves it a little.
        a = i
        while a < T - 1 and (frames[a][at]['st'] == frames[i][at]['st'] or nm(frames[a][at]['st']).startswith('LANDING')):      # (a new attack = he could act)
            a += 1
        adv = e - a
        d0 = frames[e][at]['dmg']
        pun = any(frames[t][at]['dmg'] > d0 + 0.05 and frames[t][at]['st'] not in DEAD for t in range(e, min(T, e + 45)))
        shield[s].append(dict(t=i, move=mn(frames[i][at]['mot']), air=nm(frames[i][at]['st']).startswith('ATTACK_AIR') or 'air' in mn(frames[i][at]['mot']),
                              dx=dx0, dx_end=dx1, b=dist_bucket(dx1), ans=ans, pun=pun, adv=adv))

# frame advantage on shield, from the game's log
fa = [[], []]
for line in open(LOG, encoding='utf-8', errors='replace'):
    m = re.search(r'\[replay\] frame advantage: player (\d) (>=|<=)?([+-]\d+) on (shield|hit)', line)
    if m:
        fa[int(m.group(1)) - 1].append((m.group(4), int(m.group(3))))

out = dict(frames=T, ledge_x=LEDGE, deaths=deaths, conv=conv, opts=[{k: dict(v) for k, v in o.items()} for o in opts], grabs=[dict(g) for g in grabs], rec=[dict(r) for r in rec], fa_log_players=fa)
json.dump(out, open(FR + '.json', 'w'), indent=1)

# ---------------------------------------------------------------- which slot is which player: the deaths against the stocks left
# (3 stocks assumed; a tie keeps slot 0 = player 2, as seen in the first replays analysed)
def err(m): return abs(len(deaths[m[0]]) - (3 - S1)) + abs(len(deaths[m[1]]) - (3 - S2))
order = min([(1, 0), (0, 1)], key=err)      # order[p] = the slot of player p+1
sure = err((1, 0)) != err((0, 1))
PN = {order[0]: '%s (%s)' % (N1, C1), order[1]: '%s (%s)' % (N2, C2)}

# (2026-12-07, owner: "give me the minutes as Smash's: a countdown from 7 min") times are the game's clock: 7:00 at GO
# (frame 0 of the frame line; the fighters move from frame 2) counting down; SSBU_CLOCK_MIN changes the time limit
CLOCK = int(os.environ.get('SSBU_CLOCK_MIN', '7')) * 3600
def sec(t): r = max(0, CLOCK - t); return '%d:%02d' % (r // 3600, (r // 60) % 60)
print('fighter lines re-paired %d times; ' % swaps, end=''); print('fight ended at %s on the clock, %d frames (times below: the game clock, counting down from 7:00); ledge |x| ~ %s; players by deaths: %s' % (sec(T), T, '%.0f' % LEDGE if LEDGE else '?', 'sure' if sure else 'NOT SURE (same number of deaths)'))
for p in (0, 1):
    s = order[p]
    print('\n=== player %d: %s: died %d times' % (p + 1, PN[s], len(deaths[s])))
    for d in deaths[s]:
        print('   died at %s with %.0f%% (x %.0f y %.0f, last state %s, %s)' % (sec(d['t']), d['dmg'], d['x'], d['y'], d['st'], d['mot']))
    c = conv[s]
    k = [x for x in c if x['kill']]
    print('   as attacker: %d openings, %d kills; damage per opening %.1f%%; hits per opening %.1f' % (
        len(c), len(k), sum(x['d1'] - x['d0'] for x in c) / max(1, len(c)), sum(x['hits'] for x in c) / max(1, len(c))))
    print('   openers (the move that started it):', Counter(x['opener'] for x in c).most_common(10))
    for x in sorted(c, key=lambda x: -(x['d1'] - x['d0']))[:4]:
        print('     best: %s %.0f%% -> %.0f%% (%d hits) %s%s' % (sec(x['start']), x['d0'], x['d1'], x['hits'], ' > '.join(x['moves'][:8]), ' KILL' if x['kill'] else ''))
    for x in k:
        print('     kill: %s from %.0f%%: %s' % (sec(x['start']), x['d0'], ' > '.join(x['moves'][:8])))
    o = opts[s]
    for key in ('defence/movement', 'rolls', 'ledge', 'getup', 'tech', 'throws'):
        if key in o: print('   %s: %s' % (key, dict(o[key].most_common(12))))
    print('   moves used:', o['moves'].most_common(14))
    print('   grabs:', dict(grabs[s]), ' offstage (rough):', dict(rec[s]))
    sh = [v for kk, v in fa[p] if kk == 'shield']
    print('   frame advantage of his attacks on shield (game log):', sorted(sh))
    ev = shield[s]
    if ev:
        bk = {b: [x for x in ev if x['b'] == b] for b in ('close', 'mid', 'far')}
        print('   on HIS shield: %d hits; distance when his shield stun ended (rough): %s' % (len(ev), ', '.join('%s %d (punished %d)' % (b, len(v), sum(x['pun'] for x in v)) for b, v in bk.items())))
        print('     his first answer after the stun:', dict(Counter(x['ans'] for x in ev).most_common(8)))
        miss = [x for x in ev if x['b'] == 'close' and not x['pun'] and not x['ans'].startswith('hit again')]
        if miss:
            print('     close and NOT punished (look these up):', '; '.join('%s %s%s -> %s' % (sec(x['t']), x['move'], ' (air)' if x['air'] else '', x['ans']) for x in miss[:8]))
        far = [x for x in ev if x['b'] != 'close']
        if far:
            print('     mid / far (spaced, a grab does not reach):', '; '.join('%s %s %.0f -> %s%s' % (sec(x['t']), x['move'], x['dx_end'], x['ans'], ' PUNISHED' if x['pun'] else '') for x in far[:8]))
