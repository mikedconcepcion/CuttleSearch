"""ports.py: a connection to a check's own server, when this PC may be out of local ports.

Windows keeps the port of a closed connection for 120 seconds and has about 16,000 of them. WSL 1 uses the same ones,
and there a connect with a timeout says "refused" (111) when none is free, though the server is well (a
server of ten lines is refused the same). So: wait, say so once, and give up after 180 seconds; a server that is gone
fails the check then."""
import platform
import socket
import sys
import time

WSL = "microsoft" in platform.release().lower()
FULL = {98, 111} if WSL else {98}
said = []


def connect(port, timeout=15, tries=180):
    for i in range(tries):
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=timeout)
        except OSError as e:
            if (getattr(e, "winerror", None) != 10048 and e.errno not in FULL) or i == tries - 1:
                raise
            if not said:
                said.append(1)
                print("    (no local port free: waiting)", file=sys.stderr, flush=True)
            time.sleep(1.0)
