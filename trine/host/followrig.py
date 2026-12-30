"""follow_check.py's parts: a CuttleDB server, the host that follows it, and a host on a file to compare with."""
import atexit
import ctypes
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

from ports import WSL

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.join(HERE, "..", "build")
EXE = ".exe" if os.name == "nt" else ""
CDB = os.environ.get("CUTTLEDB_SERVER_BIN") or os.path.join(HERE, "..", "..", "..", "CuttleDB", "trine", "build",
                                                             "cuttledb-server" + EXE)
HOST = os.environ.get("CS_HOST") or os.path.join(BUILD, "cuttlesearch-host-nodb" + EXE)


running = []
again = [0, 0]                  # empty replies under WSL, asked again: of a host on a file, of one that follows


@atexit.register
def stop_all():                 # a check that ends early leaves no process behind
    for p in running:
        if p.poll() is None:
            p.kill()


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def esc(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r").replace("\x1f", "\\s")


def value(v):
    if v is None or isinstance(v, str):
        return "n" if v is None else "s" + esc(v)
    return "%s%r" % ("i" if isinstance(v, int) else "f", v)


class Db:
    """A CuttleDB server of the check's own, and one connection to it."""

    def __init__(self, port=None, args=()):
        self.port, self.args = port or free_port(), list(args)
        self.p = subprocess.Popen([CDB, "--port", str(self.port)] + self.args, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL)
        running.append(self.p)
        self.s = None

    def line(self, text):
        for i in range(100):
            if self.s:
                break
            try:
                self.s = socket.create_connection(("127.0.0.1", self.port))
                self.s.settimeout(30)
                if "--auth" in self.args:
                    self.line("AUTH " + self.args[self.args.index("--auth") + 1])
            except OSError:
                time.sleep(0.05)
        b = b""
        while not b.endswith(b"\n"):
            try:
                if not b:
                    self.s.sendall(text.encode("utf-8") + b"\n")
                d = self.s.recv(1 << 20)
            except ConnectionError:
                d = b""
            if not d:
                self.s = None
                return self.line(text)          # closed for being idle
            b += d
        if not b.startswith(b"+OK"):
            raise RuntimeError("%s -> %s" % (text[:90], b[:200]))
        return b

    def q(self, sql, *values, db=0):
        return self.line("\x1f".join(["SQL %d %s" % (db, esc(sql))] + [value(v) for v in values]))

    def kill(self):
        self.p.kill()
        self.p.wait()
        if self.s:
            self.s.close()
            self.s = None


class Host:
    """cuttlesearch-host with --http on a free port. .err collects what it writes to its error output."""

    def __init__(self, source, *args, env=None):
        self.err, self.source = [], source
        t = time.perf_counter()
        self.p = subprocess.Popen([HOST, source, "--http", "0"] + list(args), stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, env=dict(os.environ, **(env or {})))
        running.append(self.p)
        threading.Thread(target=lambda: self.err.extend(self.p.stderr), daemon=True).start()
        ready, listening = self.p.stdout.readline().split(), self.p.stdout.readline().split()
        self.took = time.perf_counter() - t
        self.port = int(listening[2]) if listening else 0
        self.rows = int(ready[1]) if ready else -1

    def get(self, path):
        for i in range(5):
            b = self.get_once(path)
            if b or not WSL:
                break
            again[self.source.startswith("cuttledb:")] += 1     # WSL 1's select slept over bytes that were there
        return b

    def get_once(self, path):
        for i in range(140):
            try:
                s = socket.create_connection(("127.0.0.1", self.port))
                break
            except OSError as e:        # Windows keeps a closed connection's port for two minutes, and has 16,384
                if getattr(e, "winerror", 0) != 10055 or i == 139:
                    raise
                if not i:
                    print("    waiting: Windows has no port left for one more connection", flush=True)
                time.sleep(1)
        s.settimeout(20)
        s.sendall(("GET %s HTTP/1.1\r\n\r\n" % path).encode())
        b = b""
        while True:
            d = s.recv(65536)
            if not d:
                break
            b += d
        s.close()
        return b.partition(b"\r\n\r\n")[2]

    def ids(self, word, more=""):
        return [int(x) for x in re.findall(rb'"id":(\d+),"score"', self.get("/search?k=100&q=" + word + more))]

    def state(self, name="default"):
        m = re.search(rb'"follows":\{[^}]*"%s":"(\w+)"' % name.encode(), self.get("/health"))
        return m.group(1).decode() if m else None

    def until(self, what, seconds):
        """The seconds until what() is true, or None when it never was."""
        t = time.perf_counter()
        while True:
            if what():
                return time.perf_counter() - t
            if time.perf_counter() - t > seconds:
                return None
            time.sleep(0.002)

    def kill(self):
        self.p.kill()
        self.p.wait()


def rows_file(path, rows):
    """rows: id -> (title, section, body, tags), the file make_rows.py would write."""
    with open(path, "wb") as f:
        for i in sorted(rows):
            f.write(struct.pack("<q", i))
            for c in rows[i]:
                c = (c or "").encode("utf-8")
                f.write(struct.pack("<I", len(c)) + c)


def used(pid):
    """(seconds of processor time, bytes of private memory) of a process."""
    if os.name != "nt":
        f = open("/proc/%d/stat" % pid).read().rpartition(")")[2].split()
        m = re.search(r"RssAnon:\s+(\d+)", open("/proc/%d/status" % pid).read())
        mem = int(m.group(1)) * 1024 if m else int(f[21]) * os.sysconf("SC_PAGE_SIZE")
        return (int(f[11]) + int(f[12])) / os.sysconf("SC_CLK_TCK"), mem
    k, a = ctypes.WinDLL("kernel32"), ctypes.WinDLL("psapi")
    k.OpenProcess.restype = ctypes.c_void_p
    h = ctypes.c_void_p(k.OpenProcess(0x1010, False, pid))
    t = [ctypes.c_uint64() for _ in range(4)]
    k.GetProcessTimes(h, *[ctypes.byref(x) for x in t])
    c = (ctypes.c_size_t * 10)()                # PROCESS_MEMORY_COUNTERS_EX: cb and a count in the first, private last
    a.GetProcessMemoryInfo(h, ctypes.byref(c), ctypes.sizeof(c))
    k.CloseHandle(h)
    return (t[2].value + t[3].value) / 1e7, c[9]


if __name__ == "__main__":
    sys.exit("follow_check.py uses this")
