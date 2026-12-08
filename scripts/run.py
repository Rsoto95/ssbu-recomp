#!/usr/bin/env python3
"""Start the built game (or run a scripted match) with the paths scripts/setup.py recorded.

    python scripts/run.py --userdata <folder for saves>                    play (window, sound)
    python scripts/run.py --userdata <folder> --seq tests/seq_battle_play.txt --seconds 240 --exe ssbu_match.exe
                                                                           scripted match: the input sequence is played,
                                                                           the window stays off-screen and muted when the exe
                                                                           is not named ssbu_native.exe / ssbu_user.exe

--linux runs the native Linux build (scripts/setup.py --target linux): build folder build-linux, exe ssbu_native. On Linux
it is the default when build-linux exists and build (a Windows cross build) does not; --userdata then defaults to
$XDG_DATA_HOME/ssbu-recomp/userdata (~/.local/share/ssbu-recomp/userdata).

--mac runs the native macOS build (scripts/setup.py --target macos): build folder build-macos, exe ssbu_native. On a Mac it is
the default when build-macos exists; --userdata then defaults to ~/Library/Application Support/ssbu-recomp/userdata, and
--play writes the game log to build-macos/logs/game_<time>.log (the last 10 are kept).

--userdata must be a folder you can lose: the game writes its save data there (use a copy when testing).
Options go to the game as environment variables (listed in BUILDING.md); --env NAME=VALUE adds one.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_location  # noqa: E402


def ini_on(path, key):
    """`key = on` (or 1 / yes / true) in a graphics.ini; False when the file or the key is missing."""
    try:
        with open(path, encoding='utf-8-sig', errors='replace') as f:
            for line in f:
                k, sep, v = line.partition('=')
                if sep and k.strip().lower() == key:
                    return v.split('#')[0].split(';')[0].strip().lower() in ('on', '1', 'yes', 'true')
    except OSError:
        pass
    return False


def ini_rollback_back_on(path):
    """(2026-11-28, owner: "esa opcion no deberia ser para siempre ... luego se tiene que poner el default rollback on")
    rollback = off in a graphics.ini holds for ONE start: this run plays without rollback and the file says on again, so
    the next start has it (a friend had turned it off once in F1 and every arena fight with him fell back to the game's
    own netcode for a whole day). Only that line changes; the file is written whole through a temporary one. True = done."""
    try:
        with open(path, 'rb') as f:
            data = f.read()
    except OSError:
        return False
    lines = data.split(b'\n')
    hit = False
    for i, line in enumerate(lines):
        k, sep, v = line.partition(b'=')
        key = k.strip().lower()
        if key.startswith(b'\xef\xbb\xbf'):
            key = key[3:].strip()
        if sep and key == b'rollback' and v.split(b'#')[0].split(b';')[0].strip().lower() in (b'off', b'0', b'no', b'false'):
            lines[i] = (b'\xef\xbb\xbf' if k.lstrip().startswith(b'\xef\xbb\xbf') else b'') + b'rollback = on' + (b'\r' if line.endswith(b'\r') else b'')
            hit = True
    if not hit:
        return False
    try:
        with open(path + '.tmp', 'wb') as f:
            f.write(b'\n'.join(lines))
        os.replace(path + '.tmp', path)
        return True
    except OSError:
        return False


DELAY_ONLY_RESTORE = {'a2f1f902', '2414b402', '1575d74c'}    # share_id.txt of OBEDDD, Hitboy, Laslowoomy (their log names)


def delay_only_restore(gini, config_dir):
    """(2026-11-29, owner: "a obedd, hitboy y laslowoomy enciendeles devuelta esa opcion ... solo 1 vez obvio ya luego si ellos
    la apagan es cuestion de ellos") runtime 9649ae0 (delay only for one start) turned their F1 > Online > Rollback: delay only
    off; on these three copies (config/share_id.txt) it is set on again ONCE: delay_only_restored = 1 marks it done, and
    whatever they choose afterwards is never touched."""
    try:
        sid = open(os.path.join(config_dir, 'share_id.txt')).read().strip()
    except OSError:
        return
    if sid not in DELAY_ONLY_RESTORE or ini_get(gini, 'delay_only_restored'):
        return
    try:
        with open(gini, 'rb') as f:
            data = f.read()
    except OSError:
        return
    nl = b'\r\n' if b'\r\n' in data else b'\n'
    lines = [l for l in data.split(nl) if l.split(b'=')[0].strip().lower().lstrip(b'\xef\xbb\xbf') not in (b'rollback_delay_only', b'delay_only_restored')]
    while lines and not lines[-1].strip():
        lines.pop()
    lines += [b'rollback_delay_only = on', b'delay_only_restored = 1', b'']
    try:
        with open(gini + '.tmp', 'wb') as f:
            f.write(nl.join(lines))
        os.replace(gini + '.tmp', gini)
        print('F1 > Online > Rollback mode is Low memory again (it was turned off by an update; once only, your later choice stays)')
    except OSError:
        pass


def ini_get(path, key):
    """The value of `key` in a graphics.ini (lower case, comments cut), or None when the file or the key is missing."""
    try:
        with open(path, encoding='utf-8-sig', errors='replace') as f:
            for line in f:
                k, sep, v = line.partition('=')
                if sep and k.strip().lower() == key:
                    return v.split('#')[0].split(';')[0].strip().lower()
    except OSError:
        pass
    return None


# (fork Rsoto95/ssbu-recomp, 2026-10-28) "Play SSBU.bat" plays as the group plays, with nothing to set up: online play
# in the "same network" mode over the Radmin network (the first game started is the lobby by itself, no program to run;
# the game's Local Wireless rooms: 1-on-1 rooms play with rollback) with rollback on and the settings the tests of
# 2026-10-28 used. In config\graphics.ini, rollback = off turns all of it off and group_lobby = off keeps the rest but
# connects as F1 > Online says; an --env given to run.py wins over all of them.
PLAY_LOBBY = 'lan'
PLAY_DEFAULTS = {
    # (the input delay: always automatic from the ping since 2026-11-05; SSBU_RB_NET_DELAY only for tests)
    # (2026-11-28, owner: "que normal sea el default para todos") SSBU_LATENCY is no longer set here: graphics.ini's
    # latency decides (normal by default; the uploaded logs: 22.7 % of the fight frames off their usual time on screen
    # with lowest, 0.08 % with normal). It was 'lowest' from 2026-11-05.
    'SSBU_LS_X_WW': '1',             # the ring tracks the writes to the big extras ranges with GetWriteWatch
    'SSBU_RB_AUDIO_OFF': '1',        # the audio threads held in a fight (the main thread empties their queue: SSBU_RB_AUDIO_PUMP)
    # (2026-11-05) re-run passes skip the presentation work that does not change the fight: the preparation kicks + lists
    # (49) and every presentation callee but the LIGHTING group (127 - 4 = 123). Lighting (lite group 4) was the cause of the
    # blue / black fighters that made all of them off on 2026-10-28 (tests/rb_lite_bisect.py: only group 4 turns the
    # fighters teal; with 49 / 123 / lastlite the re-runs replay the fight exactly and a re-run pass costs 3.0 ms instead
    # of 4.8). graphics.ini rerun_lite = off: the old full re-run passes (0 / 0 / 0).
    'SSBU_RB_SIM_SKIP': '49',
    'SSBU_RB_SIM_LITE': '123',
    'SSBU_RB_NET_LASTLITE': '1',
    # (2026-11-05) a rollback of 1 frame no longer saves the state of its re-run frame (the next real pass saves the
    # following one anyway; rollback_controller.c recap mode 6). graphics.ini rerun_lite = off: the old mode 5 too.
    'SSBU_RB_NET_RECAP': '6',
    # (2026-11-05) the learned set forgets the pages that did not change in the last 30 captures (they are made read-only
    # again; their next write brings them back): every capture compares and every load restores ~5,000 pages fewer.
    # tests/rb_lite_bisect.py: capture 1.97 -> 1.36 ms, load 2.04 -> 1.29 ms, the real pass ~0.6 ms slower (the page
    # faults), re-runs exact. graphics.ini rerun_lite = off: no decay (the old way).
    'SSBU_LS_DECAY': '30',
}


def auto_update(gini):
    """(fork, 2026-10-30) "Play SSBU.bat" brings the game up to date by itself: when GitHub's main branch has a newer commit
    than the one update.py last installed (build\\update_manifest.json), the installer runs as its Resume does (update.py,
    the new prebuilt runtime, the build steps that changed) and run.py starts again with the new code. True when it ran
    (the caller starts run.py again). One API call of a few hundred ms when nothing is new; no internet or a GitHub error:
    the installed game is played. Not in a git checkout (a developer's own copy: update.py by hand), not after a restart
    (SSBU_PLAY_UPDATED), and graphics.ini auto_update = off turns it off. Play SSBU.bat itself is never changed by it while it
    runs: cmd.exe reads a .bat at its byte offset, so a rewritten launcher would run broken lines."""
    if os.environ.get('SSBU_PLAY_UPDATED') or ini_get(gini, 'auto_update') in ('off', '0', 'no', 'false'):
        return False
    if os.path.exists(os.path.join(REPO, '.git')):
        return dev_update(gini)
    import update
    if update.channel_branch() != update.DEFAULT_BRANCH:
        print('Update channel: STAGING (test versions, they may break). F1 > About > "Back to normal updates" leaves it.')
    have = (update.read_manifest() or {}).get('commit')
    try:
        want = update.http('https://api.github.com/repos/%s/commits/%s' % (update.DEFAULT_REPO, update.channel_branch()),
                           'application/vnd.github.sha', timeout=8).decode().strip()
    except Exception as e:                            # no internet, GitHub down or its rate limit: play what is installed
        print('Update check skipped (%s): playing the installed version.' % e)
        return False
    # the code may be new already ("Update only" in the installer window runs update.py alone) while the prebuilt runtime
    # it names was never downloaded and installed: install.py keeps the package in deps\ once it used it
    pending = None
    try:
        with open(os.path.join(REPO, 'scripts', 'install.py'), encoding='utf-8') as f:
            m = re.search(r"RUNTIME_RELEASE = \('([^']+)'", f.read())
        if m and not os.path.isfile(os.path.join(REPO, 'deps', m.group(1).rsplit('/', 1)[-1])):
            pending = m.group(1).rsplit('/', 1)[-1]
        # (2026-11-02) the package downloaded but the game program never replaced (the old game was still closing: "Access
        # is denied"): the code said "up to date" from then on and the old exe was played for good. The exe names its
        # commit in its version ("<date>-<commit>"): another one than the release's is installed again.
        c = re.search(r'/runtime-([0-9a-f]{7})/', m.group(1)) if m else None
        exe = os.path.join(os.path.dirname(os.path.dirname(gini)), 'work', 'ssbu_native.exe')
        if not pending and c and os.path.isfile(exe):
            with open(exe, 'rb') as f:
                if not re.search(rb'\d{8}\.\d{4}-' + c.group(1).encode(), f.read()):
                    pending = m.group(1).rsplit('/', 1)[-1]
    except OSError:
        pass
    if not re.fullmatch(r'[0-9a-f]{40}', want) or (want == have and not pending):
        return False
    print('=' * 78)
    if want != have:
        print('A new version of the game is on GitHub (%s): installing it before the game starts.' % want[:7])
    else:
        print('The new game program (%s) is not installed yet: installing it before the game starts.' % pending)
    print('This usually takes under a minute (longer when the game itself has to be built again). Do not close this window.')
    print('=' * 78, flush=True)
    rc = subprocess.run([sys.executable, '-u', os.path.join(REPO, 'scripts', 'install.py'), '--no-gui', '--no-shortcuts'],
                        cwd=REPO).returncode
    if rc and runtime_only_update(os.path.join(os.path.dirname(os.path.dirname(gini)), 'work')):
        print('\nUpdate installed (the game program only).\n')
    elif rc:
        print('\nThe update did not finish (code %d). The game starts anyway; "Install SSBU.bat" > Resume finishes it.\n' % rc)
    else:
        print('\nUpdate installed.\n')
    return True


def exe_behind_release(work):
    """(2026-11-02) The release install.py names (runtime-<commit>) when build/work/ssbu_native.exe is another one (its
    version says "<date>.<time>-<commit>"), else None. Friends pressed "Update and restart" and got the same game: the code
    was updated but the game program was not (and nothing tried again)."""
    try:
        with open(os.path.join(REPO, 'scripts', 'install.py'), encoding='utf-8') as f:
            m = re.search(r"RUNTIME_RELEASE = \('[^']*/runtime-([0-9a-f]{7})/", f.read())
        exe = os.path.join(work, 'ssbu_native.exe')
        if not (m and os.path.isfile(exe)):
            return None
        with open(exe, 'rb') as f:
            return None if re.search(rb'\d{8}\.\d{4}-' + m.group(1).encode(), f.read()) else m.group(1)
    except OSError:
        return None


def ensure_release_exe(work):
    """(2026-11-02) Before the game opens: an installed copy whose game program is not the release's gets it now (the
    package of install.py, checked; a file still held by a closing game: tried again)."""
    want = exe_behind_release(work)
    if not want:
        return
    print('=' * 78)
    print('The game program is not the newest one (%s): installing it now.' % want, flush=True)
    for attempt in range(4):
        if runtime_only_update(work) or not exe_behind_release(work):
            print('The new game program is installed.')
            break
        time.sleep(5)
    else:
        print('The new game program could not be installed: close every game window and open "Play SSBU.bat" again.')
    print('=' * 78, flush=True)


UPDATE_ASKED = False    # (2026-11-02) this launcher was started by the game's "Update and restart" (SSBU_UPDATE_WAIT_PID)


def git_head():
    try:
        return subprocess.run(['git', '-C', REPO, 'rev-parse', 'HEAD'], capture_output=True, text=True, timeout=20).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ''


def dev_update(gini):
    """(2026-11-02) A git checkout (the developer's own copy) is never updated by itself. With graphics.ini auto_update = ask
    the game still says when GitHub has a newer version (update_watch) and F1 > "Update and restart" brings it in, only when
    pressed: `git pull --ff-only` (refused while tracked files have changes not committed: nothing is touched then) and the
    prebuilt runtime it names (runtime_only_update). True when the code changed (run.py starts again with it)."""
    if not (UPDATE_ASKED and ini_get(gini, 'auto_update') == 'ask'):
        return False
    print('=' * 78)
    print('Update asked in the game (F1 > Update and restart): this is a git checkout, updating it with git.')
    dirty = subprocess.run(['git', '-C', REPO, 'status', '--porcelain', '--untracked-files=no'], capture_output=True, text=True).stdout.strip()
    if dirty:
        print('NOT updated: files of the project have changes that are not committed (commit or stash them first):')
        print(dirty)
        print('=' * 78)
        return False
    before = git_head()
    # (2026-11-05, owner) F1 > About > Version to follow in a git checkout: the branch update_channel.txt names (main when
    # there is none) is switched to first
    import update
    want = update.channel_branch()
    cur = subprocess.run(['git', '-C', REPO, 'rev-parse', '--abbrev-ref', 'HEAD'], capture_output=True, text=True).stdout.strip()
    if want and cur and want != cur:
        print('Version to follow: branch %s (this copy was on %s): switching with git.' % (want, cur))
        subprocess.run(['git', '-C', REPO, 'fetch', 'origin', want])
        if subprocess.run(['git', '-C', REPO, 'checkout', want]).returncode:
            print('NOT switched: git checkout %s failed; the copy stays on %s.' % (want, cur))
    rc = subprocess.run(['git', '-C', REPO, 'pull', '--ff-only']).returncode
    if rc:
        print('NOT updated: git pull --ff-only failed (code %d): this copy has commits GitHub does not have.' % rc)
        print('=' * 78)
        return False
    changed = git_head() != before
    try:
        work = os.path.join(os.path.abspath(build_location.get()), 'work')
        if runtime_only_update(work):
            print('The prebuilt game program of this version is installed.')
    except Exception as e:                                  # (the code is new anyway: Install SSBU.bat > Resume can finish it)
        print('The game program was not installed (%s): "Install SSBU.bat" > Resume installs it.' % e)
    print('Updated (%s -> %s).' % (before[:7], git_head()[:7]) if changed else 'The code was already the newest.')
    print('=' * 78)
    return changed


def linux_update(gini):
    """Update Linux sources and rebuild a stale runtime. Return True when the launcher must restart."""
    if ini_get(gini, 'auto_update') in ('off', '0', 'no', 'false'):
        return False
    if linux_source_update(gini):
        # Load the updated launcher and build scripts before compiling the runtime.
        return True
    from linux import prepare_current_runtime as runtime
    build = os.path.dirname(os.path.dirname(gini))
    try:
        current, reason = runtime.status(build)
    except (OSError, ValueError, subprocess.SubprocessError) as e:
        print('Linux runtime check failed: %s; playing the installed executable.' % e)
        return False
    if not current:
        print('Linux runtime needs rebuilding: %s.' % reason, flush=True)
        linux_rebuild(gini)
    return False


def linux_source_update(gini):
    """Fast-forward the followed Linux branch. True restarts the launcher with the new build code.

    linux_update() checks the executable separately, even when Git has no new commits.
    This function only updates sources and respects the configured update policy.
    """
    if os.environ.get('SSBU_PLAY_UPDATED') or ini_get(gini, 'auto_update') in ('off', '0', 'no', 'false'):
        return False
    if ini_get(gini, 'auto_update') == 'ask' and not globals().get('UPDATE_ASKED', False):
        return False
    if not os.path.exists(os.path.join(REPO, '.git')):
        return False

    def git(*arguments, **options):
        return subprocess.run(
            ['git', '-C', REPO] + list(arguments),
            capture_output=True,
            text=True,
            **options,
        )

    try:
        branch = git('rev-parse', '--abbrev-ref', 'HEAD', timeout=20).stdout.strip()
        if not branch or branch == 'HEAD':
            return False
        # F1 writes a one-time branch request. Consume it so later manual checkouts stay on their chosen branch.
        import update
        requested_branch = update.channel_branch() if os.path.exists(update.CHANNEL_FILE) else branch
        if requested_branch != branch:
            if git('status', '--porcelain', '--untracked-files=no').stdout.strip():
                print('NOT switched to the version "%s" chosen in F1: files of the project have changes that are not committed.' % requested_branch)
                return False
            fetch_result = git('fetch', '-q', 'origin', requested_branch, timeout=60)
            if fetch_result.returncode or git('checkout', '-q', '-B', requested_branch, 'FETCH_HEAD').returncode:
                reason = (fetch_result.stderr.strip().splitlines() or ['checkout failed'])[-1]
                print('NOT switched to the version "%s" chosen in F1 (git: %s): playing this version.' % (requested_branch, reason))
                return False
            try:
                os.remove(update.CHANNEL_FILE)
            except OSError:
                pass
            print('=' * 78)
            print('Switched to the version "%s" chosen in F1 > About (was "%s"). Building the game program again (a few minutes; do not close this window).' % (requested_branch, branch), flush=True)
            return True
        if os.path.exists(update.CHANNEL_FILE):
            try:
                os.remove(update.CHANNEL_FILE)
            except OSError:
                pass
        fetch_result = git('fetch', '-q', 'origin', branch, timeout=60)
        if fetch_result.returncode:
            print('Update check skipped (git fetch: %s): playing this version.' % (fetch_result.stderr.strip().splitlines() or ['failed'])[-1])
            return False
        local_commit = git('rev-parse', 'HEAD').stdout.strip()
        remote_commit = git('rev-parse', 'FETCH_HEAD').stdout.strip()
        if (
            not remote_commit
            or local_commit == remote_commit
            or git('merge-base', '--is-ancestor', remote_commit, 'HEAD').returncode == 0
        ):
            return False
    except (OSError, subprocess.SubprocessError) as e:
        print('Update check skipped (%s): playing this version.' % e)
        return False
    print('=' * 78)
    print('A new version of the game is on GitHub (%s, branch %s): updating before the game starts.' % (remote_commit[:7], branch))
    local_changes = git('status', '--porcelain', '--untracked-files=no').stdout.strip()
    if local_changes:
        print('NOT updated: files of the project have changes that are not committed (commit or stash them first):')
        print(local_changes)
        print('=' * 78, flush=True)
        return False
    exit_code = subprocess.run(['git', '-C', REPO, 'pull', '--ff-only', 'origin', branch]).returncode
    if exit_code:
        print('NOT updated: git pull --ff-only failed (code %d): this copy has commits GitHub does not have.' % exit_code)
        print('=' * 78, flush=True)
        return False
    print('Code updated (%s -> %s). Building the game program again (a few minutes; do not close this window).' % (local_commit[:7], git('rev-parse', 'HEAD').stdout.strip()[:7]), flush=True)
    return True


def linux_rebuild_command(build):
    """Choose a runtime-only build or full game-code setup, using the saved dump paths."""
    from linux import prepare_current_runtime as runtime

    dump_options = []
    try:
        with open(os.path.join(build, 'state.json'), encoding='utf-8') as state_file:
            dump_paths = json.load(state_file).get('dump') or {}
        for name in ('exefs', 'romfs', 'sysdata'):
            if dump_paths.get(name):
                dump_options += ['--' + name, dump_paths[name]]
    except (OSError, ValueError):
        pass

    command = [
        sys.executable, '-u',
        os.path.join(REPO, 'scripts/linux/prepare_current_runtime.py'),
        '--build', build,
    ]
    if runtime.needs_game_setup(build):
        print('Game-code inputs changed: running setup from tables, including generated code and modules.', flush=True)
        command = [
            sys.executable, '-u', os.path.join(REPO, 'scripts/setup.py'),
            '--target', 'linux', '--build', build,
        ] + dump_options + ['--from', 'tables']
    return command


def linux_rebuild(gini):
    """Run the build, report its log and recovery command, and return whether it succeeded."""
    build = os.path.dirname(os.path.dirname(gini))
    command = linux_rebuild_command(build)
    os.makedirs(os.path.join(build, 'logs'), exist_ok=True)
    log_path = os.path.join(build, 'logs/linux_runtime_update.log')
    print('Building before play; log: %s' % log_path, flush=True)
    try:
        with open(log_path, 'ab') as stream:
            stream.write(('\n$ ' + subprocess.list2cmdline(command) + '\n').encode())
            stream.flush()
            exit_code = subprocess.run(
                command, cwd=REPO, stdout=stream, stderr=subprocess.STDOUT,
            ).returncode
    except OSError as error:
        print('Could not start Linux runtime build: %s' % error)
        exit_code = 1

    if exit_code:
        print('\nThe game program was not built again (code %d): the game starts with the one built before. To finish it by hand:' % exit_code)
        print('  ' + subprocess.list2cmdline(command))
        print('Build log: %s. The next normal launch will retry.' % log_path)
    else:
        print('\nUpdate installed.')
    print('=' * 78, flush=True)
    return exit_code == 0


MAC_BUILT_COMMIT = 'mac_built_commit.txt'      # (in the macOS build folder) the commit the game program was last built from


def mac_update(gini):
    """(2026-12-07) macOS, ./play_mac.sh in a git checkout: as Linux does at ./play.sh, the followed branch is fast-forwarded
    (linux_source_update: nothing is pulled while tracked files have changes of yours) and, when the code is newer than the
    game program, it is built again before the game opens (mac_rebuild). graphics.ini auto_update = off: neither.
    True when the code changed (run.py starts again with the new scripts, which then build)."""
    if ini_get(gini, 'auto_update') in ('off', '0', 'no', 'false'):
        return False
    if linux_source_update(gini):
        return True
    head = git_head() if os.path.exists(os.path.join(REPO, '.git')) else ''
    if not head:
        return False
    build = os.path.dirname(os.path.dirname(gini))
    try:
        with open(os.path.join(build, MAC_BUILT_COMMIT), encoding='utf-8') as f:
            built = f.read().strip()
    except OSError:
        built = ''
    if built != head:
        print('=' * 78)
        print('The game program was built from %s, the code is at %s: building it again before the game starts '
              '(a few minutes; do not close this window).' % (built[:7] or 'an unknown version', head[:7]), flush=True)
        mac_rebuild(gini, head)
    return False


def mac_rebuild(gini, head):
    """setup.py --target macos --from tables with the dump paths of the first build (state.json): lifting and the compilers
    redo only what changed. The Mac is kept awake (caffeinate). On success the commit is recorded; on a failure the game
    starts with the program built before, and the next launch tries again."""
    build = os.path.dirname(os.path.dirname(gini))
    dump_options = []
    try:
        with open(os.path.join(build, 'state.json'), encoding='utf-8') as state_file:
            dump_paths = json.load(state_file).get('dump') or {}
        for name in ('exefs', 'romfs', 'sysdata'):
            if dump_paths.get(name):
                dump_options += ['--' + name, dump_paths[name]]
    except (OSError, ValueError):
        pass
    command = [sys.executable, '-u', os.path.join(REPO, 'scripts', 'setup.py'), '--target', 'macos', '--build', build] + \
        dump_options + ['--from', 'tables']
    if shutil.which('caffeinate'):
        command = ['caffeinate', '-ims'] + command
    os.makedirs(os.path.join(build, 'logs'), exist_ok=True)
    log_path = os.path.join(build, 'logs', 'mac_update.log')
    print('Building before play; log: %s' % log_path, flush=True)
    started = time.strftime('%Y-%m-%d %H:%M')                # (state.json records each step's end to the minute)
    try:
        with open(log_path, 'ab') as stream:
            stream.write(('\n$ ' + subprocess.list2cmdline(command) + '\n').encode())
            stream.flush()
            exit_code = subprocess.run(command, cwd=REPO, stdout=stream, stderr=subprocess.STDOUT).returncode
    except OSError as error:
        print('Could not start the macOS build: %s' % error)
        exit_code = 1
    if exit_code:
        # the program was linked in this run and only `check` (the self-tests after it) failed: the update is in, the failed
        # test is reported, and it is not built again at every start for that
        try:
            with open(os.path.join(build, 'state.json'), encoding='utf-8') as state_file:
                linked = ((json.load(state_file).get('done') or {}).get('link') or {}).get('at', '') >= started
        except (OSError, ValueError, AttributeError):
            linked = False
        if linked:
            print('\nThe game program is built, but a self-test after it failed (step check; see %s and build-macos/logs/check_*.log).' % log_path)
            exit_code = 0
    if exit_code:
        print('\nThe game program was not built again (code %d): the game starts with the one built before. To finish it by hand:' % exit_code)
        print('  ' + subprocess.list2cmdline(command))
        print('Build log: %s. The next launch tries again.' % log_path)
    else:
        try:
            with open(os.path.join(build, MAC_BUILT_COMMIT), 'w', encoding='utf-8') as f:
                f.write(head + '\n')
        except OSError:
            pass
        print('\nUpdate installed.')
    print('=' * 78, flush=True)
    return exit_code == 0


def update_watch_wanted(gini):
    """(fork, 2026-11-01) the same conditions as auto_update, minus the restart guard: a player's installed copy, not a git checkout.
    (2026-11-02) A git checkout too with auto_update = ask: it is told, and updates only when "Update and restart" is pressed."""
    if os.path.exists(os.path.join(REPO, '.git')):
        return ini_get(gini, 'auto_update') == 'ask'
    return ini_get(gini, 'auto_update') not in ('off', '0', 'no', 'false')


def update_watch(flag):
    """(fork, 2026-11-01) While the game runs: GitHub's main branch is asked every 10 minutes (one API call); a commit newer
    than the installed one (build\\update_manifest.json) writes `flag` (its first 7 characters). The game reads that file
    (menu.cpp update_check): a message, and F1 > "Update and restart", which starts this launcher again in a new window
    (SSBU_UPDATE_CMD) and closes the game; auto_update then installs it before the game opens again."""
    import threading
    import update

    def watch():
        have = git_head() if os.path.exists(os.path.join(REPO, '.git')) else (update.read_manifest() or {}).get('commit')
        while True:
            time.sleep(600)
            try:
                want = update.http('https://api.github.com/repos/%s/commits/%s' % (update.DEFAULT_REPO, update.channel_branch()),
                                   'application/vnd.github.sha', timeout=8).decode().strip()
            except Exception:                         # no internet, GitHub down or its rate limit: next time
                continue
            if re.fullmatch(r'[0-9a-f]{40}', want) and want != have:
                try:
                    with open(flag, 'w') as f:
                        f.write(want[:7])
                    print('A new version of the game is on GitHub (%s): F1 > "Update and restart" installs it.' % want[:7], flush=True)
                except OSError:
                    pass
                return
    threading.Thread(target=watch, daemon=True).start()


def wait_for_old_game():
    """(fork, 2026-11-01) started by the game's "Update and restart" (SSBU_UPDATE_WAIT_PID): the old game is let close before
    the update replaces its files (at most 60 s)."""
    pid = os.environ.pop('SSBU_UPDATE_WAIT_PID', '')
    if os.name != 'nt' or not pid.isdigit():
        return
    import ctypes
    k = ctypes.windll.kernel32
    h = k.OpenProcess(0x00100000, False, int(pid))   # SYNCHRONIZE
    if h:
        print('Waiting for the game to close...', flush=True)
        k.WaitForSingleObject(h, 60000)
        k.CloseHandle(h)


def runtime_only_update(work):
    """(fork, 2026-10-30) The installer stopped (a tester's copy had no extracted dump left and the game files had moved: its
    "Find your game files" step cannot pass), but a new prebuilt runtime changes only the exe and its DLLs, which need no
    game files. The package install.py names is downloaded and checked (its SHA-256; it fits this copy of the project; its
    game-data interface is the one of the game DLL built here, build\\work\\game_data.h) and its .exe / .dll files are copied
    into build\\work, the old exe kept as ssbu_native_previous.exe. True when done; on any doubt False (nothing changed)."""
    import hashlib
    import zipfile
    import setup
    import update
    try:
        with open(os.path.join(REPO, 'scripts', 'install.py'), encoding='utf-8') as f:
            m = re.search(r"RUNTIME_RELEASE = \('([^']+)',\s*'([0-9a-f]{64})'\)", f.read())
        if not m or not os.path.isfile(os.path.join(work, 'ssbu_game_eh_o1.dll')):
            return False
        url, sha = m.group(1), m.group(2)
        dst = os.path.join(REPO, 'deps', url.rsplit('/', 1)[-1])
        if not (os.path.isfile(dst) and hashlib.sha256(open(dst, 'rb').read()).hexdigest() == sha):
            print('Downloading the game program only: %s' % url, flush=True)
            data = update.http(url, timeout=300)
            if hashlib.sha256(data).hexdigest() != sha:
                print('The download does not match its SHA-256: not used.')
                return False
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst + '.part', 'wb') as f:
                f.write(data)
            os.replace(dst + '.part', dst)
        man = setup.read_manifest(dst)
        why = setup.runtime_mismatch(man) if man else 'not a runtime package'
        if why and man and 'game-data interface' not in why:
            # (2026-11-03) a player's copy with some files unlike the release's (kept edits, an old leftover): the program
            # is installed anyway; what it must fit is the game built here, checked below (game_data.h). Friends stayed on
            # the old program for good while their code was the newest.
            # (2026-12-07, owner: "it says my version is old, it happens often") a git checkout too: main often has runtime
            # commits not released yet, the release was refused for them and the game blocked Online as an OLD program.
            print('Note: %s. The game program is installed anyway (it only has to fit the game built here).' % why)
            why = None
        if why:
            print('The game program cannot be installed alone: %s' % why)
            return False
        with open(os.path.join(work, 'game_data.h'), encoding='utf-8', errors='replace') as f:
            built = re.search(r'#define GAME_DATA_VERSION (\d+)', f.read())
        if not built or int(built.group(1)) != man.get('game_data_version'):
            print('The game program cannot be installed alone: the game here was built for another game-data interface '
                  '(%s, the package %s): "Install SSBU.bat" > Resume is needed.' % (built.group(1) if built else '?', man.get('game_data_version')))
            return False
        files = {n: v for n, v in man['files'].items() if n.lower().endswith(('.exe', '.dll'))}
        exe = os.path.join(work, 'ssbu_native.exe')
        with zipfile.ZipFile(dst) as z:
            for n, v in files.items():
                data = z.read(n)
                if hashlib.sha256(data).hexdigest() != v['sha256']:
                    print('%s in the package does not match its manifest: not installed.' % n)
                    return False
            if os.path.isfile(exe):
                shutil.copy2(exe, os.path.join(work, 'ssbu_native_previous.exe'))
            for n in files:
                new, target = os.path.join(work, n + '.new'), os.path.join(work, n)
                with open(new, 'wb') as f:
                    f.write(z.read(n))
                # (2026-11-03) a file held for a moment (OneDrive syncing it, the old game still closing): tried again for
                # ~20 s; still held: the old one is renamed aside (Windows allows that for a running exe) and removed later
                for attempt in range(20):
                    try:
                        os.replace(new, target)
                        break
                    except PermissionError:
                        if attempt == 19:
                            aside = target + '.old%d' % int(time.time())
                            os.replace(target, aside)
                            os.replace(new, target)
                            print('%s was in use: the old one is kept as %s.' % (n, os.path.basename(aside)))
                            break
                        time.sleep(1)
        for old in os.listdir(work):                      # (the ones set aside earlier, when no longer in use)
            if re.search(r'\.(exe|dll)\.old\d+$', old):
                try:
                    os.remove(os.path.join(work, old))
                except OSError:
                    pass
        print('Installed %s from %s (the previous exe is ssbu_native_previous.exe).' % (', '.join(sorted(files)), os.path.basename(dst)))
        return True
    except Exception as e:                            # a download, a locked file, a bad zip: the installed game is played
        print('The game program could not be installed alone (%s).' % e)
        return False


def ensure_firewall(exe, build, gini):
    """(fork, 2026-10-30) An inbound Windows Firewall rule for the game, made once with one administrator prompt. Without it
    a friend's Windows drops the lobby's beacon and the other games' packets on the Radmin network (usually a Public network):
    their game makes a lobby of its own, the others move to it, everything is relayed through that PC (ping 150 ms, ten
    times the rollbacks; testers' logs 2026-10-29). The rule is named "SSBU native" like the one of "Instalar fix 60fps.bat";
    a refused prompt is remembered in <build>\\firewall_refused.txt and not asked again (delete the file to be asked again).
    graphics.ini firewall = off turns the check off."""
    if ini_get(gini, 'firewall') in ('off', '0', 'no', 'false'):
        return
    refused = os.path.join(build, 'firewall_refused.txt')
    q = exe.replace("'", "''")

    def rules():
        """(2026-11-05) (allow, block): enabled inbound rules for this exe that allow / block it, None when it cannot be
        asked. Before, any rule named "SSBU native" with the path counted, and a BLOCK rule was not looked at: Windows makes
        block rules when its own prompt is cancelled, and those win over an allow rule (two friends: no prompt, every
        packet of the other player dropped, the match relayed through the server at 150+ ms)."""
        ps = ("$ErrorActionPreference='SilentlyContinue'; Get-NetFirewallApplicationFilter -Program '%s' | Get-NetFirewallRule | "
              "Where-Object { $_.Direction -eq 'Inbound' -and $_.Enabled -eq 'True' } | ForEach-Object { 'R ' + $_.Action }" % q)
        try:
            r = subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True, timeout=30)
        except (OSError, subprocess.SubprocessError):
            return None                               # PowerShell missing or stuck: nothing is asked
        if r.returncode != 0:
            return None
        acts = [ln.strip()[2:] for ln in r.stdout.decode('mbcs', 'replace').splitlines() if ln.strip().startswith('R ')]
        return 'Allow' in acts, 'Block' in acts

    st = rules()
    if st is None or (st[0] and not st[1]):
        return
    try:                                              # a refusal: asked again after a day, not never
        with open(refused, encoding='utf-8') as f:
            if os.path.normcase(f.read().strip()) == os.path.normcase(exe) and time.time() - os.path.getmtime(refused) < 86400:
                return 'blocked' if st[1] else 'missing'
    except OSError:
        pass
    if st[1]:
        print('The Windows Firewall BLOCKS the game (a "Cancel" on a Windows prompt makes such a rule): the other players\n'
              'cannot reach you (high ping, every match through the server, error 2618). Windows now asks for administrator\n'
              'permission to remove the block and allow the game. Press "Yes".')
    else:
        print('The Windows Firewall has no rule for the game yet: without it the other players may not reach you (disconnects,\n'
              'high ping, error 2618). Windows now asks for administrator permission ONCE to add it. Press "Yes".')
    inner = ("Get-NetFirewallApplicationFilter -Program '%s' | Get-NetFirewallRule | Where-Object { $_.Direction -eq 'Inbound' -and "
             "$_.Action -eq 'Block' } | Remove-NetFirewallRule; New-NetFirewallRule -DisplayName 'SSBU native' -Direction Inbound "
             "-Program '%s' -Action Allow -Profile Any | Out-Null" % (q, q))
    outer = ("Start-Process powershell -Verb RunAs -Wait -WindowStyle Hidden -ArgumentList '-NoProfile','-Command','%s'"
             % inner.replace("'", "''"))
    try:
        subprocess.run(['powershell', '-NoProfile', '-Command', outer], capture_output=True, timeout=120)
    except (OSError, subprocess.SubprocessError):
        pass
    st = rules()
    if st and st[0] and not st[1]:
        print('Firewall rule added: the game is allowed.')
        try:
            os.remove(refused)
        except OSError:
            pass
        return
    print('The firewall rule was not added (the permission was refused). Asked again tomorrow; to be asked at the next\n'
          'start delete  %s' % refused)
    try:
        with open(refused, 'w', encoding='utf-8') as f:
            f.write(exe)
    except OSError:
        pass
    return 'blocked' if st and st[1] else 'missing'      # (2026-11-05, owner) the game says it on screen (menu.cpp firewall_notice)


def uffd_warn():
    """Linux: the rollback ring's write watch runs on userfaultfd (plat_posix.c ww_init). Warn only when the kernel
    would actually refuse it: try the syscall and the UFFDIO_API handshake exactly as ww_init does. (Reading
    vm.unprivileged_userfaultfd is NOT this check: it is 0 on Fedora, but user-mode-only faults are allowed and the
    ring works.)"""
    if os.uname().machine != 'x86_64':
        return
    try:
        import ctypes
        libc = ctypes.CDLL(None, use_errno=True)
        fd = libc.syscall(323, os.O_CLOEXEC | os.O_NONBLOCK | 1)        # userfaultfd(UFFD_USER_MODE_ONLY)
        if fd >= 0:
            api = (ctypes.c_uint64 * 3)(0xAA, (1 << 13) | (1 << 15), 0)  # UFFD_API; WP_UNPOPULATED | WP_ASYNC
            ok = libc.ioctl(fd, 0xC018AA3F, api) == 0                   # UFFDIO_API, same answer ww_init needs
            os.close(fd)
            if ok:
                return
    except (OSError, AttributeError):
        pass
    print('WARNING: the kernel refused userfaultfd write protection (what the rollback ring\'s write watch needs):\n'
          'the rollback ring cannot start (online play falls back to delay-based). Until the next boot:\n'
          '  sudo sysctl vm.unprivileged_userfaultfd=1\n'
          'for good:\n'
          '  echo vm.unprivileged_userfaultfd=1 | sudo tee /etc/sysctl.d/90-ssbu-uffd.conf\n'
          '(or give only the game exe the capability: sudo setcap cap_sys_ptrace=ep <build>/work/ssbu_native)\n'
          'These workarounds weaken the machine: the sysctl lets every local process use userfaultfd, and\n'
          'cap_sys_ptrace lets this executable inspect other processes. Use them only on a machine you trust,\n'
          'and undo them when done (sudo rm /etc/sysctl.d/90-ssbu-uffd.conf; sudo sysctl vm.unprivileged_userfaultfd=0;\n'
          'sudo setcap -r <exe>).')
    sys.stdout.flush()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--userdata', help='the save folder (required, except with --play)')
    ap.add_argument('--play', action='store_true', help='what "Play SSBU.bat" does: the saves in <build>\\saves, until you quit; '
                                                        'a plain message when the game is not built yet')
    ap.add_argument('--build', default=None, help='build folder (default: the install location of build_location.txt, else <repo>/build; <repo>/build-linux with --linux)')
    ap.add_argument('--linux', action='store_true', help='the native Linux build (default build folder build-linux, exe ssbu_native, '
                                                        'saves in ~/.local/share/ssbu-recomp/userdata unless --userdata)')
    ap.add_argument('--seconds', type=int, default=0, help='stop after this many seconds (0 = play until you quit)')
    ap.add_argument('--seq', help='input sequence file (tests/seq_*.txt): lines starting with # are comments')
    ap.add_argument('--exe', help='exe name inside build/work (default ssbu_native.exe, ssbu_native with --linux); a copy of it is made if missing')
    ap.add_argument('--refresh', action='store_true', help='copy ssbu_native.exe over --exe again when the copy is older than it')
    ap.add_argument('--seed', help='SSBU_FIXED_SEED value (deterministic random numbers)')
    ap.add_argument('--log', help='write the game output to this file instead of the console')
    ap.add_argument('--env', action='append', default=[], help='NAME=VALUE, may be repeated')
    ap.add_argument('--mac', action='store_true', help='the native macOS build (default build folder build-macos, exe ssbu_native, '
                                                      'saves in ~/Library/Application Support/ssbu-recomp/userdata unless --userdata)')
    a = ap.parse_args()
    global UPDATE_ASKED
    UPDATE_ASKED = bool(os.environ.get('SSBU_UPDATE_WAIT_PID'))
    wait_for_old_game()
    if a.play and os.name == 'nt' and not (a.linux or a.mac or a.build) and \
            auto_update(os.path.join(os.path.abspath(build_location.get()), 'config', 'graphics.ini')):
        # the new run.py (and the rest) runs from here on; the launcher's own arguments again
        return subprocess.run([sys.executable, os.path.abspath(__file__)] + sys.argv[1:],
                              env=dict(os.environ, SSBU_PLAY_UPDATED='1')).returncode
    if a.play and os.name == 'nt' and not (a.linux or a.mac or a.build) and not os.path.exists(os.path.join(REPO, '.git')):
        try:
            ensure_release_exe(os.path.join(os.path.abspath(build_location.get()), 'work'))
        except Exception as e:                            # (never keeps the game from starting)
            print('The game program check was skipped (%s).' % e)
    if sys.platform.startswith('linux') and not a.linux and not a.build and not os.path.exists(os.path.join(REPO, 'build', 'state.json')):
        a.linux = True
    if sys.platform == 'darwin' and not a.mac and not a.linux and not a.build and os.path.exists(os.path.join(REPO, 'build-macos', 'state.json')):
        a.mac = True
    if a.mac:
        a.build = os.path.abspath(a.build or os.path.join(REPO, 'build-macos'))
        if not a.userdata:
            a.userdata = os.path.expanduser('~/Library/Application Support/ssbu-recomp/userdata')
        if not os.path.exists(os.path.join(a.build, 'state.json')):
            print('no build in %s: run scripts/setup.py --target macos first (BUILDING_MAC.md)' % a.build)
            return 1
        if a.play and a.exe in (None, 'ssbu_native') and mac_update(os.path.join(a.build, 'config', 'graphics.ini')):
            # (2026-12-07) the new run.py (and the rest) runs from here on, and builds; the launcher's own arguments again
            return subprocess.run([sys.executable, os.path.abspath(__file__)] + sys.argv[1:],
                                  env=dict(os.environ, SSBU_PLAY_UPDATED='1')).returncode
        if a.play and not a.log:                      # the game's log to a file (as --play does on Windows), the last 10 kept
            logs = os.path.join(a.build, 'logs')
            os.makedirs(logs, exist_ok=True)
            a.log = os.path.join(logs, time.strftime('game_%Y%m%d_%H%M%S.log'))
            old = sorted(n for n in os.listdir(logs) if n.startswith('game_') and n.endswith('.log'))
            for n in old[:-9]:
                try:
                    os.remove(os.path.join(logs, n))
                except OSError:
                    pass
            print('Playing. The game log goes to %s. Close the game window to quit.' % a.log)
    elif a.linux:
        a.build = os.path.abspath(a.build or os.path.join(REPO, 'build-linux'))
        if not a.userdata:
            a.userdata = os.path.join(os.environ.get('XDG_DATA_HOME') or os.path.expanduser('~/.local/share'), 'ssbu-recomp', 'userdata')
        if not os.path.exists(os.path.join(a.build, 'state.json')):
            print('no build in %s: run scripts/setup.py --target linux first (BUILDING_LINUX.md)' % a.build)
            return 1
        if a.play and a.exe in (None, 'ssbu_native') and linux_update(os.path.join(a.build, 'config', 'graphics.ini')):
            # the new run.py (and the rest) runs from here on; the launcher's own arguments again
            return subprocess.run([sys.executable, os.path.abspath(__file__)] + sys.argv[1:],
                                  env=dict(os.environ, SSBU_PLAY_UPDATED='1')).returncode
        if a.play and not a.log:                     # (2026-11-06) the game's log to a file, the last 10 kept, as on macOS:
            logs = os.path.join(a.build, 'logs')      # what is sent to the group's server after each online match
            os.makedirs(logs, exist_ok=True)
            a.log = os.path.join(logs, time.strftime('game_%Y%m%d_%H%M%S.log'))
            old = sorted(n for n in os.listdir(logs) if n.startswith('game_') and n.endswith('.log'))
            for n in old[:-9]:
                try:
                    os.remove(os.path.join(logs, n))
                except OSError:
                    pass
            print('Playing. The game log goes to %s (F1 > Log shows it). Close the game window to quit.' % a.log)
    else:
        a.build = os.path.abspath(a.build or build_location.get())   # the game runs in build\work: a relative --build would point elsewhere there
        if a.play:
            a.userdata = a.userdata or os.path.join(a.build, 'saves')
            if not (os.path.isfile(os.path.join(a.build, 'work', 'ssbu_native.exe')) and os.path.isfile(os.path.join(a.build, 'state.json'))):
                print('The game is not built yet (looked in %s): double-click "Install SSBU.bat" first.' % a.build)
                return 1
            gone = [f for f in ('ssbu_game_eh_o1.dll', 'SDL3.dll', 'ssbu_glslang.dll') if not os.path.isfile(os.path.join(a.build, 'work', f))]
            if gone:
                print('The game files are incomplete: %s missing in %s.\n'
                      'Usually an antivirus removed it (Windows Security > Virus & threat protection > Protection history: restore it\n'
                      'and allow it), or the installation stopped before the end. Double-click "Install SSBU.bat" and press Resume:\n'
                      'it makes the missing files again in a few minutes.' % (', '.join(gone), os.path.join(a.build, 'work')))
                return 1
            if not a.log:                             # the game's output to a file, not the console: a console that keeps
                logs = os.path.join(a.build, 'logs')  # scrolling costs frames (testers, 2026-10-20); F1 > Log shows the file
                os.makedirs(logs, exist_ok=True)
                a.log = os.path.join(logs, time.strftime('game_%Y%m%d_%H%M%S.log'))
                old = sorted(n for n in os.listdir(logs) if n.startswith('game_') and n.endswith('.log'))
                for n in old[:-9]:                    # keep the last 10 game logs
                    try:
                        os.remove(os.path.join(logs, n))
                    except OSError:
                        pass
                print('Playing. The game log goes to %s (F1 > Log shows it). This window can stay minimised.' % a.log)
        if not a.userdata:
            ap.error('--userdata is required (or --play)')
    main_exe = 'ssbu_native' if (a.linux or a.mac) else 'ssbu_native.exe'
    a.exe = a.exe or main_exe
    state_file = os.path.join(a.build, 'state.json')
    with open(state_file) as f:
        state = json.load(f)
    work = os.path.join(a.build, 'work')
    rollback = False
    gini = os.path.join(a.build, 'config', 'graphics.ini')
    try:                                              # (2026-11-04) a graphics.ini the game has not moved to "rollback on by default"
        with open(gini, 'rb') as f:                   # yet (gfx_options.c ini_migrate_online_defaults, at its start): on this run too
            rb_moved = b'Battle Arenas and rollback netcode are on by default' in f.read()
    except OSError:
        rb_moved = True
    # (2026-11-11) any exe name but the old rollback pair's: a Linux friend's copy under another name (ssbu_runtime_current)
    # started WITHOUT rollback, and every Battle Arena fight with him fell back to the game's own netcode ("no opponent
    # found in 10 s"). Before, only main_exe got it.
    old_rb_exe = os.path.splitext(a.exe)[0].endswith('_rb')
    if a.play:
        delay_only_restore(gini, os.path.join(os.path.dirname(gini)))
    # (2026-11-27) macOS: rollback as on Windows and Linux (the owner's first test started from SSBU.app, which cannot pass a
    # variable, so nothing asked for rollback and no handshake came); SSBU_MAC_ROLLBACK=0 in the environment: without it
    if a.play and not old_rb_exe and (not a.mac or os.environ.get('SSBU_MAC_ROLLBACK') != '0') and (not rb_moved or ini_get(gini, 'rollback') not in ('off', '0', 'no', 'false')):   # (fork: on unless graphics.ini says off; Windows and Linux)
        # F1 > Experimental > Rollback netcode: the normal exe and game DLL with SSBU_RB_NET (since R4 the ring saves the fight on
        # the normal build: runtime/rb_learned.c); the old pair ssbu_native_rb.exe + ssbu_game_r1.dll of an older install is not used
        rollback = True
        print('Rollback netcode on (the normal build; no second compile needed)')
        if a.mac:
            print('macOS rollback is new (2026-11-27): tested in the offline simulation only; fallback: SSBU_MAC_ROLLBACK=0 or Rollback off in F1.')
        if a.linux:
            print('Linux rollback is experimental: the two-instance stress test is still pending and a long match can still fail; fallback: SSBU_RB_NET_NOROLLBACK=1 or Rollback off in F1.')
    elif a.play and not old_rb_exe and not a.mac and rb_moved:
        # (2026-11-28) off is for this start only (ini_rollback_back_on): F1 shows this run's real state (SSBU_RB_NET, menu.cpp),
        # not the file's, so it never says "on" while this run plays without rollback
        back = ini_rollback_back_on(gini)
        print('Rollback netcode OFF for this start only (graphics.ini rollback = off)%s' %
              ('; the file says on again, so the next start has rollback' if back else ' - graphics.ini could not be set back to on'))
    exe = os.path.join(work, a.exe)
    native = os.path.join(work, main_exe)
    if not os.path.exists(exe):
        if a.linux and not os.path.exists(native):
            print('Linux runtime is missing. See logs/linux_runtime_update.log or finish scripts/setup.py --target linux.')
            return 1
        shutil.copy2(native, exe)
    elif exe != native and os.path.exists(native) and os.path.getmtime(exe) < os.path.getmtime(native):
        # a copy made before the last link runs the old runtime; an exe linked on purpose with other sources
        # (RECOMP_EXE) is older too, so it is only replaced when asked
        if a.refresh:
            shutil.copy2(native, exe)
            print('%s was older than %s: copied again' % (a.exe, main_exe))
        else:
            print('note: %s is older than %s and may run an older runtime (--refresh copies it again)' % (a.exe, main_exe))
    # the window's icon and the loading animation's pictures (display.c / loading_anim.c read them beside the exe): newer
    # ones after an update are copied at once (the build copies them only at link)
    for name in ('opensmash.ico', 'loading_kong.png', 'loading_kong_back.png', 'loading_arm.png'):
        logo = os.path.join(REPO, 'media', name)
        if os.path.isfile(logo) and not (a.linux or a.mac):
            dst = os.path.join(work, name)
            try:
                if not os.path.isfile(dst) or open(dst, 'rb').read() != open(logo, 'rb').read():
                    shutil.copy2(logo, dst)
            except OSError:
                pass
    env = {k: v for k, v in os.environ.items() if not k.startswith(('RECOMP_', 'SSBU_'))}
    romfs = state['dump']['romfs']
    if not os.path.isdir(romfs) and os.path.isdir(os.path.join(a.build, 'dump', 'romfs')):
        romfs = os.path.join(a.build, 'dump', 'romfs')       # the folder was moved: state.json still names the old place
    env['SSBU_ROMFS'] = romfs
    env['SSBU_USERDATA'] = os.path.abspath(a.userdata)
    if not (a.linux or a.mac) and not any(os.path.isfile(os.path.join(work, n)) for n in ('libopus-0.dll', 'opus.dll')):
        # libopus decodes the game's music and most sounds (testers' log 2026-10-20: "libopus NOT FOUND", no sound): the
        # copy install.py fetched into deps\opus is used when the one beside the exe is missing
        dep = os.path.join(REPO, 'deps', 'opus', 'libopus-0.dll')
        if not os.path.isfile(dep):
            # (2026-11-04) downloaded again here (SHA-256 checked, fetch_media.py): a friend's install had not got it and
            # he played without music for days; the installer was the only place that fetched it
            print('libopus-0.dll (the music) is missing: downloading it again ...')
            try:
                import fetch_media
                fetch_media.fetch_opus(os.path.join(REPO, 'deps'))
            except Exception as e:
                print('libopus: the download failed (%s)' % e)
        if os.path.isfile(dep):
            env['SSBU_OPUS_DLL'] = dep
        else:
            print('WARNING: libopus-0.dll is missing (beside the game and in deps\\opus): the music and most sounds will be silent.\n'
                  'Double-click "Install SSBU.bat" and press Resume: it downloads it again (an antivirus may have removed it).')
    for sub, var in (('fonts', 'SSBU_FONTS'), ('zoneinfo', 'SSBU_TZDIR')):
        p = os.path.join(a.build, 'sysdata', sub)
        if os.path.isdir(p):
            env[var] = p
    if a.seq:
        with open(a.seq) as f:
            env['SSBU_SEQ'] = ' '.join(l.strip() for l in f if l.strip() and not l.startswith('#'))
    if a.seed:
        env['SSBU_FIXED_SEED'] = a.seed
    if rollback and 'SSBU_RB_NET' not in env:
        env['SSBU_RB_NET'] = 'net'                    # rollback over the online connection (net_relay); needs online play on
    if a.play and rollback:                           # (fork) the group's settings and lobby, see PLAY_DEFAULTS
        full_rerun = ini_get(gini, 'rerun_lite') in ('off', '0', 'no', 'false')
        for k, v in PLAY_DEFAULTS.items():
            if full_rerun and k == 'SSBU_LS_DECAY':
                continue
            env.setdefault(k, ('5' if k == 'SSBU_RB_NET_RECAP' else '0') if full_rerun and k in ('SSBU_RB_SIM_SKIP', 'SSBU_RB_SIM_LITE', 'SSBU_RB_NET_LASTLITE', 'SSBU_RB_NET_RECAP') else v)
        if ini_get(gini, 'group_lobby') not in ('off', '0', 'no', 'false'):   # (graphics.ini group_lobby = off: F1 > Online's mode instead)
            env.setdefault('SSBU_ONLINE', PLAY_LOBBY)
        print('Online: %s (play in Local Wireless rooms: 1-on-1 rooms use rollback), rollback on, input delay %s' % (
            'same network (Radmin): the first game started is the lobby' if env.get('SSBU_ONLINE') == 'lan' else 'lobby %s' % env.get('SSBU_ONLINE', 'from graphics.ini'),
            env.get('SSBU_RB_NET_DELAY') or 'automatic (from the ping)'))
    if a.mac and not (env.get('VK_DRIVER_FILES') or env.get('VK_ICD_FILENAMES')):
        # MoltenVK (the Vulkan driver on Metal) named for Homebrew's Vulkan loader, as play_mac.sh does: run.py started by hand
        icd = next((p for p in ('/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json', '/opt/homebrew/share/vulkan/icd.d/MoltenVK_icd.json',
                                '/usr/local/etc/vulkan/icd.d/MoltenVK_icd.json', '/usr/local/share/vulkan/icd.d/MoltenVK_icd.json')
                    if os.path.isfile(p)), None)
        if icd:
            env['VK_DRIVER_FILES'] = icd
    if a.play and a.linux and os.path.exists(os.path.join(REPO, '.git')):
        # (2026-11-08, owner: "pon ese dropdown en linux tambien") F1 > About > Version to follow on Linux: the branches of
        # GitHub (git ls-remote, here, so the game needs no web code) and the one this clone is on; a choice is written to
        # update_channel.txt and linux_update switches to it at the next ./play.sh
        env['SSBU_UPDATE_DIR'] = REPO
        try:
            env['SSBU_UPDATE_BRANCH'] = subprocess.run(['git', '-C', REPO, 'rev-parse', '--abbrev-ref', 'HEAD'], capture_output=True, text=True, timeout=20).stdout.strip() or 'main'
            out = subprocess.run(['git', '-C', REPO, 'ls-remote', '--heads', 'origin'], capture_output=True, text=True, timeout=20).stdout
            env['SSBU_BRANCHES'] = ' '.join(l.split('refs/heads/', 1)[1].strip() for l in out.splitlines() if 'refs/heads/' in l)
        except (OSError, subprocess.SubprocessError):
            pass
    if a.play and os.name == 'nt' and not (a.linux or a.mac) and a.exe == main_exe and update_watch_wanted(gini):
        flag = os.path.join(a.build, 'update_ready.txt')    # (fork) a newer version found while playing (update_watch)
        try:
            os.remove(flag)
        except OSError:
            pass
        env['SSBU_UPDATE_FLAG'] = flag
        env['SSBU_UPDATE_CMD'] = subprocess.list2cmdline([sys.executable, os.path.abspath(__file__)] + sys.argv[1:])
        env['SSBU_UPDATE_DIR'] = REPO                  # (where "Play SSBU.bat" runs it)
        try:                                          # (2026-11-02) F1 > About > Check for updates compares GitHub's newest with this
            import update
            env['SSBU_UPDATE_HAVE'] = git_head() if os.path.exists(os.path.join(REPO, '.git')) else (update.read_manifest() or {}).get('commit') or ''
            # (2026-11-03) the branch this copy follows (F1 > About asks GitHub for it; staging = test versions)
            env['SSBU_UPDATE_BRANCH'] = (subprocess.run(['git', '-C', REPO, 'rev-parse', '--abbrev-ref', 'HEAD'], capture_output=True, text=True).stdout.strip() or 'main') if os.path.exists(os.path.join(REPO, '.git')) else update.channel_branch()
            if not os.path.exists(os.path.join(REPO, '.git')) and exe_behind_release(work):
                # (2026-11-03) the code is the newest but the game program is not (its install failed): the game's check
                # and its banner say a new version is ready, and "Update and restart" installs the program
                env['SSBU_UPDATE_HAVE'] = 'program-old'
                with open(flag, 'w') as f:
                    f.write(exe_behind_release(work))
        except Exception:
            pass
        update_watch(flag)
    for kv in a.env:
        k, _, v = kv.partition('=')
        env[k] = v
    if a.linux and (rollback or env.get('SSBU_RB_NET') or env.get('SSBU_RB_SIM')):
        # (2026-11-03) the audio threads' host side is not part of the snapshot: a load rewinds their guest memory while the
        # device keeps its own state, which crashed after ~200 rollbacks (docs/ROLLBACK_LINUX_FINDINGS.md). Windows'
        # Play SSBU.bat sets SSBU_RB_AUDIO_OFF=1 too; here it is the default for every Linux rollback run. The game's
        # fight_sound (on by default) wins while it is on: turn it off in F1 / graphics.ini for the held-audio path.
        # --env ...=0 keeps the old behavior for a diagnosis (it can desync or crash).
        if 'SSBU_RB_AUDIO_OFF' not in env:
            env['SSBU_RB_AUDIO_OFF'] = '1'
            print('Rollback on Linux: audio threads are held only while graphics.ini fight_sound = off (SSBU_RB_AUDIO_OFF=1; the graphics option wins when on).')
            print('Sound in rollback fights is experimental: a desync leaves the match (player 1 walks off) instead of closing the game.')
        elif env.get('SSBU_RB_AUDIO_OFF', '')[:1] == '0':
            print('WARNING: rollback on Linux with SSBU_RB_AUDIO_OFF=0: the audio threads run in the fight (sound on is experimental; a desync leaves the match).')
    if a.linux and (rollback or env.get('SSBU_RB_NET') or env.get('SSBU_RB_SIM')) and not env.get('SSBU_NO_WRITEWATCH'):
        uffd_warn()
    if a.play and os.name == 'nt' and not (a.linux or a.mac) and env.get('SSBU_ONLINE', '') not in ('off', '0', 'no', 'false'):
        fw = ensure_firewall(os.path.abspath(exe), a.build, gini)
        if fw:
            env['SSBU_FIREWALL'] = fw                 # 'blocked' / 'missing': the game tells the player on screen
    os.makedirs(a.userdata, exist_ok=True)
    os.makedirs(os.path.join(a.build, 'cache'), exist_ok=True)
    # (2026-12-05) replays: the game writes each online fight's replay into <build>/replays/outbox; replay_agent uploads it
    # and answers the game's Replays screen (the list, a file) through small files there (plan/replays.md)
    rdir = env.get('SSBU_REPLAYS_DIR') or os.path.join(os.path.abspath(a.build), 'replays')
    env['SSBU_REPLAYS_DIR'] = rdir
    rurl = replay_url(gini, env)      # the runtime creates ..\cache\vk below it but not the folder itself (found 2026-10-13: with SSBU_VK_PREP=0 on a clean build nothing was saved)
    cmd = [exe, os.path.join(a.build, 'binaries', state.get('game_version', '13.0.4'), 'main.elf'), str(a.seconds)]
    t0 = time.time()
    # (2026-11-06) logs are shared from the players' copies: the Windows ZIP install (no .git: a developer's checkout keeps
    # its logs) and every Linux / macOS copy (installed with git, so .git says nothing there)
    share = a.play and bool(a.log) and (a.linux or a.mac or (os.name == 'nt' and not os.path.exists(os.path.join(REPO, '.git'))))
    import threading
    stop = threading.Event()
    if share:                                         # (what an earlier session left unsent)
        threading.Thread(target=share_logs_pending, args=(gini, a.build), daemon=True).start()
    out = open(a.log, 'wb') if a.log else None
    if share:                                         # (after each online match, while the game runs)
        threading.Thread(target=share_log_watch, args=(a.log, gini, a.build, stop), daemon=True).start()
    if a.play and rurl:
        threading.Thread(target=replay_agent, args=(rdir, rurl, stop), daemon=True).start()
    p = subprocess.run(cmd, cwd=work, env=env, stdout=out, stderr=subprocess.STDOUT if out else None)
    stop.set()
    print('game exited with code %d after %.0f s' % (p.returncode, time.time() - t0))
    if a.play and rurl:
        replay_upload_all(rdir, rurl, quiet=False)    # (a fight that ended just before the game closed)
    if out:
        out.close()
    if share:
        share_logs_pending(gini, a.build)
    return p.returncode


def replay_url(gini, env):
    """(2026-12-05) the group's replays: the lobby's web API (SSBU_REPLAYS_URL, a test's own lobby; the project's server: its
    https address). '' = no replays (another server, or online off)."""
    if env.get('SSBU_REPLAYS_URL'):
        return env['SSBU_REPLAYS_URL'].rstrip('/')
    if env.get('SSBU_ONLINE', '') in ('off', '0', 'no', 'false'):
        return ''
    # (2026-12-06, owner: "no me salen las replays") run.py --play sets SSBU_ONLINE=lan (PLAY_LOBBY), and the game then
    # plays on the group's lobby anyway: 'lan' was taken for "another server", so no replay agent ever ran (the server had
    # 0 replays). Only an explicit other host:port turns replays off now; 'lan', 'on', 'lobby' and nothing = the group's.
    host = (env.get('SSBU_ONLINE') or '').split(':')[0].strip().lower()
    if host in ('', 'lan', 'on', '1', 'yes', 'true', 'lobby', 'public'):
        host = '160.34.219.118'
    return 'https://160-34-219-118.sslip.io:8443' if host in ('160.34.219.118', '160-34-219-118.sslip.io') else ''


def replay_http(url, body=None, timeout=20):
    """(status, bytes); (0, b'') when the server could not be reached"""
    import urllib.error
    import urllib.request
    r = urllib.request.Request(url, data=body, method='POST' if body is not None else 'GET',
                               headers={'Content-Type': 'application/gzip'} if body is not None else {})
    try:
        with urllib.request.urlopen(r, timeout=timeout) as f:
            return f.status, f.read(8 * 1024 * 1024)
    except urllib.error.HTTPError as e:
        try:
            return e.code, e.read(4096)
        finally:
            e.close()
    except Exception:
        return 0, b''


def replay_put(path, data):
    tmp = path + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(data)
    os.replace(tmp, path)


def replay_upload_all(rdir, url, quiet=True, most=0):
    """(2026-12-05) every replay in <rdir>/outbox to the server: kept (or kept already from the other fighter) -> moved to
    <rdir>/<server id>.ssbr (this PC's copy); refused -> <rdir>/refused; no answer / not in the lobby yet -> tried later.
    Returns how many are still waiting."""
    import gzip
    out = os.path.join(rdir, 'outbox')
    try:
        names = sorted(n for n in os.listdir(out) if n.endswith('.ssbr'))
    except OSError:
        return 0
    left = 0
    for i, n in enumerate(names):
        if most and i >= most:                        # (2026-12-06) the agent sends one a pass; the rest count as waiting
            left += len(names) - i
            break
        p = os.path.join(out, n)
        try:
            with open(p, 'rb') as f:
                raw = f.read(8 * 1024 * 1024)
        except OSError:
            continue
        code, body = replay_http(url + '/api/replay', gzip.compress(raw, 6))
        if code == 200:
            try:
                rid = int(json.loads(body)['id'])
                os.replace(p, os.path.join(rdir, '%d.ssbr' % rid))
            except (ValueError, KeyError, OSError):
                left += 1
                continue
            if not quiet:
                print('Replay %s sent to the server (replay %d).' % (n, rid))
        elif code == 400:
            os.makedirs(os.path.join(rdir, 'refused'), exist_ok=True)
            try:
                os.replace(p, os.path.join(rdir, 'refused', n))
            except OSError:
                pass
            print('Replay %s not taken by the server: %s' % (n, body[:200].decode('utf-8', 'replace')))
        else:
            left += 1
    return left


def replay_agent(rdir, url, stop):
    """(2026-12-05) while the game runs: uploads its replays, and answers its Replays screen:
    want_list.txt ("<before id>\t<search>") -> list.tsv (the server's list) or list_err.txt;
    want_get.txt ("<id>") -> <id>.ssbr (from the server unless this PC has it) or get_err.txt."""
    import gzip
    os.makedirs(os.path.join(rdir, 'outbox'), exist_ok=True)
    next_up = 0.0
    while not stop.wait(0.3):
        now = time.time()
        try:
            wl = os.path.join(rdir, 'want_list.txt')
            if os.path.exists(wl):
                try:
                    with open(wl, encoding='utf-8', errors='replace') as f:
                        before, _, q = f.read().strip('\r\n').partition('\t')
                    os.remove(wl)
                except OSError:
                    before, q = '0', ''
                import urllib.parse
                # (2026-12-07) "<before>\t<search>\t<filters>": the Replays screen's filters, key=value pairs joined by
                # \x1f (vs fighter ofighter stage days result), passed on as the lobby's query (unknown keys dropped)
                q, _, flt = q.partition('\t')
                extra = ''
                for kv in flt.split('\x1f'):
                    k, _, v = kv.partition('=')
                    if k in ('vs', 'fighter', 'ofighter', 'stage', 'days', 'result') and v.strip():
                        extra += '&%s=%s' % (k, urllib.parse.quote(v.strip()[:64]))
                code, body = replay_http('%s/api/replays?n=50&before=%d&q=%s%s' % (url, int(before) if before.strip().isdigit() else 0,
                                                                                    urllib.parse.quote(q.strip()[:64]), extra))
                if code == 200:
                    replay_put(os.path.join(rdir, 'list.tsv'), body)
                else:
                    replay_put(os.path.join(rdir, 'list_err.txt'), (b'the server did not answer' if not code else b'the server answered %d' % code))
            wg = os.path.join(rdir, 'want_get.txt')
            if os.path.exists(wg):
                try:
                    with open(wg, encoding='utf-8', errors='replace') as f:
                        rid = f.read().strip()
                    os.remove(wg)
                except OSError:
                    rid = ''
                if rid.isdigit() and not os.path.exists(os.path.join(rdir, rid + '.ssbr')):
                    code, body = replay_http('%s/api/replay/%s.ssbr' % (url, rid), timeout=30)
                    try:
                        replay_put(os.path.join(rdir, rid + '.ssbr'), gzip.decompress(body)) if code == 200 else \
                            replay_put(os.path.join(rdir, 'get_err.txt'), b'the server did not answer' if not code else b'the server answered %d' % code)
                    except (OSError, EOFError, ValueError):
                        replay_put(os.path.join(rdir, 'get_err.txt'), b'the file came damaged')
            for nm_ in [x for x in os.listdir(rdir) if x.startswith('suspect_') and x.endswith('.txt')][:4]:
                # (2026-12-06) the game played replay <id> and it did not play as the fight did: the server marks it
                # POSSIBLY CORRUPTED for everyone (kept for later when the server does not answer)
                rid_ = nm_[len('suspect_'):-len('.txt')]
                code_, _ = replay_http('%s/api/replay/%s/suspect' % (url, rid_), b'') if rid_.isdigit() else (404, b'')
                if code_ in (200, 404, 400):
                    try:
                        os.remove(os.path.join(rdir, nm_))
                    except OSError:
                        pass
                    if code_ == 200:
                        print('Replay %s marked possibly corrupted on the server.' % rid_)
            if now >= next_up:                        # (2026-12-06) after the screen's asks: one fight a pass, so a list waits 20 s at most
                out_ = os.path.join(rdir, 'outbox')
                n0 = len([x for x in os.listdir(out_) if x.endswith('.ssbr')]) if os.path.isdir(out_) else 0
                left_ = replay_upload_all(rdir, url, most=1)
                # one went (fewer waiting): the next one at once; none could go: again in 30 s; nothing waiting: look in 5 s
                next_up = now + (0 if left_ and left_ < n0 else 30 if left_ else 5)
        except Exception as e:                        # (never ends the launcher)
            print('replays: %s' % e)


def share_logs_pending(gini, build, only=None):
    """(2026-11-03) Every game log not sent yet, or that GREW after it was sent: F1 > restart (or an update) opens a new game
    that keeps writing to the same log after this launcher sent it and closed (a friend's whole Battle Arena session was
    never sent). build/config/shared_logs.json keeps how much of each log was sent. Run when the game closes, at the start
    (in the background) for what an earlier session left, and (2026-11-06) after each online match while the game runs
    (only = that log): only the part not sent yet goes, and the server adds it to the same file (one file per session)."""
    if ini_get(gini, 'share_logs') in ('off', '0', 'no', 'false'):
        return
    with _SHARE_LOCK:
        logs, rec_path = os.path.join(build, 'logs'), os.path.join(build, 'config', 'shared_logs.json')
        try:
            rec = json.load(open(rec_path, encoding='utf-8'))
        except (OSError, ValueError):
            rec = {}
        try:
            names = sorted(n for n in os.listdir(logs) if n.startswith('game_') and n.endswith('.log'))[-10:]
        except OSError:
            return
        for n in names:
            if only and n != os.path.basename(only):
                continue
            try:
                size = os.path.getsize(os.path.join(logs, n))
            except OSError:
                continue
            sent = rec.get(n, 0)
            if size < 2000 or sent >= size:
                continue
            got = share_log(os.path.join(logs, n), gini, build, sent if sent < size else 0, quiet=bool(only))
            if got:
                rec[n] = got
        rec = {k: v for k, v in rec.items() if k in names}
        try:
            with open(rec_path, 'w', encoding='utf-8') as f:
                json.dump(rec, f)
        except OSError:
            pass


_SHARE_LOCK = __import__('threading').Lock()


def share_log_watch(path, gini, build, stop):
    """(2026-11-06) While the game runs: when its log tells that an online match ended, the new part of the log is sent
    (so a friend's log is there right after the match, without closing the game). Checked every 15 s."""
    seen = 0
    while not stop.wait(15):
        try:
            size = os.path.getsize(path)
            if size <= seen:
                continue
            with open(path, 'rb') as f:
                f.seek(seen)
                new = f.read(size - seen)
        except OSError:
            continue
        cut = new.rfind(b'\n') + 1
        if not cut:
            continue
        hit = re.search(rb'RB NET: match \d+ over: ring emptied|\[online\] ladder: result of match', new[:cut])
        seen += cut
        if hit:
            share_logs_pending(gini, build, only=path)


def share_log(path, gini, build, offset=0, quiet=False):
    """(2026-11-03) The game's log of this session to the group's server (the arena server, our nex_server.py POST /ssbu-logs),
    so whoever looks after the group can see what went wrong without asking for it. graphics.ini share_logs = off: never.
    Compressed (a 10 MB log is ~1 MB); 30 s at most; any failure is only a line here. (2026-11-06) From `offset` on (what
    was sent before is on the server already); the server answers 409 when it does not have the part before: then the whole
    log goes again. Returns how much of the log the server has now (0: nothing sent)."""
    if ini_get(gini, 'share_logs') in ('off', '0', 'no', 'false'):
        return 0
    import gzip
    import secrets
    import urllib.error
    import urllib.request
    try:
        size = os.path.getsize(path)
        if size < 2000:
            return 0
        with open(path, 'rb') as f:
            data = f.read()
        data = data[:data.rfind(b'\n') + 1] or data         # (a line the game is still writing waits for the next piece)
        name, version = 'Player', ''
        m = re.search(rb'^version: (\S+)', data[:400], re.M)
        if m:
            version = m.group(1).decode('ascii', 'replace')
        m = re.search(rb'\[online\] on: .*?, name (.+?), (?:direct|online)', data[:200000])
        if m:
            name = m.group(1).decode('utf-8', 'replace')
        idf = os.path.join(build, 'config', 'share_id.txt')     # (an anonymous id of this copy: two friends of the same name)
        try:
            sid = open(idf).read().strip()
        except OSError:
            sid = secrets.token_hex(4)
            try:
                with open(idf, 'w') as f:
                    f.write(sid)
            except OSError:
                pass
        server = ini_get(gini, 'online_menu_server') or '160.34.219.118'
        sess = os.path.splitext(os.path.basename(path))[0]
        for start in ((offset, 0) if offset else (0,)):
            if start >= len(data):
                return len(data)
            body = gzip.compress(data[start:], 6)
            if not quiet:
                print('Sending the game log %s (%.1f MB) to the group\'s server so problems can be looked at '
                      '(graphics.ini share_logs = off turns this off)...' % (os.path.basename(path), len(body) / 1e6), flush=True)
            hdrs = {'Content-Type': 'application/gzip', 'X-SSBU-Key': 'ssbu-logs-1', 'X-SSBU-Name': name.encode('ascii', 'replace').decode(),
                    'X-SSBU-Version': version, 'X-SSBU-Id': sid, 'X-SSBU-Session': sess, 'X-SSBU-Offset': str(start),
                    'X-SSBU-End': str(len(data))}
            # (2026-12-05, security) the project's server: over https (its proxy on 8443); others, or https failing: plain
            urls = (['https://%s.sslip.io:8443/ssbu-logs' % server.replace('.', '-')] if server == '160.34.219.118' else []) \
                + ['http://%s:443/ssbu-logs' % server]
            try:
                for i, url in enumerate(urls):
                    try:
                        r = urllib.request.urlopen(urllib.request.Request(url, data=body, method='POST', headers=hdrs), timeout=30)
                        break
                    except urllib.error.HTTPError:
                        raise
                    except Exception:
                        if i == len(urls) - 1:
                            raise
                with r:
                    if not quiet:
                        print('Log sent.' if r.status == 200 else 'The log was not taken (%d).' % r.status)
                    return len(data) if r.status == 200 else 0
            except urllib.error.HTTPError as e:
                if e.code != 409:
                    raise
    except Exception as e:                            # (no internet, the server down: nothing else happens)
        if not quiet:
            print('The log could not be sent (%s).' % e)
    return 0


if __name__ == '__main__':
    sys.exit(main())
