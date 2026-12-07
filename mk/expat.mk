# expat 2.11.0 (libs/expat): the XML parser, for chapter files (what
# mkvextract writes of a file's chapters). It is the parser Python's own XML
# reading is built on, so a file reads here as it does in the Python app. Its
# four library sources and the two that fetch random bytes on Linux are
# compiled directly, into the base library. Its configuration header is
# written here with what its configure finds on Linux (the one in the
# release's top folder is the release machine's and is not used). src/base is
# the only module that includes its header (src/base/xml.cpp).

EXPAT_SRC   := $(LIBS)/expat/lib
EXPAT_GEN   := $(BUILD)/expat/gen
EXPAT_FILES := xcs.c xmlparse.c xmltok.c xmlrole.c random_getrandom.c random_dev_urandom.c
EXPAT_OBJS  := $(patsubst %.c,$(BUILD)/expat/%.o,$(EXPAT_FILES))
EXPAT_INC   := -isystem $(EXPAT_SRC) -DXML_STATIC

# XML_GE, XML_DTD, XML_NS: entities, DTDs and namespaces, as every packaged
# expat has them. Random bytes (for its hash tables) from getrandom(), or
# /dev/urandom when the kernel has none.
$(EXPAT_GEN)/expat_config.h: mk/expat.mk
	@mkdir -p $(dir $@)
	printf '%s\n' '#ifndef EXPAT_CONFIG_H' '#define EXPAT_CONFIG_H 1' '#define BYTEORDER 1234' '#define HAVE_FCNTL_H 1' \
	    '#define HAVE_GETPAGESIZE 1' '#define HAVE_GETRANDOM 1' '#define HAVE_SYSCALL_GETRANDOM 1' '#define HAVE_INTTYPES_H 1' \
	    '#define HAVE_MMAP 1' '#define HAVE_STDINT_H 1' '#define HAVE_STDIO_H 1' '#define HAVE_STDLIB_H 1' '#define HAVE_STRINGS_H 1' \
	    '#define HAVE_STRING_H 1' '#define HAVE_SYS_PARAM_H 1' '#define HAVE_SYS_STAT_H 1' '#define HAVE_SYS_TYPES_H 1' \
	    '#define HAVE_UNISTD_H 1' '#define STDC_HEADERS 1' '#define PACKAGE_VERSION "2.11.0"' '#define VERSION "2.11.0"' \
	    '#define XML_CONTEXT_BYTES 1024' '#define XML_DEV_URANDOM 1' '#define XML_DTD 1' '#define XML_GE 1' '#define XML_NS 1' \
	    '#endif' > $@

$(BUILD)/expat/%.o: $(EXPAT_SRC)/%.c $(EXPAT_GEN)/expat_config.h
	@mkdir -p $(dir $@)
	$(CC) $(LIB_CFLAGS) -std=c17 -D_DEFAULT_SOURCE -DXML_STATIC -I$(EXPAT_GEN) -I$(EXPAT_SRC) -MMD -MP -c $< -o $@

-include $(EXPAT_OBJS:.o=.d)
