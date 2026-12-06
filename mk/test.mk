# The tests (tests/, pytest). They drive the finished programs: rtk with
# --json, and rtk-unit, a small program of checks on code that has no command
# of its own to go through (a tool's settings file, the folders).
#
#   build/venv/                the venv with the test tools (one for both modes)
#   build/<mode>/bin/rtk-unit  the unit checks (not copied to dist/)
#
# PY=<python> uses an existing interpreter that has pytest instead of the venv.

VENV := $(ROOT)/build/venv
PY   ?= $(VENV)/bin/python
PY_READY := $(if $(filter $(VENV)/bin/python,$(PY)),$(VENV)/.installed)

$(VENV)/.installed: $(ROOT)/tests/requirements.txt
	python3 -m venv $(VENV)
	$(VENV)/bin/pip install -q -r $<
	touch $@

UNIT_OBJS := $(patsubst $(ROOT)/tests/unit/%.cpp,$(BUILD)/unit/%.o,$(wildcard $(ROOT)/tests/unit/*.cpp))

$(BUILD)/unit/%.o: $(ROOT)/tests/unit/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(OUR_CXXFLAGS) -I$(ROOT)/tests/unit $(JSON_INC) -MMD -MP -c $< -o $@

$(BUILD)/bin/rtk-unit: $(UNIT_OBJS) $(OUR_LIBS) $(ZLIB_LIB) $(BUILD)/ffmpeg/.installed
	@mkdir -p $(BUILD)/bin
	$(CXX) $(SANITIZE) -o $@ $(UNIT_OBJS) $(OUR_LIBS) $(FFMPEG_LINK) $(ZLIB_LIB) -lpthread

.PHONY: check unit
unit: $(BUILD)/bin/rtk-unit
check: dist $(BUILD)/bin/rtk-unit $(PY_READY)
	cd $(ROOT) && RTK_MODE=$(MODE) $(PY) -m pytest tests $(PYTEST_ARGS)

-include $(UNIT_OBJS:.o=.d)
