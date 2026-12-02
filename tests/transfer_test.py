#!/usr/bin/env python3
"""The limits of a download (backend/sessions/transfers/Transfers.cpp), end to end against the test SSH server: a
folder nested too deep or holding too many names is refused before anything is written; more files or bytes than the
thresholds are asked about first (and nothing comes if the answer is no); more than the disk has free is refused.

The real limits are used where a test can reach them cheaply: 64 levels, 5 GB (a sparse file on the server), the
free space. The counts of files are lowered through LEMURI_TRANSFER_ASK_FILES and _MAX_ENTRIES, which only the tests'
backend reads (build/lemuri-core-testing): the package's backend (build/lemuri-core) must ignore them, and that is
checked too.

    tests/transfer_test.py [--core path/to/lemuri-core-testing] [--package-core path/to/lemuri-core]
"""
import argparse
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from core_test import Core, check, start_sshd, ROOT  # noqa: E402

ASK_FILES = 20
MAX_ENTRIES = 50
GB = 1024 ** 3


def connect(command, env, port):
    core = Core(command, env)
    core.answers = {"confirm": True, "password": {"text": "secret", "remember": False}}
    h = core.call("host.save", host={"name": "mina", "address": "127.0.0.1", "port": port, "user": "tester",
                                     "authMethod": "PASSWORD"})
    s = core.call("session.open", host=h["id"], cols=80, rows=24)["session"]
    core.state(s, "CONNECTED")
    return core, s


def download(core, s, path, into, answer):
    """Downloads path into the folder `into`, answering `answer` to the question about its size (and yes to the
    new host key); the finished event and the size questions asked. Stops it if bytes start coming when `answer` is
    False or the download should fail: a broken limit must not fill the disk with a sparse file."""
    asked = []

    def confirm(m):
        if "Download everything?" in m.get("message", ""):
            asked.append(m["message"])
            return answer
        return True
    core.answers["confirm"] = confirm
    t = core.call("sftp.download", session=s, path=path, into=into, replace=False)["transfer"]

    def seen(e):
        if e.get("event") != "transfer" or e.get("transfer") != t:
            return False
        if not e.get("finished") and e.get("done", 0) > 0 and path.startswith("/big"):
            core.call("transfer.cancel", transfer=t)
        return e.get("finished")
    return core.wait(seen, "download of " + path), asked


def files(folder, n, prefix="f"):
    os.makedirs(folder, exist_ok=True)
    for i in range(n):
        with open(os.path.join(folder, "%s%03d.txt" % (prefix, i)), "w") as f:
            f.write("%d\n" % i)


def sparse(path, size):
    with open(path, "wb") as f:
        f.truncate(size)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--core", default=os.path.join(ROOT, "build", "lemuri-core-testing"))
    ap.add_argument("--package-core", default=os.path.join(ROOT, "build", "lemuri-core"))
    args = ap.parse_args()
    work = tempfile.mkdtemp(prefix="lemuri-transfer-test-")
    home = os.path.join(work, "home")
    os.makedirs(home)
    sshd, port, served = start_sshd(work)
    env = dict(os.environ, HOME=home, SHELL="/bin/bash", LANG="C.UTF-8", SSH_AUTH_SOCK="",
               LEMURI_TRANSFER_ASK_FILES=str(ASK_FILES), LEMURI_TRANSFER_MAX_ENTRIES=str(MAX_ENTRIES))
    cores = []
    try:
        print("the tests' backend, with %d files to ask and %d names at most" % (ASK_FILES, MAX_ENTRIES))
        core, s = connect(args.core, env, port)
        cores.append(core)
        run(core, s, served, work)
        print("the package's backend ignores the lower limits")
        package, s = connect(args.package_core, env, port)
        cores.append(package)
        into = os.path.join(work, "package")
        os.makedirs(into)
        done, asked = download(package, s, "/many", into, False)
        check(done["outcome"] == "DONE" and not asked and len(os.listdir(os.path.join(into, "many"))) == ASK_FILES + 1,
              "%d files come without a question: %s" % (ASK_FILES + 1, done["message"]))
        done, asked = download(package, s, "/crowded", into, True)
        check(done["outcome"] == "DONE" and len(os.listdir(os.path.join(into, "crowded"))) == MAX_ENTRIES + 1,
              "%d names are not too many: %s" % (MAX_ENTRIES + 1, done["message"]))
    finally:
        codes = [c.stop() for c in cores]
        sshd.stdin.close()
        sshd.wait(10)
        shutil.rmtree(work, ignore_errors=True)
    check(codes and all(c == 0 for c in codes), "the backends quit when their input closes (exit codes %s)" % codes)


