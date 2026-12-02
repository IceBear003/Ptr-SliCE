#!/bin/sh
# Called once by guest boot after setup. Arguments are executable guest paths.
set -eu
export LC_ALL=C

if [ "$#" -ne 3 ]; then
    echo "usage: $0 workload validate result-file" >&2
    exit 2
fi
marker=/opt/ptrslice/marker

fail() {
    echo "PTRSLICE_GUEST_FAIL $1"
    "$marker" fail
    exit 1
}

"$marker" begin
"$1" || fail workload
"$marker" end
"$2" || fail validator
[ -s "$3" ] || fail output
digest=$(sha256sum < "$3") || fail checksum
echo "PTRSLICE_GUEST_PASS ${digest%% *}"
"$marker" complete
