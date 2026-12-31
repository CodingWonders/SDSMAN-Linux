#!/bin/bash
# Runs the scenarios of the UI test, several at a time, each with a mock server, a screen and settings of its own.
#   tests/run.sh BUILD-FOLDER OUTPUT-FOLDER [SCENARIO...]
here=$(cd "$(dirname "$0")" && pwd); build=$(realpath "$1"); mkdir -p "$2"; out=$(realpath "$2"); shift 2
[ $# -gt 0 ] || set -- signin certificate tour images drivers clients session lock wds packs account keyring picture
[ -f "$out/cert.pem" ] || openssl req -x509 -newkey rsa:2048 -nodes -days 30 -subj "/CN=SDS Server HTTPS" -keyout "$out/key.pem" -out "$out/crt.pem" 2> /dev/null
cat "$out/crt.pem" "$out/key.pem" > "$out/cert.pem"
one() {
    name=$1; port=$2; d="$out/$name"; rm -rf "$d"; mkdir -p "$d/home"
    export XDG_CONFIG_HOME="$d/home/config" XDG_DATA_HOME="$d/home/data" XDG_CACHE_HOME="$d/home/cache" KRB5CCNAME="FILE:$d/home/none" LC_ALL=C.UTF-8 NO_AT_BRIDGE=1 GTK_A11Y=none GSETTINGS_BACKEND=memory GSK_RENDERER=cairo GDK_BACKEND=x11
    export SDSMAN_CATALOGS="http://localhost:$port/catalogs"
    extra=(); [ "$name" = wds ] && extra=(--wds)
    python3 "$here/mock_server.py" --port "$port" --log "$d/requests" "${extra[@]}" > "$d/mock" 2>&1 & pids=$!
    other=$((port + 100))
    [ "$name" = certificate ] && { python3 "$here/mock_server.py" --port $other --tls "$out/cert.pem" > "$d/mock-tls" 2>&1 & pids="$pids $!"; }
    [ "$name" = account ] && { python3 "$here/spnego_proxy.py" --port $other --upstream "$port" > "$d/proxy" 2>&1 & pids="$pids $!"; }
    sleep 1
    for p in $pids; do kill -0 $p 2> /dev/null || { echo "$name: exit 1, a server of the test did not start, see $d"; kill $pids 2> /dev/null; return; }; done
    [ "$name" = packs ] && python3 -c 'import sys, urllib.request; urllib.request.urlretrieve(*sys.argv[1:])' "$SDSMAN_CATALOGS/office.dtdrvpak" "$d/office.dtdrvpak"
    [ "$name" = keyring ] && export XDG_RUNTIME_DIR="$d/home/run" && mkdir -m 700 "$d/home/run"
    SCENARIO=$name timeout -s ABRT ${LIMIT:-60} xvfb-run -a -s "-screen 0 1280x900x24" dbus-run-session -- bash -c '[ "$SCENARIO" = keyring ] && echo -n test | gnome-keyring-daemon --unlock --components=secrets > /dev/null; exec "$@"' - "$build/sdsman-gtk-uitest" "$name" "$d" "$port" "$other" > "$d/log" 2>&1
    code=$?
    kill $pids 2> /dev/null
    echo "$name: exit $code, $(grep -c '^FAILED' "$d/log") failed, $(grep -c -E 'WARNING|CRITICAL|ERROR' "$d/log") GTK messages"
}
free() { ! (exec 3<> /dev/tcp/127.0.0.1/$1) 2> /dev/null; }
port=18350
for name in "$@"; do
    until free $port && free $((port + 100)); do port=$((port + 1)); done # another test may be running
    one "$name" $port & port=$((port + 1))
    while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-4}" ]; do wait -n; done
done
wait
