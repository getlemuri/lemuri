#!/usr/bin/env python3
"""The notification of security updates (backend/monitoring/live/UpdateAlerts.h), end to end against the test SSH
server: the updates are read in the background, two servers make one notification, and another start of the backend
does not repeat it. With the setting off, nothing is read and nothing is told.

What the servers have pending is written by the test (TEST_SSHD_UPDATES); the wait for the other servers is shortened
through LEMURI_ALERTS_GATHER_MS, which only the tests' backend reads (build/lemuri-core-testing).

    tests/alerts_test.py [--core path/to/lemuri-core-testing]
"""
import argparse
import os
import shutil
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from core_test import Core, check, start_sshd, ROOT  # noqa: E402

GATHER_S = 3


def start(command, env):
    core = Core(command, env)
    core.answers = {"confirm": True, "password": {"text": "secret", "remember": False}}
    return core


def alerts(core):
    return [e for e in core.seen if e.get("event") == "alert" and e["kind"] == "updates"]


def read_all(core, hosts):
    """Waits until every host has given its resources, then for the notification that may follow."""
    left = set(hosts)

    def got(e):
        if e.get("event") == "metrics" and e["result"]["resources"]:
            left.discard(e["host"])
        return not left
    core.wait(got, "the readings of the hosts")
    time.sleep(GATHER_S + 3)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--core", default=os.path.join(ROOT, "build", "lemuri-core-testing"))
    args = ap.parse_args()
    work = tempfile.mkdtemp(prefix="lemuri-alerts-test-")
    home = os.path.join(work, "home")
    os.makedirs(home)
    pending = os.path.join(work, "pending")

    def server_says(text):
        with open(pending, "w") as f:
            f.write(text)
    server_says("A 5;3\nR yes linux-base\n")
    os.environ["TEST_SSHD_UPDATES"] = pending
    sshd, port, _ = start_sshd(work)
    env = dict(os.environ, HOME=home, SHELL="/bin/bash", LANG="C.UTF-8", SSH_AUTH_SOCK="",
               LEMURI_ALERTS_GATHER_MS=str(GATHER_S * 1000))
    cores = []
    try:
        core = start(args.core, env)
        cores.append(core)
        core.call("vault.create", password="master-pass-1234")
        hosts = sorted(core.call("host.save", host={"name": n, "address": "127.0.0.1", "port": port, "user": n,
                                                    "authMethod": "PASSWORD"})["id"] for n in ("one", "two"))
        for h in hosts:
            core.call("vault.remember", host=h, password="secret")
        # The server's key is accepted once, by hand: in the background nobody can be asked.
        s = core.call("session.open", host=hosts[0], cols=80, rows=24)["session"]
        core.state(s, "CONNECTED")
        core.call("session.close", session=s)
        core.call("prefs.put", node="ui", values={"updateAlerts": "false"})
        core.call("monitor.start")
        read_all(core, hosts)
        check(not alerts(core), "with the setting off, nothing is told")
        core.call("prefs.put", node="ui", values={"updateAlerts": "true"})
        for h in hosts:
            core.call("metrics.refresh", host=h, force=True)
        read_all(core, hosts)
        told = alerts(core)
        check(len(told) == 1, "two servers, one notification (%d)" % len(told))
        check(sorted(told[0]["hosts"]) == hosts and told[0]["security"] == {h: 3 for h in hosts} and sorted(told[0]["reboot"]) == hosts,
              "it says how many security updates and which servers to restart")
        # More updates within the day: they wait.
        server_says("A 9;7\nR yes linux-base\n")
        for h in hosts:
            check(core.call("host.updates", host=h, force=True)["security"] == 7, "more updates are read")
        time.sleep(GATHER_S + 1)
        check(len(alerts(core)) == 1, "but not told on the same day")

        core.stop()
        cores[0] = core = start(args.core, env)
        core.call("vault.open", password="master-pass-1234")
        core.call("monitor.start")
        read_all(core, hosts)
        check(not alerts(core), "another start does not repeat it")
    finally:
        codes = [c.stop() for c in cores]
        sshd.stdin.close()
        sshd.wait(10)
        shutil.rmtree(work, ignore_errors=True)
    check(codes == [0], "the backend quits when its input closes (exit codes %s)" % codes)


if __name__ == "__main__":
    main()
