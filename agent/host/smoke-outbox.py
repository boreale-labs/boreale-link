#!/usr/bin/env python3
"""The host agent's waiting backups (agent/source/agent_outbox.c) against a
made-up Lantern server on the loopback. No broker: the sending must work with
the remote link off. Needs the agent built (make -C agent/host); the standard
library only. Exit 0 when every check passed.

    agent/host/smoke-outbox.py [binary]
"""
import base64
import email.utils
import hashlib
import json
import os
import pathlib
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = pathlib.Path(__file__).resolve().parent
BIN = sys.argv[1] if len(sys.argv) > 1 else str(HERE / "out/boreale-link-host")
HOMEBREW = "dev.boreale.playguard"
UID = "6f1c2a8e-3b4d-4c5e-8f90-1a2b3c4d5e6f"
TOKEN = "tok-SECRET-0123456789abcdefghijklmnopqrstuv"
SEED = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60"
KEY_ID = "0a1b2c3d4e5f6071"
BODY = os.urandom(12 * 1024 * 1024)   # more than the loopback's buffers hold
FAILED = []


def check(name, ok, more=""):
    print(("ok   " if ok else "FAIL ") + name + ("" if ok or not more else f" ({more})"))
    if not ok:
        FAILED.append(name)


# ---- sealing, as fake_outbox.c does it ----

def seal(secret: str) -> str:
    console = bytes(range(16))
    derive = lambda what: hashlib.sha256(console + f"boreale secret box: {what}".encode()).digest()
    enc, mac = derive("encrypt")[:16], derive("authenticate")
    nonce = os.urandom(16)
    data = bytes(b ^ enc[i % 16] ^ nonce[i % 16] for i, b in enumerate(secret.encode()))
    tag = hashlib.sha256(mac + b"v1" + nonce + data).digest()
    return "v1:" + base64.b64encode(nonce + data + tag).decode()


# ---- the server ----

class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, tls=None):
        super().__init__(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.server_port}"
        if tls:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(*tls)
            self.socket = context.wrap_socket(self.socket, server_side=True)
            self.url = f"https://127.0.0.1:{self.server_port}"
        self.reset()

    def handle_error(self, request, client_address):
        pass   # a client that hangs up on a key it does not take

    def reset(self):
        self.uid = UID
        self.account = {"state": "active", "scopes": ["library", "app_backups"]}
        self.features = {"app_backups": 1}
        self.limits = {"app_backup_size": 64 << 20}
        self.post = (201, None)          # status, code
        self.skew = 0                    # the server's clock ahead of the console's
        self.slow = 0.0                  # seconds between two 64 KiB read
        self.requests = []               # (method, path, headers)
        self.bodies = []
        self.cut = 0                     # uploads the client did not finish


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def date_time_string(self, timestamp=None):
        return email.utils.formatdate(time.time() + self.server.skew, usegmt=True)

    def answer(self, status, doc):
        data = json.dumps(doc).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)

    def stale(self):
        """A signature made with a clock more than 300 s off."""
        sig = self.headers.get("Signature-Input", "")
        if "created=" not in sig:
            return False
        created = int(sig.split("created=")[1].split(";")[0])
        return abs(created - (time.time() + self.server.skew)) > 300

    def refuse(self, status, code):
        self.answer(status, {"status": status, "code": code})

    def do_GET(self):
        s = self.server
        s.requests.append(("GET", self.path, dict(self.headers)))
        doc = {"schema": 1, "uid": s.uid, "base": "/api/lantern", "versions": [1], "account": {"state": "anonymous", "scopes": []},
               "features": {}, "limits": {}}
        if "Authorization" in self.headers:
            if self.stale():
                return self.refuse(401, "signature_expired")
            doc.update(account=s.account, features=s.features, limits=s.limits)
        self.answer(200, doc)

    def do_POST(self):
        s = self.server
        s.requests.append(("POST", self.path, dict(self.headers)))
        left, body = int(self.headers["Content-Length"]), bytearray()
        while left:
            piece = self.rfile.read(min(left, 65536))
            if not piece:
                s.cut += 1
                return
            body += piece
            left -= len(piece)
            time.sleep(s.slow)
        s.bodies.append(bytes(body))
        status, code = s.post
        if status in (200, 201):
            return self.answer(status, {"backup_id": "b_01"})
        self.refuse(status, code)


# ---- a server at home: its own certificate ----

def certificate(folder: pathlib.Path):
    """A self-signed certificate and the pin of its key, made with openssl."""
    crt, key = folder / "server.crt", folder / "server.key"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                    "-days", "2", "-subj", "/CN=shelf.example.org", "-keyout", key, "-out", crt],
                   check=True, capture_output=True)
    public = subprocess.run(["openssl", "x509", "-in", crt, "-pubkey", "-noout"], check=True, capture_output=True).stdout
    der = subprocess.run(["openssl", "pkey", "-pubin", "-outform", "der"], input=public, check=True,
                         capture_output=True).stdout
    return (crt, key), hashlib.sha256(der).hexdigest()


