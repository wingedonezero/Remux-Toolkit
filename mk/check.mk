# Formatting and lint for our own sources (never libs/).
#
#   make format   clang-format -i, style from .clang-format
#   make lint     clang-tidy, checks from .clang-tidy, with each module's
#                 compile flags

OUR_SOURCES := $(shell find $(ROOT)/src $(ROOT)/tests/unit \( -name '*.cpp' -o -name '*.h' \) 2>/dev/null)
TIDY_BASE   := -std=c++23 -I$(ROOT)/src -DRTK_VERSION='"$(RTK_VERSION)"' $(JSON_INC)

.PHONY: format lint
format:
	clang-format -i $(OUR_SOURCES)

lint:
	clang-tidy --quiet $(wildcard $(ROOT)/src/base/*.cpp) -- $(TIDY_BASE) -isystem $(LIBS)/tomlc17 $(EXPAT_INC)
	clang-tidy --quiet $(wildcard $(ROOT)/src/media/*.cpp $(ROOT)/src/app/*.cpp $(ROOT)/src/cli/*.cpp $(ROOT)/src/tools/*/*.cpp) -- $(TIDY_BASE) -isystem $(ZLIB_SRC)
