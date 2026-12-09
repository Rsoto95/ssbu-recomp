"""Analyse a fight replay end to end (2026-12-07; the skill fight-analysis says when and how).

    deps\\python\\python.exe tools\\fight_analysis\\run_analysis.py <replay id> [--speed 4]
    deps\\python\\python.exe tools\\fight_analysis\\run_analysis.py --list <name>      (that player's latest replays)

1. reads the replay's row (names, characters, stocks, frames) and its file from the Oracle server (ssh, read-only);
2. plays it OFFLINE in the installed game (build_1305, SSBU_ONLINE=off, sound off) from the main menu, at x4, with
   SSBU_FIGHT_HASH: one line per fighter per frame (state, animation, position, damage, from the game's own getters);
3. analyze.py: openings, combos, kills, deaths, shield, rolls, ledge, getups, grabs, frame advantage on shield.
Output: analysis/<id>/ (replay, frames.txt, game.log, report.txt, frames.txt.json). The game window opens for
~1.5-3 minutes: nothing else may use the game meanwhile.
"""
import gzip, json, os, re, shutil, sqlite3, subprocess, sys, urllib.request, zlib

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HERE = os.path.join(REPO, 'tools', 'fight_analysis')
OUT = os.path.join(REPO, 'analysis')
BUILD = os.path.join(REPO, 'build_1305')
SAVES = r'C:\Projects\ssbu-scene\plan\scene_research\two_games\game1'      # a save + graphics.ini that reach the main menu with seq_mainmenu.txt
SSH = ['ssh', '-i', os.path.expanduser('~/.ssh/oracle_ssbu.key'), 'ubuntu@160.34.219.118']
DB = '/var/lib/ssbu-lobby/replays/replays.db'
LUA_CONST = 'https://raw.githubusercontent.com/ultimate-research/skyline-smash/master/src/lua_const.rs'
CHARAS = ('mario donkey link samus samusd yoshi kirby fox pikachu luigi ness captain purin peach daisy koopa ice_climber popo nana sheik zelda '
          'mariod pichu falco marth lucina younglink ganon mewtwo roy chrom gamewatch metaknight pit pitb szerosuit wario snake ike pzenigame '
          'pfushigisou plizardon ptrainer diddy lucas sonic dedede pikmin lucario robot toonlink wolf murabito rockman wiifit rosetta littlemac '
          'gekkouga miifighter miiswordsman miigunner palutena pacman reflet shulk koopajr duckhunt ryu ken cloud kamui bayonetta inkling ridley '
          'simon richter krool shizue gaogaen packun jack brave buddy dolly master tantan pickel edge eflame elight eflame_first elight_first flame_first light_first demon '
          'trail element random').split()
NICE = {'gamewatch': 'Game & Watch', 'gaogaen': 'Incineroar', 'samusd': 'Dark Samus', 'mariod': 'Dr. Mario', 'purin': 'Jigglypuff', 'koopa': 'Bowser',
        'captain': 'Captain Falcon', 'szerosuit': 'Zero Suit Samus', 'pitb': 'Dark Pit', 'murabito': 'Villager', 'rockman': 'Mega Man', 'rosetta': 'Rosalina',
        'gekkouga': 'Greninja', 'reflet': 'Robin', 'kamui': 'Corrin', 'krool': 'King K. Rool', 'shizue': 'Isabelle', 'packun': 'Piranha Plant', 'jack': 'Joker',
        'brave': 'Hero', 'buddy': 'Banjo', 'dolly': 'Terry', 'master': 'Byleth', 'tantan': 'Min Min', 'pickel': 'Steve', 'edge': 'Sephiroth', 'eflame': 'Pyra',
        'elight': 'Mythra', 'flame_first': 'Pyra', 'light_first': 'Mythra', 'demon': 'Kazuya', 'trail': 'Sora', 'robot': 'R.O.B.', 'metaknight': 'Meta Knight', 'koopajr': 'Bowser Jr.', 'pikmin': 'Olimar',
        'ptrainer': 'Pokemon Trainer', 'pzenigame': 'Squirtle', 'pfushigisou': 'Ivysaur', 'plizardon': 'Charizard', 'younglink': 'Young Link',
        'toonlink': 'Toon Link', 'diddy': 'Diddy Kong', 'donkey': 'Donkey Kong', 'littlemac': 'Little Mac', 'wiifit': 'Wii Fit Trainer', 'duckhunt': 'Duck Hunt',
        'ice_climber': 'Ice Climbers', 'popo': 'Ice Climbers', 'ganon': 'Ganondorf', 'dedede': 'King Dedede', 'pacman': 'Pac-Man', 'element': 'Pyra/Mythra'}


def h40(s):
    return zlib.crc32(s.encode()) | (len(s) << 32)


CH = {h40('ui_chara_' + n): n for n in CHARAS}


