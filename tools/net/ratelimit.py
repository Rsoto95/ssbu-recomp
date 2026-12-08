"""(2026-12-05, security) small helpers shared by the servers (ssbu_lobby.py, nex_server.py): a per-key token bucket
and a per-key counter of things in use (connections), both with a cap on how many keys they remember, so a flood of
new addresses never grows them without end. Standard library only; thread-safe."""
import threading
import time
from collections import OrderedDict


class Bucket:
    """rate tokens a second, at most burst saved, per key (an IP). allow(key, cost) takes cost tokens when it can.
    At most max_keys keys are kept: the least recently used goes first (it starts full again when it comes back)."""

    def __init__(self, rate, burst, max_keys=20000, now=time.monotonic):
        self.rate, self.burst, self.max_keys, self.now = float(rate), float(burst), max_keys, now
        self.keys = OrderedDict()
        self.lock = threading.Lock()

    def allow(self, key, cost=1.0):
        t = self.now()
        with self.lock:
            tokens, last = self.keys.pop(key, (self.burst, t))
            tokens = min(self.burst, tokens + (t - last) * self.rate)
            ok = tokens >= cost
            if ok:
                tokens -= cost
            self.keys[key] = (tokens, t)
            while len(self.keys) > self.max_keys:
                self.keys.popitem(last=False)
            return ok


class InUse:
    """how many of something (open connections) each key has; take() refuses past per_key, or past total for all"""

    def __init__(self, per_key, total):
        self.per_key, self.total = per_key, total
        self.n, self.all = {}, 0
        self.lock = threading.Lock()

    def take(self, key):
        with self.lock:
            if self.all >= self.total or self.n.get(key, 0) >= self.per_key:
                return False
            self.n[key] = self.n.get(key, 0) + 1
            self.all += 1
            return True

    def give(self, key):
        with self.lock:
            k = self.n.get(key, 0) - 1
            if k > 0:
                self.n[key] = k
            else:
                self.n.pop(key, None)
            self.all = max(0, self.all - 1)


def capped_add(s, item, most=5000):
    """add to a set used to log a thing once; past most items it starts again (a flood never grows it without end).
    True when the item is new (so it should be logged)."""
    if item in s:
        return False
    if len(s) >= most:
        s.clear()
    s.add(item)
    return True


CONTROL = dict.fromkeys(list(range(0, 32)) + [127] + list(range(0x80, 0xa0)) + [0x2028, 0x2029, 0x200e, 0x200f, 0x202a,
                                                                              0x202b, 0x202c, 0x202d, 0x202e, 0x2066,
                                                                              0x2067, 0x2068, 0x2069])


def no_control(s):
    """a name or text from the network without control characters (no forged log lines, no reversed text)"""
    return s.translate(CONTROL)
