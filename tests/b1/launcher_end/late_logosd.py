"""A logosd that answers the window late, for launcher_own_rules_apps.py. It stands in front of the socket of a logosd that
starts, and lets through at once what logosctl and the launcher ask. What the window asks waits until the file <go> is there.
Then logosd has its socket back, and this ends.

    python3 -I late_logosd.py <logosctl.sock> <log> <go>"""

import contextlib
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

PATH, LOG, GO = sys.argv[1:4]
REAL = PATH + ".real"
END = time.monotonic() + 180


def asks(connection):
    """The program at the other end."""
    if sys.platform == "darwin":
        pid = connection.getsockopt(0, 2)   # SOL_LOCAL, LOCAL_PEERPID
        said = subprocess.run(["ps", "-o", "command=", "-p", str(pid)], capture_output=True, text=True).stdout.split(" ")[0]
    else:
        pid = struct.unpack("3i", connection.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))[0]
        with open(f"/proc/{pid}/cmdline") as f:
            said = f.read().split("\0")[0]
    return os.path.basename(said.strip())


def exactly(connection, n):
    out = b""
    while len(out) < n:
        more = connection.recv(n - len(out))
        if not more:
            raise EOFError
        out += more
    return out


def words(question):
    """What of a question can be read: its command, the method and the names in it."""
    return b" ".join(re.findall(rb"[ -~]{4,}", question)).decode()


def logosd():
    s = socket.socket(socket.AF_UNIX)
    s.connect(REAL if os.path.exists(REAL) else PATH)
    return s


def pour(source, to):
    with contextlib.suppress(OSError):
        while some := source.recv(65536):
            to.sendall(some)
        to.shutdown(socket.SHUT_WR)


def carry(connection, log):
    with connection:
        try:
            who = asks(connection)
            head = exactly(connection, 4)
            question = head + exactly(connection, int.from_bytes(head, "big"))
            held = not any(name in who for name in ("logosctl", "LogosBasecamp"))
            print(time.strftime("%H:%M:%S"), "held:" if held else "let through:", who, "asks", words(question), file=log, flush=True)
            if held:
                while not os.path.exists(GO) and time.monotonic() < END:
                    time.sleep(0.02)
            with logosd() as real:
                real.sendall(question)
                threading.Thread(target=pour, args=(connection, real), daemon=True).start()
                pour(real, connection)
        except (OSError, EOFError):
            pass   # who asked has gone


def main():
    while True:   # until logosd listens
        try:
            logosd().close()
            break
        except OSError:
            if time.monotonic() > END:
                return
            time.sleep(0.002)
    os.rename(PATH, REAL)
    listener = socket.socket(socket.AF_UNIX)
    listener.bind(PATH)
    os.chmod(PATH, 0o600)
    listener.listen(16)
    listener.settimeout(0.05)
    carried = []
    with open(LOG, "a") as log:
        while not os.path.exists(GO) and time.monotonic() < END:
            try:
                connection, _ = listener.accept()
            except TimeoutError:
                continue
            connection.setblocking(True)
            carried.append(threading.Thread(target=carry, args=(connection, log)))
            carried[-1].start()
        os.rename(REAL, PATH)
        listener.close()
        for thread in carried:
            thread.join()


main()
