# SoXR 0.1.3 (libs/soxr): the SoX resampler. Audio Comparison Analysis brings
# every file to one sample rate with it, as the Python tool does through the
# soxr package. Its own CMake build, static: the library alone, without OpenMP
# (one thread, and no libgomp to link), its libsamplerate-like interface, its
# tests or its examples. Only src/media/resample.cpp includes its header.

SOXR_LIB := $(BUILD)/soxr/install/lib/libsoxr.a
SOXR_INC := -isystem $(LIBS)/soxr/src

$(SOXR_LIB): mk/soxr.mk
	@mkdir -p $(BUILD)/soxr/build
	cd $(BUILD)/soxr/build && cmake -S $(LIBS)/soxr -B . -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
	    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_TESTS=OFF \
	    -DBUILD_EXAMPLES=OFF -DWITH_OPENMP=OFF -DWITH_LSR_BINDINGS=OFF -DCMAKE_INSTALL_PREFIX=$(BUILD)/soxr/install \
	    -DCMAKE_INSTALL_LIBDIR=lib > $(BUILD)/soxr/configure.log 2>&1 || { tail -30 $(BUILD)/soxr/configure.log; exit 1; }
	$(MAKE) -C $(BUILD)/soxr/build install > $(BUILD)/soxr/build.log 2>&1 || { tail -40 $(BUILD)/soxr/build.log; exit 1; }
	touch $@
