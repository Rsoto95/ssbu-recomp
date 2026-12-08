"""Resident memory per allocation of ssbu_native.exe (Windows only, read-only), for the low-RAM work (2026-12-07).

Waits for ssbu_native.exe, then every INTERVAL seconds walks its address space from outside (VirtualQueryEx) and, for
every allocation (AllocationBase), sums the committed private bytes and the bytes really in RAM (QueryWorkingSetEx:
pages valid in the working set; shared pages counted too). Writes the totals and the 25 allocations with most RAM to
the output file at every walk, and a final table of each allocation's peak.
Usage: python scripts/memresident.py <output.txt> [interval seconds, default 20] [exe name, default ssbu_native.exe]
"""
import ctypes
import ctypes.wintypes as wt
import subprocess
import sys
import time

OUT = sys.argv[1]
INTERVAL = float(sys.argv[2]) if len(sys.argv) > 2 else 20.0
EXE = sys.argv[3] if len(sys.argv) > 3 else 'ssbu_native.exe'
MB = 1 << 20
PAGE = 4096
CHUNK = 65536                      # pages per QueryWorkingSetEx call

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi', use_last_error=True)


class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_uint64), ('AllocationBase', ctypes.c_uint64), ('AllocationProtect', wt.DWORD),
                ('PartitionId', wt.WORD), ('RegionSize', ctypes.c_uint64), ('State', wt.DWORD), ('Protect', wt.DWORD),
                ('Type', wt.DWORD)]


class WSX(ctypes.Structure):
    _fields_ = [('VirtualAddress', ctypes.c_uint64), ('Attributes', ctypes.c_uint64)]


k32.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(MBI), ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t
k32.OpenProcess.restype = wt.HANDLE
psapi.QueryWorkingSetEx.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD]
psapi.QueryWorkingSetEx.restype = wt.BOOL
psapi.GetMappedFileNameW.argtypes = [wt.HANDLE, ctypes.c_uint64, wt.LPWSTR, wt.DWORD]
MEM_COMMIT, MEM_PRIVATE, MEM_IMAGE, MEM_MAPPED = 0x1000, 0x20000, 0x1000000, 0x40000
PROT = {0x01: 'noaccess', 0x02: 'r', 0x04: 'rw', 0x08: 'wc', 0x10: 'x', 0x20: 'rx', 0x40: 'rwx', 0x80: 'wcx'}
TYPE = {MEM_PRIVATE: 'private', MEM_IMAGE: 'image', MEM_MAPPED: 'mapped'}


def pids():
    out = subprocess.run(['tasklist', '/FI', 'IMAGENAME eq ' + EXE, '/FO', 'CSV', '/NH'],
                         capture_output=True, text=True).stdout
    got = []
    for line in out.splitlines():
        p = line.split('","')
        if len(p) > 1 and p[0].strip('"').lower() == EXE.lower():
            got.append(int(p[1]))
    return got


OLD = set(pids())                  # (a game already open, e.g. the owner's own: not the one measured)


def find_pid(want=None):
    for p in pids():
        if p == want or (want is None and p not in OLD):
            return p
    return None


def resident(h, base, size):
    n = size // PAGE
    got = 0
    for start in range(0, n, CHUNK):
        k = min(CHUNK, n - start)
        arr = (WSX * k)()
        for i in range(k):
            arr[i].VirtualAddress = base + (start + i) * PAGE
        if psapi.QueryWorkingSetEx(h, arr, ctypes.sizeof(arr)):
            got += sum(1 for i in range(k) if arr[i].Attributes & 1)
    return got * PAGE


def walk(h):
    a, m, per = 0, MBI(), {}
    while k32.VirtualQueryEx(h, a, ctypes.byref(m), ctypes.sizeof(m)):
        if m.State == MEM_COMMIT and m.Protect not in (0x01,) and not (m.Protect & 0x100):
            e = per.setdefault(m.AllocationBase, {'commit': 0, 'res': 0, 'prot': {}, 'type': TYPE.get(m.Type, hex(m.Type))})
            if m.Type == MEM_PRIVATE:
                e['commit'] += m.RegionSize
            r = resident(h, m.BaseAddress, m.RegionSize)
            e['res'] += r
            pr = PROT.get(m.Protect & 0xff, hex(m.Protect))
            e['prot'][pr] = e['prot'].get(pr, 0) + r
        a = m.BaseAddress + m.RegionSize
        if a >= 1 << 47:
            break
    return per


def name_of(h, base):
    buf = ctypes.create_unicode_buffer(300)
    if psapi.GetMappedFileNameW(h, base, buf, 300):
        return buf.value.rsplit('\\', 1)[-1]
    return ''


def main():
    out = open(OUT, 'w', encoding='utf-8')
    pid = None
    while not pid:
        pid = find_pid()
        time.sleep(1)
    h = k32.OpenProcess(0x0400 | 0x0010, False, pid)        # QUERY_INFORMATION | VM_READ
    out.write('pid %d, a walk every %.0f s\n' % (pid, INTERVAL)); out.flush()
    t0, peak, names = time.time(), {}, {}
    while find_pid(pid) == pid:
        per = walk(h)
        tot_res = sum(e['res'] for e in per.values())
        tot_priv = sum(e['commit'] for e in per.values())
        priv_res = sum(e['res'] for e in per.values() if e['type'] == 'private')
        out.write('\n[%5.0f s] in RAM %d MB (private %d MB, image/mapped %d MB); committed private %d MB\n'
                  % (time.time() - t0, tot_res // MB, priv_res // MB, (tot_res - priv_res) // MB, tot_priv // MB))
        for b, e in sorted(per.items(), key=lambda x: -x[1]['res'])[:25]:
            if b not in names:
                names[b] = name_of(h, b) if e['type'] != 'private' else ''
            out.write('   %012x  RAM %6d MB  committed %6d MB  %-7s %s %s\n' % (
                b, e['res'] // MB, e['commit'] // MB, e['type'],
                ' '.join('%s:%d' % (k, v // MB) for k, v in sorted(e['prot'].items(), key=lambda x: -x[1]) if v >= MB), names[b]))
        for b, e in per.items():
            p = peak.setdefault(b, [0, 0, e['type']])
            p[0] = max(p[0], e['res']); p[1] = max(p[1], e['commit'])
        out.flush()
        time.sleep(INTERVAL)
    out.write('\nPEAK per allocation (RAM, committed), 30 largest:\n')
    for b, (r, c, t) in sorted(peak.items(), key=lambda x: -x[1][0])[:30]:
        out.write('   %012x  RAM %6d MB  committed %6d MB  %s %s\n' % (b, r // MB, c // MB, t, names.get(b, '')))
    out.close()


if __name__ == '__main__':
    main()
