# zlib 1.4 (libs/zlib): compiled directly into a static library. FFmpeg links
# it (compressed Matroska tracks, PNG); our own code uses its CRC-32. Its zconf.h is used as released; HAVE_UNISTD_H / HAVE_STDARG_H are what
# its configure finds on Linux.

ZLIB_SRC   := $(LIBS)/zlib
ZLIB_DIR   := $(BUILD)/zlib
ZLIB_FILES := adler32.c compress.c crc32.c deflate.c gzclose.c gzlib.c gzread.c gzwrite.c infback.c inffast.c \
              inflate.c inftrees.c trees.c uncompr.c zutil.c
ZLIB_OBJS  := $(patsubst %.c,$(ZLIB_DIR)/obj/%.o,$(ZLIB_FILES))
ZLIB_LIB   := $(ZLIB_DIR)/libz.a
ZLIB_VERSION := 1.4

$(ZLIB_DIR)/obj/%.o: $(ZLIB_SRC)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(LIB_CFLAGS) -std=c17 -D_DEFAULT_SOURCE -DHAVE_UNISTD_H -DHAVE_STDARG_H -I$(ZLIB_SRC) -MMD -MP -c $< -o $@

$(ZLIB_LIB): $(ZLIB_OBJS)
	@rm -f $@
	$(AR) rcs $@ $^

# what FFmpeg's configure reads to find it
$(PC)/zlib.pc: mk/zlib.mk
	@mkdir -p $(PC)
	printf 'Name: zlib\nDescription: zlib (ours)\nVersion: $(ZLIB_VERSION)\nLibs: -L$(ZLIB_DIR) -lz\nCflags: -I$(ZLIB_SRC)\n' > $@

-include $(ZLIB_OBJS:.o=.d)
