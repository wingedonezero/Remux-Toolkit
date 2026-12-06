# remux-toolkit: one build for everything.
#
#   make            = make debug
#   make debug      build every library and program into build/debug/,
#                   the finished files into dist/debug/
#   make release    the same into build/release/ and dist/release/
#   make test       the debug build, then every test (tests/, pytest);
#                   PYTEST_ARGS="-k settings" passes arguments to pytest
#   make format     clang-format over our sources
#   make lint       clang-tidy over our sources
#   make clean      remove build/ and dist/
#
# Every library is built from libs/ and linked statically, so dist/<mode>/
# holds programs that run on their own. One thing is not ours to build:
# Qt 6 (the host's, for the window). MKVToolNix (mkvmerge, mkvextract) is run
# as installed programs.
#
# local.mk (not committed) may set machine-specific paths.

MODE ?= debug
-include local.mk

.PHONY: all debug release test clean
all: debug

debug:
	@$(MAKE) --no-print-directory MODE=debug dist
release:
	@$(MAKE) --no-print-directory MODE=release dist
test:
	@$(MAKE) --no-print-directory MODE=debug check
clean:
	rm -rf build dist

ifneq ($(filter dist libs check unit format lint,$(MAKECMDGOALS)),)
include mk/build.mk
endif
