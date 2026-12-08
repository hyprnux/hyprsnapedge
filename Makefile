# hyprsnapedge: everything is built under $(BUILD), never next to the sources.
#   make                  the plugin, $(BUILD)/hyprsnapedge.so
#   make check            the identity rule and the zone band rules (no Hyprland, no display)

BUILD ?= build
CXX ?= g++

# PREFIX_MAP: -ffile-prefix-map options from the packager, so the debug info does not keep the
# build machine's paths.
CXXFLAGS = -fPIC -O2 -g -std=c++23 -Wall -Wextra $(PREFIX_MAP)
# Without it g++ marks statics STB_GNU_UNIQUE and the library is never really unloaded: a reload
# would keep the old code.
ifeq ($(notdir $(basename $(CXX))),g++)
	CXXFLAGS += --no-gnu-unique
endif

# Shown by `hyprctl plugin list`. Release builds pass HYPRSNAPEDGE_VERSION; other builds
# describe their own checkout (never an enclosing repository), keeping only characters safe in a
# C string. Changing it needs `make clean`.
ifndef HYPRSNAPEDGE_VERSION
HYPRSNAPEDGE_VERSION := $(shell [ -e .git ] && git describe --tags --dirty 2>/dev/null | sed 's/^v//' | tr -cd 'A-Za-z0-9._+-')
endif
ifeq ($(HYPRSNAPEDGE_VERSION),)
HYPRSNAPEDGE_VERSION := dev
endif
CXXFLAGS += -DHYPRSNAPEDGE_VERSION='"$(HYPRSNAPEDGE_VERSION)"'

HYPRLAND_CFLAGS = $(shell pkg-config --cflags hyprland pixman-1 libdrm)

TARGET = $(BUILD)/hyprsnapedge.so

all: $(TARGET)

$(BUILD):
	@mkdir -p $@

$(BUILD)/plugin.o: src/plugin.cpp src/zone_band.hpp src/hyprland_identity.hpp | $(BUILD)
	$(CXX) -c $(CXXFLAGS) $(HYPRLAND_CFLAGS) -Isrc $< -o $@

# -z now: Hyprland opens a plugin lazily (RTLD_LAZY), so a function this one needs and its Hyprland
# no longer has would only kill Hyprland at the first call. Bound at load, the open fails and
# Hyprland reports it. Every undefined symbol must then resolve at load.
$(TARGET): $(BUILD)/plugin.o
	$(CXX) -shared -Wl,-z,noexecstack -Wl,-z,now $^ -o $@ -ldl

# ── tests ──
# The identity rule and the zone band rules are constexpr, checked by static_assert: building a
# test is running it.
$(BUILD)/test-identity: tests/test_identity.cpp src/hyprland_identity.hpp | $(BUILD)
	$(CXX) -std=c++23 -Wall -Wextra -Isrc tests/test_identity.cpp -o $@

$(BUILD)/test-zone-band: tests/test_zone_band.cpp src/zone_band.hpp | $(BUILD)
	$(CXX) -std=c++23 -Wall -Wextra -Isrc tests/test_zone_band.cpp -o $@

check: $(BUILD)/test-identity $(BUILD)/test-zone-band
	$(BUILD)/test-identity
	$(BUILD)/test-zone-band

clean:
	rm -rf $(BUILD)

.PHONY: all check clean
