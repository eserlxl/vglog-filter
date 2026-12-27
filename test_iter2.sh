#!/bin/bash
set -e

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" && pwd -P)
BIN=$(realpath -e -- "${VGLOG_FILTER:-$SCRIPT_DIR/build/bin/Debug/vglog-filter}")
WORK=$(mktemp -d)
trap 'rm -f -- "$WORK"/*; rmdir -- "$WORK"' EXIT
cd "$WORK"

echo "Running Iteration 2 Verification..."
echo "Invalid read" > exclude.txt
printf '==1== Invalid read\n==1== Invalid write\n' > input_list.log
"$BIN" --exclude-type-file exclude.txt -o output_list.txt input_list.log
if grep -q 'Invalid read' output_list.txt || ! grep -q 'Invalid write' output_list.txt; then
  echo "FAIL: Expected only Invalid write; got:"
  cat output_list.txt
  exit 1
fi
echo "PASS: Excluded type removed and other type preserved"

cat > input_time.log <<'LOG'
==00:00:00:09.000 11== Invalid read of size 4
==00:00:00:09.000 11==    at 0x1: f (a.c:1)

==00:00:00:10.000 22== Invalid write of size 4
==00:00:00:10.000 22==    at 0x2: g (b.c:2)

==00:00:00:11.000 33== Invalid free
==00:00:00:11.000 33==    at 0x3: h (c.c:3)

LOG
cat > expected_all <<'LOG'
==00:00:00:09.000 11== Invalid read of size 4
==00:00:00:09.000 11==    f (a.c:1)

==00:00:00:10.000 22== Invalid write of size 4
==00:00:00:10.000 22==    g (b.c:2)

==00:00:00:11.000 33== Invalid free
==00:00:00:11.000 33==    h (c.c:3)

LOG
tail -n +4 expected_all > expected_after
"$BIN" -o output_all input_time.log
"$BIN" --after 00:00:10 -o output_after input_time.log
for case_name in all after; do
  if ! cmp -s "expected_$case_name" "output_$case_name"; then
    echo "FAIL: Expected $case_name output:"
    cat "expected_$case_name"
    echo "Got:"
    cat "output_$case_name"
    exit 1
  fi
done
echo "PASS: Time filter keeps exactly the expected records"
echo "Iteration 2 Verified!"
