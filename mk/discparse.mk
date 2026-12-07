# libs/discparse: the frame cutters of the maintainer's Disc-Remuxer (its
# src/parse, with the few files of its src/base they use): how a codec's
# stream is cut into frames, and which of an H.264 / HEVC stream's frames are
# key frames. Compiled as it is there (C, GNU C17) into one library. The
# Segment Replacer cuts the video with it (src/tools/segment_replacer), the
# only code of ours that includes its header (parse/split.h).

DISCPARSE_SRC  := $(LIBS)/discparse
DISCPARSE_DIR  := $(BUILD)/discparse
DISCPARSE_C    := $(wildcard $(DISCPARSE_SRC)/parse/*.c) $(wildcard $(DISCPARSE_SRC)/base/*.c)
DISCPARSE_OBJS := $(patsubst $(DISCPARSE_SRC)/%.c,$(DISCPARSE_DIR)/%.o,$(DISCPARSE_C))
DISCPARSE_LIB  := $(DISCPARSE_DIR)/libdiscparse.a
DISCPARSE_INC  := -isystem $(DISCPARSE_SRC)

$(DISCPARSE_DIR)/%.o: $(DISCPARSE_SRC)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(LIB_CFLAGS) -std=gnu17 -I$(DISCPARSE_SRC) -MMD -MP -c $< -o $@

$(DISCPARSE_LIB): $(DISCPARSE_OBJS)
	@rm -f $@
	$(AR) rcs $@ $^

-include $(DISCPARSE_OBJS:.o=.d)
