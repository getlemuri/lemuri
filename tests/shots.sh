#!/usr/bin/env bash
# Pictures of every page and dialog, without a screen (QT_QPA_PLATFORM=offscreen), in a temporary home with four
# made-up hosts: the user's data is never read. Each one must come out (no crash, no hang); they are kept in
# build/shots/ to be looked at. tests/shots.sh [path/to/lemuri]
set -uo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
app=${1:-$here/build/lemuri}
out=$here/build/shots
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rm -rf "$out" && mkdir -p "$out" "$work/home/.lemuri"
cat > "$work/home/.lemuri/hosts.json" << 'JSON'
{"folders": ["prod", "prod/web", "lab"], "hosts": [
 {"id": "a1", "name": "web-1", "address": "192.0.2.10", "port": 22, "user": "root", "authMethod": "KEY", "group": "prod/web", "os": "Debian GNU/Linux 12", "note": "", "state": "ONLINE", "received": false},
 {"id": "a2", "name": "db-1", "address": "192.0.2.11", "port": 2222, "user": "admin", "authMethod": "PASSWORD", "group": "prod", "os": "Ubuntu 24.04 LTS", "note": "primary", "state": "OFFLINE", "received": false},
 {"id": "a3", "name": "test-box", "address": "192.0.2.12", "port": 22, "user": "dev", "authMethod": "KEY", "group": "lab", "os": "", "note": "", "state": "UNKNOWN", "received": false},
 {"id": "a4", "name": "shop", "address": "127.0.0.1", "port": 1, "user": "root", "authMethod": "KEY", "group": "prod", "os": "", "note": "", "state": "UNKNOWN", "received": false, "production": true}]}
JSON

# name|node|action|local shell
shots=(
    "datacenter|dc||"
    "todo|dc|todo|"
    "folder|folder:prod||"
    "host|host:a1||"
    "team|team||"
    "console|console:a3||"
    "edit-host|dc|edit:a2|"
    "new-host|dc|new:lab|"
    "new-folder|dc|folder:prod|"
    "delete-folder|dc|delete:lab|"
    "remove-host|dc|remove:a3|"
    "unlock|dc|unlock|"
    "settings|dc|settings|"
    "production|console:a4||"
    "production-paste|console:a4|paste|"
    "export|dc|export|"
    "commands|dc|commands|1"
    "command-edit|dc|command|"
    "command-write|dc|command:write|1"
    "split|dc|split|1"
    "split-sync|dc|split:sync|1"
    "split-heir|dc|split:heir|1"
    "exit-in-split|dc|exit|1"
    "ghost|dc|ghost|1"
)
# One picture: what it says goes to a file of its own, "FAILED" in it if it did not come out.
shoot() {
    local name node action localshell png rc
    IFS='|' read -r name node action localshell <<< "$1"
    png=$out/$name.png
    # A home and a runtime folder each: they run together, and the app is one instance per user.
    cp -r "$work/home" "$work/home-$name"
    mkdir -m 700 "$work/run-$name"
    env -u XDG_CACHE_HOME -u XDG_CONFIG_HOME HOME="$work/home-$name" XDG_RUNTIME_DIR="$work/run-$name" \
        QT_QPA_PLATFORM=offscreen LEMURI_SHOT="$png" LEMURI_SHOT_NODE="$node" LEMURI_SHOT_DO="$action" \
        ${localshell:+LEMURI_SHOT_LOCAL=1} LEMURI_SHOT_MS=4000 timeout 60 "$app" > "$work/$name.log" 2>&1
    rc=$?
    if [ $rc -ne 0 ] || [ ! -s "$png" ] || [ "$(stat -c %s "$png")" -lt 5000 ]; then
        echo "FAILED  $name (exit $rc)"; tail -5 "$work/$name.log"
    else
        echo "ok      $name"
    fi
}
# Four at a time.
for s in "${shots[@]}"; do
    while [ "$(jobs -rp | wc -l)" -ge 4 ]; do wait -n; done
    shoot "$s" > "$work/${s%%|*}.said" &
done
wait
failed=0
for s in "${shots[@]}"; do
    cat "$work/${s%%|*}.said"
    grep -q '^FAILED' "$work/${s%%|*}.said" && failed=$((failed + 1))
done
echo "${#shots[@]} pictures in $out, $failed failed"
[ $failed -eq 0 ]
