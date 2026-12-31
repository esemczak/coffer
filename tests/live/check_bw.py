#!/usr/bin/env python3
"""Check a real `bw` against an EMPTY Bitwarden test account.

Usage: check_bw.py PATH_TO_BW [--server us|eu|https://...]

You type the password here; it is never printed or saved. Everything the script
creates is deleted at the end. It refuses to run on a vault that has anything in it.
"""
import argparse, getpass, http.client, json, os, shutil, socket, subprocess, sys, tempfile, time

SERVERS = {"us": "https://vault.bitwarden.com", "eu": "https://vault.bitwarden.eu"}
failures = []


def report(ok, label, detail=""):
    print(("PASS  " if ok else "FAIL  ") + label + (f"  ({detail})" if detail else ""), flush=True)
    if not ok:
        failures.append(label)
    return ok


class Bw:
    """`bw serve` on one inherited socket, so no network port is opened."""

    def __init__(self, bw, env):
        ours, theirs = socket.socketpair()
        ours.settimeout(40)
        self.sock = ours
        self.proc = subprocess.Popen([bw, "serve", "--hostname", f"fd+connected://{theirs.fileno()}"],
                                     env=env, pass_fds=[theirs.fileno()],
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        theirs.close()

    def call(self, method, path, body=None):
        conn = http.client.HTTPConnection("private")
        conn.sock, conn.auto_open = self.sock, 0
        headers = {"Host": "localhost:8087", "Connection": "keep-alive"}
        if body is not None:
            headers["Content-Type"] = "application/json"
        conn.request(method, path, None if body is None else json.dumps(body), headers)
        reply = conn.getresponse()
        raw = reply.read()
        conn.sock = None
        try:
            data = json.loads(raw)
        except ValueError:
            data = {}
        return reply.status == 200 and data.get("success", False), data.get("data"), str(data.get("message", ""))[:160]

    def close(self):
        self.sock.close()
        try:
            self.proc.wait(4)
        except subprocess.TimeoutExpired:
            self.proc.terminate()


def item(kind, name, **extra):
    return {"organizationId": None, "folderId": None, "type": kind, "name": name, "notes": None, "favorite": False,
            "fields": [], "login": None, "secureNote": None, "card": None, "identity": None, "reprompt": 0, **extra}


SAMPLES = {
    "login": item(1, "Coffer test login", login={
        "uris": [{"match": None, "uri": "https://a.example"}, {"match": 3, "uri": "https://b.example"}],
        "username": "fake", "password": "fake-1", "totp": "JBSWY3DPEHPK3PXP"},
        fields=[{"name": "t", "value": "v", "type": 0}, {"name": "h", "value": "s", "type": 1}]),
    "note": item(2, "Coffer test note", notes="one\ntwo \u017c", secureNote={"type": 0}),
    "card": item(3, "Coffer test card", card={"cardholderName": "Fake", "brand": "Visa", "number": "0000",
                                             "expMonth": "1", "expYear": "2030", "code": "000"}),
    "identity": item(4, "Coffer test identity", identity={"firstName": "Sam", "lastName": "Sample"}),
}


def run_checks(a, b, password):
    for name, s in (("first device", a), ("second device", b)):
        t = time.time()
        ok, _, msg = s.call("POST", "/unlock", {"password": password})
        if not report(ok, f"unlock, {name}", msg or f"{time.time() - t:.1f} s"):
            return
        s.call("POST", "/sync")
    found = []
    for path in ("/list/object/items", "/list/object/items?trash", "/list/object/folders"):
        ok, data, msg = a.call("GET", path)
        if not report(ok, "read " + path, msg):
            return
        found += [x for x in data["data"] if x.get("id")]
    if found:
        failures.append("vault not empty")
        print(f"\nSTOPPED: this vault holds {len(found)} item(s) or folder(s). Nothing was changed.")
        return
    ids, folder = {}, None
    try:
        ok, data, msg = a.call("POST", "/object/folder", {"name": "Coffer test"})
        if report(ok, "create folder", msg):
            folder = data["id"]
            report(a.call("PUT", f"/object/folder/{folder}", {"name": "Coffer test 2"})[0], "rename folder")
        for kind, sample in SAMPLES.items():
            ok, data, msg = a.call("POST", "/object/item", sample)
            if not report(ok, f"create {kind}", msg):
                continue
            ids[kind] = data["id"]
            data.update(name=sample["name"] + " edited", folderId=folder, favorite=True, notes="edited")
            if kind == "login":
                data["login"]["password"] = "fake-2"
            t = time.time()
            ok, saved, msg = a.call("PUT", f"/object/item/{data['id']}", data)
            took = f"{(time.time() - t) * 1000:.0f} ms"
            if report(ok, f"edit, move and favourite {kind}", msg or took):
                same = all(saved.get(k) == data.get(k) for k in ("name", "folderId", "favorite", "notes"))
                same = same and saved.get("fields") == data.get("fields")
                if kind == "login":
                    same = same and saved["login"]["password"] == "fake-2" and len(saved["login"]["uris"]) == 2 \
                        and saved["login"]["totp"] == data["login"]["totp"] and bool(saved.get("passwordHistory"))
                report(same, f"{kind} came back intact")
        if "login" in ids:
            path = f"/object/item/{ids['login']}"
            b.call("POST", "/sync")
            ok, old, msg = b.call("GET", path)
            if report(ok, "second device sees the login", msg):
                time.sleep(2)
                fresh = a.call("GET", path)[1]
                fresh["notes"] = "newer"
                report(a.call("PUT", path, fresh)[0], "first device saves a newer version")
                old["notes"] = "stale"
                ok, _, msg = b.call("PUT", path, old)
                report(not ok and "out of date" in msg, "stale save refused", msg)
                b.call("POST", "/sync")
                ok, now, _ = b.call("GET", path)
                report(ok and now["notes"] == "newer", "newer version kept")
                now["notes"] = "merged"
                report(b.call("PUT", path, now)[0], "save after refreshing works")
        if "note" in ids:
            report(a.call("DELETE", f"/object/item/{ids['note']}")[0], "move to trash")
            report(a.call("POST", f"/restore/item/{ids['note']}")[0], "restore from trash")
        ok = a.call("POST", "/unlock", {"password": password + "x"})[0]
        still = a.call("GET", "/list/object/items")[0]
        print(f"INFO  wrong password while unlocked: {'accepted' if ok else 'refused'}; vault still open: {still}")
        print(f"INFO  right password while unlocked: {'accepted' if a.call('POST', '/unlock', {'password': password})[0] else 'refused'}")
    finally:
        a.call("POST", "/unlock", {"password": password})
        a.call("POST", "/sync")
        clean = all([a.call("DELETE", f"/object/item/{i}?permanent=true")[0] for i in ids.values()])
        if folder:
            clean = a.call("DELETE", f"/object/folder/{folder}")[0] and clean
        report(clean, "test data deleted")
    report(a.call("POST", "/lock")[0], "lock")
    report(not a.call("GET", "/list/object/items")[0], "locked vault cannot be read")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("bw")
    ap.add_argument("--server")
    args = ap.parse_args()
    server = args.server or input("Server, us or eu [us]: ").strip() or "us"
    email = input("TEST account email: ").strip()
    password = getpass.getpass("TEST account master password: ")
    root = tempfile.mkdtemp(prefix="coffer-check-")
    envs = []
    for d in ("one", "two"):
        os.mkdir(f"{root}/{d}")
        envs.append({**{k: v for k, v in os.environ.items() if not k.startswith("BW_")},
                     "BITWARDENCLI_APPDATA_DIR": f"{root}/{d}"})
    procs = []
    try:
        print("bw", subprocess.run([args.bw, "--version"], env=envs[0], capture_output=True, text=True).stdout.strip())
        for n, env in enumerate(envs, 1):
            subprocess.run([args.bw, "config", "server", SERVERS.get(server, server)], env=env, check=True, capture_output=True)
            print(f"Logging in, device {n} of 2. Bitwarden may ask for a code from your email.", flush=True)
            r = subprocess.run([args.bw, "login", email, "--passwordenv", "COFFER_PW", "--raw"],
                               env={**env, "COFFER_PW": password}, stdout=subprocess.DEVNULL)
            if not report(r.returncode == 0, f"log in, device {n}"):
                return 1
        procs = [Bw(args.bw, env) for env in envs]
        run_checks(*procs, password)
    finally:
        for p in procs:
            p.close()
        for env in envs:
            subprocess.run([args.bw, "logout"], env=env, capture_output=True)
        shutil.rmtree(root, ignore_errors=True)
    print("\n" + ("ALL CHECKS PASSED" if not failures else "PROBLEMS: " + ", ".join(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