def chara(v):
    n = CH.get((v & ((1 << 64) - 1)) & 0xFFFFFFFFFF, '?')
    return NICE.get(n, n.capitalize())


def remote_py(code):
    return subprocess.run(SSH + ['sudo -n python3 -'], input=code, capture_output=True, text=True, timeout=60).stdout


def rows(where, args):
    code = ('import sqlite3, json\nc = sqlite3.connect(%r)\nc.row_factory = sqlite3.Row\n'
            'print(json.dumps([dict(r) for r in c.execute("select * from replays where %s order by id desc limit 15", %r)]))\n' % (DB, where, args))
    return json.loads(remote_py(code) or '[]')


def status_table():
    path = os.path.join(OUT, '_cache', 'status.json')
    if not os.path.exists(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        txt = urllib.request.urlopen(LUA_CONST, timeout=60).read().decode('utf-8', 'replace')
        m = {}
        for k, v in re.findall(r'\b(FIGHTER_STATUS_KIND_[A-Z0-9_]+):\s*(0x[0-9A-Fa-f]+|\d+)', txt):
            m.setdefault(int(v, 0), k[len('FIGHTER_STATUS_KIND_'):])
        json.dump({str(k): v for k, v in m.items()}, open(path, 'w'))
    return path


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__); return 1
    if a[0] == '--list':
        for r in rows("lower(name1) like ? or lower(name2) like ?", ('%' + a[1].lower() + '%',) * 2):
            print('%4d  %s (%s) vs %s (%s)  stocks left %d-%d  %d s%s' % (r['id'], r['name1'], chara(r['chara1']), r['name2'], chara(r['chara2']),
                                                                       r['stocks1'], r['stocks2'], r['frames'] // 60, '  SUSPECT' if r['suspect'] else ''))
        return 0
    rid = int(a[0]); speed = int(a[a.index('--speed') + 1]) if '--speed' in a else 4
    r = rows('id = ?', (rid,))
    if not r:
        print('replay %d is not on the server' % rid); return 1
    r = r[0]
    d = os.path.join(OUT, str(rid)); os.makedirs(d, exist_ok=True)
    rp = os.path.join(d, '%d.ssbr' % rid)
    if not os.path.exists(rp):
        gz = subprocess.run(SSH + ['sudo -n cat /var/lib/ssbu-lobby/replays/' + r['file']], capture_output=True, timeout=120).stdout
        open(rp, 'wb').write(gzip.decompress(gz))
    c1, c2 = chara(r['chara1']), chara(r['chara2'])
    print('replay %d: %s (%s) vs %s (%s), %d frames, stocks left %d-%d%s' % (rid, r['name1'], c1, r['name2'], c2, r['frames'], r['stocks1'], r['stocks2'],
                                                                         ', MARKED SUSPECT (may not match the real fight)' if r['suspect'] else ''))
    fr, log = os.path.join(d, 'frames.txt'), os.path.join(d, 'game.log')
    if os.path.exists(fr):
        os.remove(fr)
    secs = 90 + r['frames'] // (60 * speed) + 30
    cmd = [os.path.join(REPO, 'deps', 'python', 'python.exe'), os.path.join(REPO, 'scripts', 'run.py'), '--play', '--build', BUILD,
           '--userdata', os.path.join(SAVES, 'saves'), '--seconds', str(secs), '--seq', os.path.join(HERE, 'seq_mainmenu.txt'), '--log', log,
           '--env', 'SSBU_GRAPHICS_CONFIG=' + os.path.join(SAVES, 'graphics.ini'), '--env', 'SSBU_ONLINE=off', '--env', 'SSBU_VOLUME=0',
           '--env', 'SSBU_REPLAY_TEST=' + rp, '--env', 'SSBU_REPLAY_TEST_ACTS=60:x%d' % speed, '--env', 'SSBU_FIGHT_HASH=' + fr]
    print('playing it (about %d s)...' % secs, flush=True)
    subprocess.run(cmd, cwd=REPO, capture_output=True)
    txt = open(log, encoding='utf-8', errors='replace').read() if os.path.exists(log) else ''
    m = re.search(r'checksums compared (\d+), MISMATCHES (\d+)', txt)
    print('played: %s' % ('checksums compared %s, mismatches %s' % m.groups() if m else 'NO checksum report (did the replay play?)'))
    if not os.path.exists(fr) or os.path.getsize(fr) < 1000:
        print('no frame data: see', log); return 1
    rep = subprocess.run([sys.executable, os.path.join(HERE, 'analyze.py'), fr, log, status_table(), r['name1'], c1, r['name2'], c2,
                          str(r['frames']), str(r['stocks1']), str(r['stocks2'])], capture_output=True, text=True)
    out = rep.stdout + rep.stderr
    open(os.path.join(d, 'report.txt'), 'w', encoding='utf-8').write(out)
    print(out)
    return 0


if __name__ == '__main__':
    sys.exit(main())