def run(core, s, served, work):
    into = os.path.join(work, "downloads")
    os.makedirs(into)

    # Depth: the real limit, 64 levels. 63 folders inside the first come down, one more is refused.
    deep = os.path.join(served, "deep")
    os.makedirs(os.path.join(deep, *["d"] * 63))
    with open(os.path.join(deep, *["d"] * 63, "bottom.txt"), "w") as f:
        f.write("bottom\n")
    done, _ = download(core, s, "/deep", into, True)
    check(done["outcome"] == "DONE" and os.path.isfile(os.path.join(into, "deep", *["d"] * 63, "bottom.txt")),
          "64 levels come down: " + done["message"])
    os.makedirs(os.path.join(deep, *["d"] * 64))
    shutil.rmtree(os.path.join(into, "deep"))
    done, _ = download(core, s, "/deep", into, True)
    check(done["outcome"] == "FAILED" and "deeper than 64 levels" in done["message"], "65 levels are refused: " + done["message"])
    check(not os.path.exists(os.path.join(into, "deep")), "and nothing of it is written here")

    # Names: more than MAX_ENTRIES in one download are refused before anything comes; exactly that many are not.
    files(os.path.join(served, "crowded"), MAX_ENTRIES + 1)
    done, _ = download(core, s, "/crowded", into, True)
    check(done["outcome"] == "FAILED" and "more than %d names" % MAX_ENTRIES in done["message"],
          "%d names are refused: %s" % (MAX_ENTRIES + 1, done["message"]))
    check(not os.path.exists(os.path.join(into, "crowded")), "and nothing of it is written here")
    # Counted across subfolders: none of them holds too many, all together do.
    files(os.path.join(served, "spread", "a"), MAX_ENTRIES // 2)
    files(os.path.join(served, "spread", "b"), MAX_ENTRIES - MAX_ENTRIES // 2 + 1)
    done, _ = download(core, s, "/spread", into, True)
    check(done["outcome"] == "FAILED" and "more than %d names" % MAX_ENTRIES in done["message"],
          "names are counted across subfolders: " + done["message"])
    files(os.path.join(served, "enough"), MAX_ENTRIES)
    done, _ = download(core, s, "/enough", into, True)
    check(done["outcome"] == "DONE" and len(os.listdir(os.path.join(into, "enough"))) == MAX_ENTRIES,
          "%d names come down: %s" % (MAX_ENTRIES, done["message"]))

    # Files: more than ASK_FILES are asked about; no means nothing comes, yes means everything does.
    files(os.path.join(served, "many"), ASK_FILES + 1)
    done, asked = download(core, s, "/many", into, False)
    check(len(asked) == 1 and '"many" holds %d files' % (ASK_FILES + 1) in asked[0], "asked about %d files: %s" % (ASK_FILES + 1, asked))
    check(done["outcome"] == "CANCELLED" and not os.path.exists(os.path.join(into, "many")), "no: nothing comes")
    done, asked = download(core, s, "/many", into, True)
    check(len(asked) == 1 and done["outcome"] == "DONE" and len(os.listdir(os.path.join(into, "many"))) == ASK_FILES + 1,
          "yes: all %d come: %s" % (ASK_FILES + 1, done["message"]))
    files(os.path.join(served, "few"), ASK_FILES)
    done, asked = download(core, s, "/few", into, False)
    check(not asked and done["outcome"] == "DONE", "%d files come without a question" % ASK_FILES)

    # Bytes: the real threshold, 5 GB, with a sparse file that takes no room on the server.
    os.makedirs(os.path.join(served, "big"))
    sparse(os.path.join(served, "big", "disk.img"), 5 * GB + 1)
    done, asked = download(core, s, "/big", into, False)
    check(len(asked) == 1 and "holds 1 files" in asked[0], "asked about more than 5 GB: %s" % asked)
    check(done["outcome"] == "CANCELLED" and not os.path.exists(os.path.join(into, "big")), "no: nothing comes")

    # Space: more than the disk here has free (the same sparse file, made larger than that) is refused, even after yes.
    free = shutil.disk_usage(into).free
    sparse(os.path.join(served, "big", "disk.img"), max(free + GB, 5 * GB + 1))
    done, asked = download(core, s, "/big", into, True)
    check(len(asked) == 1 and done["outcome"] == "FAILED" and "Not enough space" in done["message"],
          "more than the free space is refused: " + done["message"])
    check(not os.path.exists(os.path.join(into, "big", "disk.img"))
          and not os.path.exists(os.path.join(into, "big", ".disk.img.lemuri-part")), "and no partial file is left")
    os.remove(os.path.join(served, "big", "disk.img"))


if __name__ == "__main__":
    try:
        main()
    except AssertionError as e:
        print("FAILED: %s" % e)
        sys.exit(1)
    print("transfer limits: all checks passed")
