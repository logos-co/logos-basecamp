#!/usr/bin/env python3
"""download-check.py <logosctl> <session> <work folder> <program> [<argument>...]: the packed Basecamp downloads, and only from a server
that it may trust [G1486]. Exits 1 if a point fails.

<program> with its arguments starts Basecamp in <session>. It has run there before, and it does not run now. macos-app-check.py and
linux-floor-check.sh call this. Needs `openssl` on PATH, and the network for point 1.

  1. By the system's own list of trusted certificates, the file of a public server arrives: DOWNLOAD_FROM, or else GitHub's robots.txt.
     Where the module finds no list, this is the point that fails; a machine with Nix can hide that.
  2. A server on this machine, whose certificate nobody knows, is refused, and the reason is its certificate.
  3. Basecamp again, with SSL_CERT_FILE naming that certificate: the file of the same server arrives.

While it runs, `https_fetch_module` may reach servers on this machine, over plain http too. At its end that is taken back, and the next start
of Basecamp removes the rules by which the command line may call the module. Killed, it takes nothing back: so never a person's own session.
"""
import http.server
import json
import os
import pathlib
import ssl
import subprocess
import sys
import threading
import time

PUBLIC = os.environ.get("DOWNLOAD_FROM") or "https://github.com/robots.txt"
MODULE = ("https_fetch_module", "--instance", "https_fetch")
STARTS, STOPS = 180, 90   # seconds
FILE = os.urandom(70001)
LOOPBACK = "allow_insecure_loopback_for_tests"


class Check:
    def __init__(self, logosctl, session, work, program):
        self.logosctl, self.session, self.work, self.program = logosctl, session, work, program
        self.env = {name: value for name, value in os.environ.items() if name not in ("SSL_CERT_FILE", "SSL_CERT_DIR")}
        self.failed, self.opened, self.asked = False, False, []

    def say(self, good, what):
        print(("PASS " if good else "FAIL ") + "download " + what, flush=True)
        self.failed |= not good

    def ctl(self, *arguments, seconds=60, quiet=False):
        """The answer's `result`. What went wrong ends the check, but with `quiet`: then None."""
        try:
            done = subprocess.run([self.logosctl, "--session-dir", self.session, "--json", *arguments], stdin=subprocess.DEVNULL, env=self.env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=seconds)
            text, code = done.stdout.decode("utf-8", "replace").strip(), done.returncode
        except subprocess.TimeoutExpired:
            text, code = f"no answer after {seconds} s", -1
        try:
            answer = json.loads(text.splitlines()[-1])
            if code == 0 and answer["status"] == "ok":
                return answer["result"]
        except (ValueError, KeyError, IndexError, TypeError):
            pass
        if quiet:
            return None
        raise RuntimeError(f"logosctl {' '.join(arguments[:2])}: exit {code}: {text[-400:]}")

    # ── the server, and Basecamp ────────────────────────────────────────────

    def serve(self):
        """A server on this machine with a certificate of this run's own, and the certificate."""
        key, certificate, asked = self.work / "key.pem", self.work / "certificate.pem", self.asked
        made = subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=download-check", "-addext",
                               "subjectAltName=IP:127.0.0.1", "-keyout", key, "-out", certificate], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if made.returncode:
            raise RuntimeError("openssl: " + made.stdout.decode("utf-8", "replace")[-400:])

        class Answers(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(200)
                self.send_header("Content-Length", str(len(FILE)))
                self.end_headers()
                self.wfile.write(FILE)

            def log_message(self, *_):
                asked.append(self.path)

        class Server(http.server.ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, request, client_address):
                pass   # who does not trust the certificate hangs up

        server = Server(("127.0.0.1", 0), Answers)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(certificate, key)
        key.unlink()   # the work folder may be one that is uploaded
        server.socket = context.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        return f"https://127.0.0.1:{server.server_port}/", certificate

    def start(self, name, **more):
        with (self.work / f"{name}.txt").open("wb") as out:
            started = subprocess.Popen(self.program, stdin=subprocess.DEVNULL, stdout=out, stderr=out, env={**self.env, **more}, start_new_session=True)
        # The launcher ends when the window is there; an AppImage file's own process stays.
        until = time.time() + STARTS
        while self.ctl("module", "wait", *MODULE, "--state", "ready", quiet=True) is None:
            if started.poll() or time.time() > until:
                raise RuntimeError(f"Basecamp did not start; {self.work / name}.txt ends with "
                                   + (self.work / f"{name}.txt").read_text("utf-8", "replace")[-400:])
            time.sleep(1)
        # The command line may call no module of its own accord, and each start of Basecamp writes the rules anew.
        module = next(m for m in self.ctl("module", "list")["modules"] if m["instance"] == "https_fetch")
        for contract in (module["primary_contract"], *module["implements"]):
            self.ctl("policy", "add-rule", "--kind", "allow", "--subject-instance", "lcn_call", "--contract", contract["schema_root"],
                     "--action", "discover,establish-route,renew-route,call", "--provider-instance", "https_fetch")

    def fetched(self, address):
        """The size of the file there, and otherwise why it did not come."""
        name = self.work / "address"
        name.write_text(address)
        answer = self.ctl("call", MODULE[0], "stat_object", f"object=@{name}", seconds=120)
        return answer.get("size", answer.get("failure", {}).get("detail", str(answer)))

    # ── the points ──────────────────────────────────────────────────────────

    def run(self):
        self.opened = True
        self.ctl("daemon", "config", "module-config", "https_fetch", "--patch-json", json.dumps({LOOPBACK: True}))
        address, certificate = self.serve()

        self.start("the-systems-list")
        for wait in (5, 20, 0):   # a public server may be away for a moment
            size = self.fetched(PUBLIC)
            if isinstance(size, int) or "certificate" in size or not wait:
                break
            time.sleep(wait)
        self.say(isinstance(size, int) and size > 0, f"1. by the system's list, {PUBLIC}: {size}{' bytes' if isinstance(size, int) else ''}")
        why = self.fetched(address + "unknown")
        self.say(isinstance(why, str) and "certificate verification failed" in why and not self.asked, f"2. a server that nobody knows is refused: {why}")
        self.stop()

        self.start("a-list-of-ones-own", SSL_CERT_FILE=str(certificate))
        size = self.fetched(address + "named")
        self.say(size == len(FILE) and bool(self.asked), f"3. the same server, named by SSL_CERT_FILE: {size} of {len(FILE)} bytes")

    def stop(self, quiet=False):
        self.ctl("daemon", "stop", "--wait", seconds=STOPS, quiet=quiet)

    def close(self):
        """Servers on this machine are out of the module's reach again. The rules go by themselves: each start of Basecamp writes them anew."""
        if self.opened:
            self.ctl("daemon", "config", "module-config", "https_fetch", "--unset", LOOPBACK)


def main(arguments):
    if len(arguments) < 4:
        print(__doc__)
        return 64
    work = pathlib.Path(arguments[2]).resolve()
    work.mkdir(parents=True, exist_ok=True)
    check = Check(arguments[0], arguments[1], work, arguments[3:])
    try:
        check.run()
    except RuntimeError as why:
        check.say(False, str(why))
    finally:
        check.stop(quiet=True)
        try:
            check.close()
        except RuntimeError as why:
            check.say(False, f"nobody knows whether the session still lets the module reach servers on this machine: {why}")
    return int(check.failed)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
