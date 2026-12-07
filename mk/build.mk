# The build of one mode (MODE = debug or release), included by the top
# Makefile. Layout:
#
#   build/<mode>/<lib>/       objects, generated headers, the library
#   build/<mode>/pkgconfig/   .pc files FFmpeg's configure reads
#   build/<mode>/bin/         every program, tests included
#   dist/<mode>/              the finished programs only
#
# Sub-builds (FFmpeg's configure, CMake) are configured again only when
# their arguments change; their own make rebuilds only what changed.

ifeq ($(filter $(MODE),debug release),)
$(error MODE must be debug or release, not '$(MODE)')
endif

.SUFFIXES:

ROOT  := $(abspath .)
LIBS  := $(ROOT)/libs
BUILD := $(ROOT)/build/$(MODE)
DIST  := $(ROOT)/dist/$(MODE)
PC    := $(BUILD)/pkgconfig
JOBS  ?= $(shell nproc 2>/dev/null || echo 4)

CC  ?= cc
CXX ?= c++
AR  ?= ar

RTK_VERSION := 0.1.0

# Libraries from libs/: optimised, no warnings (not our code).
ifeq ($(MODE),debug)
LIB_CFLAGS := -O1 -g
else
LIB_CFLAGS := -O2
endif
LIB_CFLAGS += -fPIC -w

# Our code: C++23, warnings are errors. The debug build carries the address
# and undefined-behaviour sanitizers.
OUR_WARN := -Wall -Wextra -Wconversion -Wshadow -Wnon-virtual-dtor -Werror
ifeq ($(MODE),debug)
OUR_OPT  := -O0 -g -fno-omit-frame-pointer
SANITIZE := -fsanitize=address,undefined
else
OUR_OPT  := -O2
SANITIZE :=
endif
# -ffp-contract=off: a multiply and an add are never fused into one step, so
# float arithmetic gives the same bits whatever CPU the build targets.
OUR_CXXFLAGS := -std=c++23 -fPIC -ffp-contract=off $(OUR_OPT) $(SANITIZE) $(OUR_WARN) -I$(ROOT)/src \
                -DRTK_VERSION='"$(RTK_VERSION)"'

# A file holding the arguments a sub-build was configured with; rewritten
# (so newer) only when they change.
define args_stamp
$(shell mkdir -p $(dir $(1)) && if [ "$$(cat '$(1)' 2>/dev/null)" != '$(2)' ]; then printf '%s' '$(2)' > '$(1)'; fi)
endef

# Every file of a source tree (prerequisites of a sub-build that cannot
# tell by itself whether its sources changed).
src_files = $(shell find $(1) -type f ! -path '*/.git/*')

# $(call our_module,name,extra compile flags,extra prerequisites[,source folder]):
# src/<name>/*.cpp (or the source folder given, under src/) compiled into
# build/<mode>/lib/librtk-<name>.a. What a module may include is decided by
# the flags given here (its include path).
define our_module
$(1)_SRC  := $(ROOT)/src/$(if $(4),$(4),$(1))
$(1)_OBJS := $$(patsubst $$($(1)_SRC)/%.cpp,$(BUILD)/$(1)/%.o,$$(wildcard $$($(1)_SRC)/*.cpp)) $$($(1)_EXTRA)
$(1)_LIB  := $(BUILD)/lib/librtk-$(1).a
$(BUILD)/$(1)/%.o: $$($(1)_SRC)/%.cpp $(3)
	@mkdir -p $$(dir $$@)
	$$(CXX) $$(OUR_CXXFLAGS) $(2) -MMD -MP -c $$< -o $$@
$$($(1)_LIB): $$($(1)_OBJS)
	@mkdir -p $(BUILD)/lib
	@rm -f $$@
	$$(AR) rcs $$@ $$($(1)_OBJS)
-include $$($(1)_OBJS:.o=.d)
endef

.PHONY: dist libs
DIST_PROGRAMS := $(DIST)/rtk $(DIST)/remux-toolkit $(DIST)/ffmpeg $(DIST)/ffprobe
libs: $(BUILD)/ffmpeg/.installed

include mk/zlib.mk
include mk/expat.mk
include mk/ffmpeg.mk
include mk/chromaprint.mk
include mk/discparse.mk
include mk/soxr.mk
include mk/torch.mk
include mk/modules.mk
include mk/gpu.mk
include mk/gui.mk
include mk/test.mk
include mk/check.mk

dist: $(DIST_PROGRAMS)

$(DIST)/%: $(BUILD)/bin/%
	@mkdir -p $(DIST)
	cp -f $< $@
