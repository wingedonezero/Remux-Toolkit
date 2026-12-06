# remux-toolkit (src/gui, Qt 6 Widgets): the window, linked with the same
# modules as the command line. Qt is the host's (Qt 6 Widgets development
# files); everything else is ours. Built by CMake (for Qt's moc), driven from
# here.

GUI_SRC  := $(ROOT)/src/gui
GUI_DIR  := $(BUILD)/gui
ifeq ($(MODE),release)
GUI_TYPE := Release
else
GUI_TYPE := Debug
endif
gui_empty :=
gui_space := $(gui_empty) $(gui_empty)
GUI_LIBS := $(subst $(gui_space),;,$(strip $(OUR_LIBS) $(ZLIB_LIB)))
GUI_ARGS := -DCMAKE_BUILD_TYPE=$(GUI_TYPE) -DOUR_LIBS="$(GUI_LIBS)" -DSRC_INCLUDE=$(ROOT)/src \
            -DRTK_VERSION=$(RTK_VERSION) -DSANITIZE="$(SANITIZE)" -DFFMPEG_PKGCONFIG=$(FFMPEG)/lib/pkgconfig:$(PC)
$(call args_stamp,$(GUI_DIR)/args,$(GUI_ARGS))

$(GUI_DIR)/build/Makefile: $(GUI_DIR)/args $(GUI_SRC)/CMakeLists.txt $(BUILD)/ffmpeg/.installed
	@mkdir -p $(GUI_DIR)/build
	cd $(GUI_DIR)/build && cmake $(GUI_SRC) $(GUI_ARGS) >/dev/null
	touch $@

$(BUILD)/bin/remux-toolkit: $(GUI_DIR)/build/Makefile $(OUR_LIBS) $(ZLIB_LIB) $(call src_files,$(GUI_SRC)) \
                            $(wildcard $(ROOT)/src/base/*.h $(ROOT)/src/app/*.h $(ROOT)/src/media/*.h $(ROOT)/src/tools/*/*.h)
	$(MAKE) -C $(GUI_DIR)/build -j$(JOBS) remux-toolkit
	@mkdir -p $(BUILD)/bin
	cp -f $(GUI_DIR)/build/remux-toolkit $@
ifeq ($(MODE),release)
	strip $@
endif