def pinned_server(outcome):
    with tempfile.TemporaryDirectory() as folder:
        files, pin = certificate(pathlib.Path(folder))
        server = Server(tls=files)
        threading.Thread(target=server.serve_forever, daemon=True).start()

        c = outcome("the pinned key: sent", "sent", "", at=server, spki=pin)
        check("pinned: the bytes arrived whole", server.bodies == [BODY])
        journal = c.journal()
        check("pinned: no secret in the journal", TOKEN not in journal and SEED not in journal)
        c.stop()

        server.reset()
        outcome("another key: given up", "failed", "pinned", at=server, spki="11" * 32).stop()
        check("another key: nothing sent", not server.requests)

        # Not pinned: the console's own check, which the made-up console does
        # not have, so it stands for a certificate nobody vouches for.
        server.reset()
        c = Console(server).start()
        until(lambda: c.json().get("tries") == 1)
        check("not pinned: waits, nothing sent", c.json().get("state") == "pending" and (c.out / "send.bin").exists()
              and not server.requests, str(c.json()))
        c.stop()
        server.shutdown()


# ---- a console ----

class Console:
    def __init__(self, server, box=True, access=True, spki=None, **over):
        self.dir = pathlib.Path(tempfile.mkdtemp())
        sd = self.dir / "sdmc:/config/boreale"
        self.out = sd / "outbox" / HOMEBREW
        self.out.mkdir(parents=True)
        (sd / "agent.conf").write_text("schema=1\ncheck_versions=0\ncheck_clock=0\nlog_level=debug\n")
        self.access = sd / "lantern.json"
        entry = {"token": seal(TOKEN), "key": seal(SEED)}
        if spki:
            entry["spki"] = spki
        if access:
            self.access.write_text(json.dumps({"schema": 1, "servers": {UID: entry}}))
        now = int(time.time())
        self.doc = {"schema": 1, "uid": UID, "lan_url": "", "wan_url": server.url,
                    "homebrew": HOMEBREW, "platform": "switch", "key_id": KEY_ID, "size": len(BODY),
                    "sha256": hashlib.sha256(BODY).hexdigest(), "print": "", "created": now, "expires": now + 3 * 86400,
                    "tried": 0, "done": 0, "tries": 0, "state": "pending", "reason": "", "later": {"kept": True},
                    "clear_ok": [f"127.0.0.1:{server.server_port}"]}
        self.doc.update(over)
        if box:
            self.put()
        self.lines, self.agent = [], None

    def put(self):
        (self.out / "send.bin").write_bytes(BODY)
        (self.out / "send.json").write_text(json.dumps(self.doc))

    def start(self):
        self.agent = subprocess.Popen([BIN, str(self.dir)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        threading.Thread(target=lambda: self.lines.extend(iter(self.agent.stdout.readline, "")), daemon=True).start()
        return self

    def say(self, line):
        before = len(self.lines)
        self.agent.stdin.write(line + "\n")
        for _ in range(100):
            for got in self.lines[before:]:
                if got.startswith(("OK", "ERR")):
                    return got.strip()
            time.sleep(0.05)
        return ""

    def json(self):
        try:
            return json.loads((self.out / "send.json").read_text())
        except (OSError, ValueError):
            return {}

    def journal(self):
        logs = [p.read_text(errors="replace") for p in self.dir.rglob("agent.log")]
        return "".join(logs)

    def stop(self):
        if self.agent:
            self.agent.kill()
            self.agent.wait()
        shutil.rmtree(self.dir)


def until(cond, seconds=15.0):
    end = time.time() + seconds
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return False


def main():
    server = Server()
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def outcome(name, want_state, want_reason, seconds=15, at=None, **console):
        c = Console(at or server, **console).start()
        done = until(lambda: c.json().get("state") == want_state, seconds)
        got = c.json()
        check(name, done and got.get("reason") == want_reason and not (c.out / "send.bin").exists(), str(got))
        return c

    # Sent, with the remote link off.
    c = Console(server).start()
    check("a waiting backup is sent", until(lambda: c.json().get("state") == "sent"), str(c.json()))
    check("the bytes are the box's", server.bodies == [BODY])
    check("the bytes are erased", not (c.out / "send.bin").exists())
    check("members of a later version are kept", c.json().get("later") == {"kept": True})
    first = server.requests[0][2]
    check("the first look carries no token", "Authorization" not in first and "Signature" not in first)
    post = [r for r in server.requests if r[0] == "POST"][0]
    digest = base64.b64encode(hashlib.sha256(BODY).digest()).decode()
    check("the upload is signed, with its digest and key id",
          post[1] == "/api/lantern/v1/app-backups/" + HOMEBREW and post[2].get("Authorization") == "Bearer " + TOKEN
          and "Signature" in post[2] and digest in post[2].get("Content-Digest", "")
          and post[2].get("Lantern-Save-Encryption") == "lantern-app-e2e-1; key_id=" + KEY_ID
          and post[2].get("Lantern-Platform") == "switch", str(post[2]))
    time.sleep(3.5)   # past the journal's flush
    log = c.journal()
    check("no token and no key in the journal", "backup sent" in log and TOKEN not in log and SEED not in log)
    c.stop()

    # The app holds its box.
    server.reset()
    c = Console(server, box=False).start()
    check("hold: free with nothing under way", c.say("outbox hold " + HOMEBREW) == "OK outbox hold free")
    c.put()
    time.sleep(2.5)
    check("a held box is left alone", not server.requests)
    c.say("outbox release")
    check("released, it is sent", until(lambda: c.json().get("state") == "sent"))
    c.stop()

    # A game in front.
    server.reset()
    c = Console(server, box=False).start()
    c.say("console playing 0100000000000001")
    c.put()
    time.sleep(4)
    check("nothing while a game is in front", not server.requests and c.json().get("tries") == 0)
    c.say("console playing 0")
    check("sent once it has left", until(lambda: c.json().get("state") == "sent"))
    c.stop()

    # Asked to leave.
    server.reset()
    c = Console(server, box=False).start()
    c.say("relay shutdown")
    time.sleep(1)
    c.put()
    time.sleep(3)
    check("nothing while asked to leave", not server.requests)
    c.stop()

    # The app comes back, then a game starts, in the middle of an upload.
    for name, stop, go in (("its app", "outbox hold " + HOMEBREW, "outbox release"),
                           ("a game", "console playing 0100000000000001", "console playing 0")):
        server.reset()
        server.slow = 0.05
        c = Console(server).start()
        until(lambda: any(r[0] == "POST" for r in server.requests))
        c.say(stop)
        check(f"{name} stops the upload", until(lambda: server.cut == 1, 20) and not server.bodies, f"cut {server.cut}")
        check(f"{name}: the try does not count", until(lambda: c.json().get("tries") == 0)
              and c.json().get("state") == "pending", str(c.json()))
        server.slow = 0
        c.say(go)
        check(f"{name}: then it is sent whole", until(lambda: c.json().get("state") == "sent") and server.bodies == [BODY])
        c.stop()

    # A passing failure: counted, and no insisting.
    server.reset()
    server.post = (503, "unavailable")
    c = Console(server).start()
    until(lambda: len(server.bodies) == 1)
    time.sleep(3)
    check("a 503 waits before another try", len(server.bodies) == 1 and c.json().get("tries") == 1
          and c.json().get("state") == "pending" and (c.out / "send.bin").exists(), str(c.json()))
    c.stop()

    # The console's clock is wrong.
    server.reset()
    server.skew = 7200
    outcome("a wrong clock takes the server's", "sent", "").stop()

    for name, reason, change in (
        ("new conditions", "terms", dict(post=(403, "agreement_required"))),
        ("a frozen account", "refused", dict(account={"state": "frozen", "scopes": []})),
        ("a revoked access", "signed_out", dict(post=(401, "unauthorized"))),
        ("closed to new ones", "closed", dict(limits={"app_backup_size": 64 << 20, "app_backups_new": False})),
        ("the scope withdrawn", "closed", dict(account={"state": "active", "scopes": ["library"]})),
        ("too large", "too_large", dict(limits={"app_backup_size": 1024})),
        ("the account full", "full", dict(post=(413, "too_large"))),
        ("another server there", "other_server", dict(uid="00000000-0000-4000-8000-000000000000")),
    ):
        server.reset()
        for k, v in change.items():
            setattr(server, k, v)
        c = outcome(name + ": given up", "failed", reason)
        if reason == "other_server":
            check("no token to another server", all("Authorization" not in r[2] for r in server.requests))
        c.stop()

    server.reset()
    outcome("plain HTTP nobody accepted", "failed", "refused", clear_ok=[]).stop()
    check("not accepted: nothing sent", not server.requests)
    # A pinned key over plain HTTP: there is no key to check.
    server.reset()
    outcome("a pinned server at a plain address", "failed", "pinned", spki="00" * 32).stop()
    check("pinned, plain: nothing sent", not server.requests)
    pinned_server(outcome)
    outcome("after its date", "failed", "expired", expires=int(time.time()) - 1).stop()
    check("expired: nothing sent", not server.requests)

    c = Console(server, access=False).start()
    check("signed out: the box is erased", until(lambda: not (c.out / "send.bin").exists() and not (c.out / "send.json").exists()))
    c.stop()

    c = Console(server, schema=2).start()
    before = (c.out / "send.json").read_bytes()
    time.sleep(3)
    check("a newer box is left as it is", (c.out / "send.json").read_bytes() == before and (c.out / "send.bin").exists()
          and not server.requests)
    c.stop()

    print("\n" + ("all passed" if not FAILED else f"{len(FAILED)} failed"))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
