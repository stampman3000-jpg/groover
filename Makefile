CC ?= cc
CXX ?= c++
PYTHON ?= python3
BUILD ?= build
CFLAGS ?= -O2 -Wall -Wextra -Werror -pedantic
CXXFLAGS ?= -O2 -Wall -Wextra -Werror -pedantic
PRESETS_C ?= $(BUILD)/presets.c
CLIP_BRIDGE ?= ../mpc-clip-bridge-public
OPEN_MPC ?= ../open-mpc
VST_BUILD := vst/build
PLUGIN_BUILD ?= $(BUILD)/plugin
PRESETS := $(sort $(wildcard grooves/*.json))
EDIT_SOURCES := src/bridge.cpp src/edits.cpp src/templates.cpp
EDIT_HEADERS := src/bridge.hpp src/edits.hpp src/templates.hpp src/user_import.hpp src/json_io.hpp src/groove.h third_party/nlohmann/json.hpp

ifeq ($(shell uname -s),Darwin)
PLUGIN_LIB ?= $(PLUGIN_BUILD)/groover.dylib
PLUGIN_LINK := -dynamiclib
PLUGIN_LIBS := -lz -lm
else
PLUGIN_LIB ?= $(PLUGIN_BUILD)/groover.so
PLUGIN_LINK := -shared -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL -Wl,--no-undefined
PLUGIN_LIBS := -ldl -lz -lm
endif

PLUGIN_OBJECTS := $(patsubst src/%.cpp,$(PLUGIN_BUILD)/%.o,src/plugin.cpp src/user_import.cpp $(EDIT_SOURCES)) \
	$(PLUGIN_BUILD)/groove.o $(PLUGIN_BUILD)/presets.o $(PLUGIN_BUILD)/vst2_wrap.o
PLUGIN_FLAGS := -O2 -fPIC -fvisibility=hidden -pthread $(TARGET_FLAGS)

.PHONY: all test bridge-client test-bridge mpc-armv7 mpc-aarch64 plugin plugin-test plugin-skin candidate droplet droplet-test
all: $(BUILD)/groove $(BUILD)/groove-extract

$(BUILD):
	mkdir -p $@

$(PRESETS_C): tools/build_presets.py $(PRESETS) | $(BUILD)
	$(PYTHON) tools/build_presets.py $(PRESETS) > $@.tmp
	mv $@.tmp $@

$(BUILD)/presets.o: $(PRESETS_C) src/groove.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Isrc -c $< -o $@

$(BUILD)/groove.o: src/groove.c src/groove.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@

$(BUILD)/groove: src/cli.cpp $(EDIT_SOURCES) $(EDIT_HEADERS) $(BUILD)/groove.o $(BUILD)/presets.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -Ithird_party src/cli.cpp $(EDIT_SOURCES) $(BUILD)/groove.o $(BUILD)/presets.o $(LDFLAGS) -o $@

$(BUILD)/groove-extract: src/groove_extract.py | $(BUILD)
	cp $< $@
	chmod +x $@

$(BUILD)/test_engine: tests/test_engine.c $(BUILD)/groove.o $(BUILD)/presets.o | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Isrc $^ $(LDFLAGS) -o $@

$(BUILD)/mpc-clip-ctl: $(CLIP_BRIDGE)/src/cli.c $(CLIP_BRIDGE)/src/proto.h | $(BUILD)
	$(CC) -O2 -Wall -Wextra -std=gnu11 $< -o $@

$(BUILD)/test_bridge_proto: $(CLIP_BRIDGE)/test/test_proto.c $(CLIP_BRIDGE)/src/proto.c $(CLIP_BRIDGE)/src/proto.h | $(BUILD)
	$(CC) -O2 -Wall -Wextra -Werror -std=gnu11 $(filter %.c,$^) -o $@

bridge-client: $(BUILD)/mpc-clip-ctl

test-bridge: $(BUILD)/groove $(BUILD)/mpc-clip-ctl $(BUILD)/test_bridge_proto
	$(BUILD)/test_bridge_proto
	GROOVE_TEST_CLIENT="$(abspath $(BUILD)/mpc-clip-ctl)" $(PYTHON) tests/test_cli.py $(BUILD)/groove

ifneq ($(wildcard $(CLIP_BRIDGE)/src/cli.c),)
TEST_BRIDGE := test-bridge
else
TEST_BRIDGE :=
endif

test: all $(BUILD)/test_engine $(TEST_BRIDGE) plugin-test
	$(BUILD)/test_engine
	$(PYTHON) tests/test_extract.py $(BUILD)/groove-extract $(BUILD)
	$(PYTHON) tests/test_library.py
	$(PYTHON) tests/test_gmd.py
ifeq ($(TEST_BRIDGE),)
	$(PYTHON) tests/test_cli.py $(BUILD)/groove
endif

$(VST_BUILD)/params.h: vst/vst.json vst/params.json vst/layout.conf $(OPEN_MPC)/tools/gen_vst.py
	PYTHONDONTWRITEBYTECODE=1 $(PYTHON) "$(OPEN_MPC)/tools/gen_vst.py" vst/vst.json --params-h

$(VST_BUILD)/vst2_wrap.c: tools/prepare_wrapper.py $(OPEN_MPC)/wrapper/vst2_wrap.c | $(VST_BUILD)/params.h
	$(PYTHON) tools/prepare_wrapper.py "$(OPEN_MPC)/wrapper/vst2_wrap.c" $@

$(VST_BUILD)/shadow_art: $(OPEN_MPC)/tools/shadow_art.c | $(VST_BUILD)/params.h
	$(CC) -O2 -I"$(OPEN_MPC)/tools/vendor/force-shadow/tools" $< -lm -o $@

plugin-skin: $(VST_BUILD)/shadow_art
	PYTHONDONTWRITEBYTECODE=1 OPEN_MPC="$(abspath $(OPEN_MPC))" SKIN_PREVIEW="$(abspath $(VST_BUILD)/preview)" $(PYTHON) "$(OPEN_MPC)/tools/gen_vst.py" vst/vst.json

$(PLUGIN_BUILD):
	mkdir -p $@

$(PLUGIN_BUILD)/vst2_wrap.o: $(VST_BUILD)/vst2_wrap.c $(VST_BUILD)/params.h | $(PLUGIN_BUILD)
	$(CC) $(PLUGIN_FLAGS) -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -std=gnu11 \
		-I$(VST_BUILD) -I"$(OPEN_MPC)/wrapper" -c $< -o $@

$(PLUGIN_BUILD)/%.o: src/%.cpp $(EDIT_HEADERS) | $(PLUGIN_BUILD)
	$(CXX) $(PLUGIN_FLAGS) $(CXXFLAGS) -std=c++17 -Ithird_party -I"$(OPEN_MPC)/wrapper" -c $< -o $@

$(PLUGIN_BUILD)/groove.o: src/groove.c src/groove.h | $(PLUGIN_BUILD)
	$(CC) $(PLUGIN_FLAGS) $(CFLAGS) -std=c11 -Isrc -c $< -o $@

$(PLUGIN_BUILD)/presets.o: $(PRESETS_C) src/groove.h | $(PLUGIN_BUILD)
	$(CC) $(PLUGIN_FLAGS) $(CFLAGS) -std=c11 -Isrc -c $< -o $@

$(PLUGIN_LIB): $(PLUGIN_OBJECTS)
	$(CXX) $(PLUGIN_FLAGS) $(PLUGIN_LINK) $^ $(PLUGIN_LIBS) -o $@

plugin: $(PLUGIN_LIB)

plugin-test: plugin
	$(PYTHON) tests/test_plugin.py $(PLUGIN_LIB)

mpc-armv7: $(PRESETS_C) plugin-skin $(VST_BUILD)/vst2_wrap.c
	docker run --rm --network none --platform linux/arm/v7 -v "$(CURDIR):/src" \
		-v "$(abspath $(OPEN_MPC)):/sdk:ro" -w /src arm32v7/gcc:11-bullseye \
		make -j3 OPEN_MPC=/sdk BUILD=build/armv7 PRESETS_C=$(PRESETS_C) LDFLAGS=-static \
		TARGET_FLAGS='-march=armv7-a -mtune=cortex-a17 -mfpu=neon-vfpv4 -mfloat-abi=hard' build/armv7/groove plugin

mpc-aarch64: $(PRESETS_C) plugin-skin $(VST_BUILD)/vst2_wrap.c
	docker run --rm --network none --platform linux/arm64 -v "$(CURDIR):/src" \
		-v "$(abspath $(OPEN_MPC)):/sdk:ro" -w /src arm64v8/gcc:12-bookworm \
		make -j3 OPEN_MPC=/sdk BUILD=build/aarch64 PRESETS_C=$(PRESETS_C) LDFLAGS=-static \
		TARGET_FLAGS='-march=armv8-a -mtune=cortex-a55' build/aarch64/groove plugin

candidate: mpc-armv7 mpc-aarch64
	$(PYTHON) tools/package_candidate.py

droplet: | $(BUILD)
	mkdir -p "$(BUILD)/Groover Extract.app/Contents/MacOS" "$(BUILD)/Groover Extract.app/Contents/Resources"
	cp tools/GrooveExtract-Info.plist "$(BUILD)/Groover Extract.app/Contents/Info.plist"
	swiftc -O -parse-as-library -module-cache-path "$(BUILD)/swift-cache" tools/GrooveExtract.swift \
		-o "$(BUILD)/Groover Extract.app/Contents/MacOS/GrooverExtract"
	cp src/groove_extract.py "$(BUILD)/Groover Extract.app/Contents/Resources/groove_extract.py"
	codesign --force --sign - "$(BUILD)/Groover Extract.app"

droplet-test: droplet
	$(PYTHON) tests/test_droplet.py "$(BUILD)/Groover Extract.app"
	codesign --verify --deep --strict "$(BUILD)/Groover Extract.app"
