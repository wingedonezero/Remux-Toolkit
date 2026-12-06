# Chromaprint 1.6.2 (libs/chromaprint): audio fingerprints, for the renamer's
# Chromaprint mode. Its library sources are compiled directly (what its own
# src/CMakeLists.txt lists, without its fpcalc program and tests), with its
# own resampler (src/avresample) and FFmpeg's FFT (libavutil's av_tx, the
# backend the packaged fpcalc is built with, so a fingerprint here is the
# packaged fpcalc's). The configuration header is written here. Only
# src/media includes its header (src/media/chromaprint.cpp).

CHROMAPRINT_SRC := $(LIBS)/chromaprint/src
CHROMAPRINT_DIR := $(BUILD)/chromaprint
CHROMAPRINT_CPP := audio_processor.cpp chroma.cpp chroma_resampler.cpp chroma_filter.cpp spectrum.cpp fft.cpp \
  fingerprinter.cpp image_builder.cpp simhash.cpp silence_remover.cpp fingerprint_calculator.cpp \
  fingerprint_compressor.cpp fingerprint_decompressor.cpp fingerprinter_configuration.cpp fingerprint_matcher.cpp \
  utils/base64.cpp chromaprint.cpp fft_lib_avtx.cpp
CHROMAPRINT_OBJS := $(patsubst %.cpp,$(CHROMAPRINT_DIR)/%.o,$(CHROMAPRINT_CPP)) $(CHROMAPRINT_DIR)/avresample/resample2.o
CHROMAPRINT_INC  := -isystem $(CHROMAPRINT_SRC) -DCHROMAPRINT_NODLL
CHROMAPRINT_FLAGS := $(LIB_CFLAGS) -DHAVE_CONFIG_H -DCHROMAPRINT_NODLL -D_USE_MATH_DEFINES -I$(CHROMAPRINT_DIR)/gen \
  -I$(CHROMAPRINT_SRC) -isystem $(FFMPEG)/include

$(CHROMAPRINT_DIR)/gen/config.h: mk/chromaprint.mk
	@mkdir -p $(dir $@)
	printf '%s\n' '#define HAVE_ROUND 1' '#define HAVE_LRINTF 1' '#define USE_INTERNAL_AVRESAMPLE 1' '#define USE_AVTX 1' > $@

$(CHROMAPRINT_DIR)/%.o: $(CHROMAPRINT_SRC)/%.cpp $(CHROMAPRINT_DIR)/gen/config.h $(BUILD)/ffmpeg/.installed
	@mkdir -p $(dir $@)
	$(CXX) $(CHROMAPRINT_FLAGS) -std=c++17 -MMD -MP -c $< -o $@
$(CHROMAPRINT_DIR)/%.o: $(CHROMAPRINT_SRC)/%.c $(CHROMAPRINT_DIR)/gen/config.h
	@mkdir -p $(dir $@)
	$(CC) $(CHROMAPRINT_FLAGS) -std=gnu17 -MMD -MP -c $< -o $@

-include $(CHROMAPRINT_OBJS:.o=.d)
