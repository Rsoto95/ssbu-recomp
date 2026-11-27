---
name: ssbu-mac-port-rules
description: Mandatory rules for ANY code change in ssbu-recomp made for the macOS port (build fixes, runtime, display, online, rollback, scripts). Load before editing ssbu-recomp files on the Mac. Changes for macOS must never change the Windows or Linux builds in any way.
---

# ssbu-recomp: macOS changes never touch Windows or Linux

The user's rule (2026-11-27, in their words: "todos estos cambios no tienen que afectar en absolutamente nada a windows ... y tampoco a linux"):
**every change made for the Mac must leave the Windows and Linux builds byte-for-byte the same code after the preprocessor.**
Windows and Linux are what the friends play on; breaking them breaks everyone's game.

## How to make a Mac change
- Put new code inside `#ifdef __APPLE__` ... `#endif` (add `&& defined(__aarch64__)` when it is about Apple Silicon / arm64,
  e.g. machine-code decoding). Never use broad guards like `#ifndef _WIN32` or `#if !defined(__x86_64__)` for a Mac fix:
  those also catch Linux (or another arch).
- When an existing guard must exclude the Mac, narrow it: `#ifndef _WIN32` -> `#if !defined(_WIN32) && !defined(__APPLE__)`.
  Check the Linux and Windows sides still see exactly the same lines.
- When a call must differ only on the Mac, wrap it in a helper that is a plain `#define` alias of the original elsewhere
  (example: boot.c `wait_game_thread` = `WaitForSingleObject` on Windows/Linux).
- Stubs for macOS go in files only the macOS build compiles (`runtime/net_off.c`) or in the existing `#ifdef __APPLE__`
  block (e.g. `runtime/rollback/model/game_state.c`).
- `tools/lifter/build.py`: change only the macOS (`TARGET_MACOS` / the `else` of `if TARGET_LINUX:`) branch.
- Scripts: only `scripts/macos/*`, `play_mac.sh`, or the `--mac` paths of shared scripts.

## Before saying a change is done
1. `git diff` and read every hunk: is each changed line reachable ONLY when `__APPLE__` is defined (or only in a macOS-only
   file / build branch)? If a hunk changes shared code, rewrite it.
2. Say to the user, per file, why Windows and Linux are unaffected.
3. If a change truly cannot be Mac-only, STOP and ask the user before making it.

Related: BUILDING_MAC.md (the Mac build guide).

## Current state of the Mac port
Read `plan/MAC_FIRST_RUN_HANDOFF.md` before any Mac work: every fix made on the first Mac run, how to build and test on the
Mac, and how the "zoom" bug (frames stretched 4x) was found and fixed.
