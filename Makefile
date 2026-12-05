CC ?= cc
CXX ?= c++
PYTHON ?= python3
BUILD ?= build
CFLAGS ?= -O2 -Wall -Wextra -Werror -pedantic
CXXFLAGS ?= -O2 -Wall -Wextra -Werror -pedantic
PRESETS_C ?= $(BUILD)/presets.c
CLIP_BRIDGE ?= ../mpc-clip-bridge-public
PRESETS := $(sort $(wildcard grooves/*.json))

.PHONY: all test bridge-client test-bridge mpc-armv7 mpc-aarch64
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

$(BUILD)/groove: src/cli.cpp src/bridge.cpp src/bridge.hpp src/groove.h third_party/nlohmann/json.hpp $(BUILD)/groove.o $(BUILD)/presets.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -Ithird_party src/cli.cpp src/bridge.cpp $(BUILD)/groove.o $(BUILD)/presets.o $(LDFLAGS) -o $@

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

test: all $(BUILD)/test_engine $(TEST_BRIDGE)
	$(BUILD)/test_engine
	$(PYTHON) tests/test_extract.py $(BUILD)/groove-extract $(BUILD)
ifeq ($(TEST_BRIDGE),)
	$(PYTHON) tests/test_cli.py $(BUILD)/groove
endif

mpc-armv7: $(PRESETS_C)
	docker run --rm --platform linux/arm/v7 -v "$(CURDIR):/src" -w /src arm32v7/gcc:11-bullseye \
		make BUILD=build/armv7 PRESETS_C=$(PRESETS_C) LDFLAGS=-static build/armv7/groove

mpc-aarch64: $(PRESETS_C)
	docker run --rm --platform linux/arm64 -v "$(CURDIR):/src" -w /src arm64v8/gcc:12-bookworm \
		make BUILD=build/aarch64 PRESETS_C=$(PRESETS_C) LDFLAGS=-static build/aarch64/groove
