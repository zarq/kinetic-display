# zandtafel: the sand table of ../index.html in C, for the Pix-Star frame.
# README.md says more.
#
#   make                   ./zandtafel for this machine (not Linux: --dump only)
#   make OUT=DIR           into DIR instead (the frame's image build does this)
#   make check             does it still draw what the page draws? (page-check.env)
#   make page-sha          the page's own height maps for page-check.env, via node
#   ./deploy.sh ADDRESS    onto a running frame: compiled in Docker, copied over SSH
OUT ?= .
VERSION ?= $(shell git describe --always --dirty 2>/dev/null || echo unknown)
CFLAGS ?= -O2 -Wall -Wextra -Werror
# -ffp-contract=off is not optional: fused multiply-adds would round
# differently from the page, and the check would fail
ZT_CFLAGS = -std=c11 -ffp-contract=off -DZT_VERSION='"$(VERSION)"'
# Linux: the DRM uapi headers come with libdrm-dev; nothing links libdrm
DRM_CFLAGS := $(shell [ -d /usr/include/libdrm ] && echo -I/usr/include/libdrm)

$(OUT)/zandtafel: zandtafel.c
	@mkdir -p $(OUT)
	$(CC) $(ZT_CFLAGS) $(CFLAGS) $(DRM_CFLAGS) -o $@ zandtafel.c -lm

check: $(OUT)/zandtafel
	./check.sh $(OUT)/zandtafel

SHA256 = { sha256sum $$t/page.ppm.h 2>/dev/null || shasum -a 256 $$t/page.ppm.h; } | cut -d' ' -f1
page-sha:
	@. ./page-check.env && t=$$(mktemp -d) && \
	node ref.js ../index.html $$t/page.ppm $$PAGE_CHECK_NODE_ARGS && \
	printf 'PAGE_CHECK_SHA256=' && $(SHA256) && \
	node ref.js ../index.html $$t/page.ppm $$SAND_CHECK_NODE_ARGS && \
	printf 'SAND_CHECK_SHA256=' && $(SHA256) && rm -rf $$t

clean:
	rm -rf zandtafel out

.PHONY: check page-sha clean
