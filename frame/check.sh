#!/bin/sh
# Does zandtafel still draw what the page draws? Runs it with page-check.env's
# options and compares the height map it writes with the page's.
#   ./check.sh [ZANDTAFEL]      default: ./zandtafel beside this script
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/page-check.env"
bin=${1:-$here/zandtafel}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"$bin" --dump "$tmp/zt.ppm" $PAGE_CHECK_ARGS >/dev/null 2>&1
sum=$({ sha256sum "$tmp/zt.ppm.h" 2>/dev/null || shasum -a 256 "$tmp/zt.ppm.h"; } | cut -d' ' -f1)
if [ "$sum" = "$PAGE_CHECK_SHA256" ]; then
	echo "zandtafel draws what the page draws ($PAGE_CHECK_ARGS)"
else
	echo "zandtafel no longer draws what the page draws ($PAGE_CHECK_ARGS): $sum" >&2
	exit 1
fi
