# Our modules (src/<name>/ -> librtk-<name>.a) and the command line, bottom
# to top. Dependencies point down only; what each module may include is set
# by the include paths given here:
#
#   base    libc, the C++ library, tomlc17 (a tool's settings file), expat
#           (XML), zlib: errors, the log, running programs, the app's folders
#   media   base: where our ffmpeg and ffprobe are, and the installed
#           MKVToolNix programs. When a tool needs FFmpeg's libraries linked
#           in, this is the module that gets FFmpeg's include path, and no other.
#   app     base: the list of tools (what is ported, what is not)
#   cli     everything above, JSON for --json
#
#   tools   base, media: a tool's own code, src/tools/<id>/ (no Qt in it), one
#           module a tool, listed in TOOL_LIBS. A tool includes no other
#           tool's headers. Its page in the window is src/gui/tools/<id>/.

JSON_INC := -isystem $(LIBS)/json

# ---- base ----
base_EXTRA := $(BUILD)/base/tomlc17.o $(EXPAT_OBJS)
$(BUILD)/base/tomlc17.o: $(LIBS)/tomlc17/tomlc17.c
	@mkdir -p $(dir $@)
	$(CC) $(LIB_CFLAGS) -std=c17 -c $< -o $@
$(eval $(call our_module,base,-isystem $(LIBS)/tomlc17 $(EXPAT_INC) -isystem $(ZLIB_SRC),))

# ---- media ----
# (Chromaprint: audio fingerprints, src/media/chromaprint.cpp; its objects go in this library)
media_EXTRA := $(CHROMAPRINT_OBJS)
# (-isystem FFmpeg: src/media/fft.cpp, the one file of ours that includes an FFmpeg header)
$(eval $(call our_module,media,$(CHROMAPRINT_INC) $(SOXR_INC) $(JSON_INC) -isystem $(FFMPEG)/include,$(BUILD)/ffmpeg/.installed))

# ---- app ----
$(eval $(call our_module,app,,))

# ---- the tools: src/tools/<id>/ ----
$(eval $(call our_module,crc_tool,-isystem $(ZLIB_SRC),,tools/crc_tool))
$(eval $(call our_module,tmm_cleaner,,,tools/tmm_cleaner))
$(eval $(call our_module,mkv_lossless_keeper,$(JSON_INC),,tools/mkv_lossless_keeper))
$(eval $(call our_module,mkv_splitter,$(JSON_INC),,tools/mkv_splitter))
$(eval $(call our_module,media_comparator,$(JSON_INC),,tools/media_comparator))
$(eval $(call our_module,video_renamer,$(JSON_INC),,tools/video_renamer))
# (libs/discparse: Disc-Remuxer's frame cutter; this tool is the only one that includes its header)
$(eval $(call our_module,segment_replacer,$(JSON_INC) $(DISCPARSE_INC),,tools/segment_replacer))
$(eval $(call our_module,audio_comparison_analysis,$(JSON_INC),,tools/audio_comparison_analysis))
TOOL_LIBS := $(crc_tool_LIB) $(tmm_cleaner_LIB) $(mkv_lossless_keeper_LIB) $(mkv_splitter_LIB) $(media_comparator_LIB) $(video_renamer_LIB) $(segment_replacer_LIB) $(audio_comparison_analysis_LIB)

# ---- cli: the rtk program ----
$(eval $(call our_module,cli,$(JSON_INC),))

OUR_LIBS := $(TOOL_LIBS) $(app_LIB) $(media_LIB) $(base_LIB) $(DISCPARSE_LIB) $(SOXR_LIB)

# -rdynamic keeps our function names in the program, so the crash handler's
# call stack (src/base/crash.cpp) names them even in a stripped release build.
# What of FFmpeg our programs link: libavutil (Chromaprint's FFT).
FFMPEG_LINK = $$($(FFMPEG_PC) pkg-config --static --libs libavutil)

$(BUILD)/bin/rtk: $(cli_OBJS) $(OUR_LIBS) $(BUILD)/ffmpeg/.installed
	@mkdir -p $(BUILD)/bin
	$(CXX) $(SANITIZE) -rdynamic -o $@ $(cli_OBJS) $(OUR_LIBS) $(FFMPEG_LINK) $(ZLIB_LIB) -lpthread
ifeq ($(MODE),release)
	strip $@
endif
$(BUILD)/bin/rtk: $(ZLIB_LIB)
