#!/bin/bash
set -e

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" && pwd -P)
BIN=$(realpath -e -- "${VGLOG_FILTER:-$SCRIPT_DIR/build/bin/Debug/vglog-filter}")
WORK=$(mktemp -d)
PID=
trap '[[ -z $PID ]] || kill -KILL "$PID" || :; rm -f -- "$WORK"/*; rmdir -- "$WORK"' EXIT
cd "$WORK"

echo "Running Iteration 1 Verification..."
echo "==123== Invalid read of size 4
==123==    at 0x4C2: malloc (vg_replace_malloc.c:299)" > input.log
"$BIN" --github-actions input.log > output.txt
annotation='::error file=vg_replace_malloc.c,line=299,title=Invalid read of size 4::==123== Invalid read of size 4'
if grep -qxF "$annotation" output.txt; then
  echo "PASS: GitHub Actions annotation present"
else
  echo "FAIL: Expected the line $annotation; got:"
  cat output.txt
  exit 1
fi

echo "Testing signal handling..."
mkfifo input
exec 3<>input
: > output.json
timeout -k 5 30 "$BIN" -k --json-array < input > output.json &
PID=$!
printf '==999== Invalid write of size 8\n==999==    at 0x123: main (main.c:50)\n==999== \n' >&3
deadline=$((SECONDS + 10))
until grep -q '{"type":"record"' output.json; do
  if (( SECONDS >= deadline )) || ! kill -0 "$PID" 2>/dev/null; then
    echo "FAIL: Expected a record before SIGTERM; got:"
    cat output.json
    exit 1
  fi
  sleep 0.05
done
kill -SIGTERM "$PID" # not SIGINT, which a script's background job ignores from the start
status=0
wait "$PID" || status=$?
PID=
exec 3>&-
expected='[{"type":"record","raw":"==999== Invalid write of size 8\n==999==    main (main.c:50)\n","signature":"Invalid write of size 8\nmain (main.c:LINE)\n"}]'
if [[ $status -ne 130 || $(cat output.json) != "$expected" ]]; then
  echo "FAIL: Expected exit 130 and $expected; got exit $status and:"
  cat output.json
  exit 1
fi
echo "PASS: SIGTERM returns 130 and closes the JSON array"
echo "Iteration 1 Verified!"
