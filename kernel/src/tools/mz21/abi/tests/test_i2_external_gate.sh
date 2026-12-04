#!/bin/sh
# P10-I2 regression: the same receipt-bound test with the I2 expectations
# (merged KMI gap 58, modprovided CSV 487).  I3 uses the defaults 5/540.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
exec python3 -I "$HERE/test_i3_external_gate.py" --expect-merged 58 --expect-csv 487 "$@"
