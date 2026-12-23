#!/bin/sh
# Does zandtafel still draw what the page draws? Runs it with page-check.env's
# options, once for the generator and once for the sand, and compares the
# height maps it writes with the page's.
#   ./check.sh [ZANDTAFEL]      default: ./zandtafel beside this script
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/page-check.env"
bin=${1:-$here/zandtafel}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail=0
one() {   # ARGS SHA256
	"$bin" --dump "$tmp/zt.ppm" $1 >/dev/null 2>&1
	sum=$({ sha256sum "$tmp/zt.ppm.h" 2>/dev/null || shasum -a 256 "$tmp/zt.ppm.h"; } | cut -d' ' -f1)
	if [ "$sum" = "$2" ]; then
		echo "zandtafel draws what the page draws ($1)"
	else
		echo "zandtafel no longer draws what the page draws ($1): $sum" >&2
		fail=1
	fi
}
one "$PAGE_CHECK_ARGS" "$PAGE_CHECK_SHA256"
one "$SAND_CHECK_ARGS" "$SAND_CHECK_SHA256"
exit $fail
