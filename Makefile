# CrossPoint Reader port for Amazon Kindle Keyboard (3rd Generation / "Luigi")
#
# Targets:
#   make kindle3  -> build/crosspoint-kindle3       (static ARMv6 ELF binary for Kindle Keyboard 3)
#   make sim      -> build/crosspoint-kindle3-sim   (x86_64 desktop SDL2 600x800 preview build)
#   make package  -> dist/kual-extensions/crosspoint/ + dist/crosspoint-kindle3-kual.tar.gz
#   make clean    -> remove build artifacts

ROOT        := $(CURDIR)
CP          := crosspoint-reader
SIM         := crosspoint-simulator
SDK         := $(CP)/freeink-sdk/libs
DEPS        := deps
HAL         := kindle3-hal
ZIG         := $(ROOT)/toolchain/zig-linux-x86_64-0.14.0/zig

# ---- Include Paths (kindle3-hal FIRST so it cleanly overlays simulator HALs) ----
COMMON_INCLUDES := \
	-I$(HAL) \
	-I$(SIM)/src \
	-I$(CP)/src \
	-I$(CP)/src/activities/settings \
	-I$(DEPS)/ArduinoJson/src \
	-I$(DEPS)/AnimatedGIF/src \
	-I$(SDK)/network/BleKeyboardHost/include \
	-I$(SDK)/network/JsonSax/include \
	-I$(SDK)/network/Opds/include \
	-I$(SDK)/network/SecureNet/include \
	-I$(SDK)/network/CatalogList/include \
	-I$(SDK)/ui/FreeInkUI/include \
	-I$(SDK)/assets/Icons/include \
	-I$(SDK)/assets/ImageToneMapper/include \
	-I$(SDK)/assets/ProgressiveJpeg/include \
	-I$(SDK)/font/FreeInkFont/include \
	-I$(SDK)/font/FreeInkFont/third_party/stb \
	-I$(SDK)/font/FreeInkFont/third_party/freetype/include \
	-I$(SDK)/book/ContentProtection/include \
	-I$(CP)/lib/AsciiText \
	-I$(CP)/lib/BlePageTurner/include \
	-I$(CP)/lib/BmpToBmpConverter \
	-I$(CP)/lib/DeviceSecret \
	-I$(CP)/lib/EpdFont \
	-I$(CP)/lib/Epub \
	-I$(CP)/lib/expat \
	-I$(CP)/lib/FsHelpers \
	-I$(CP)/lib/GfxRenderer \
	-I$(CP)/lib/GifSupport \
	-I$(CP)/lib/GifToBmpConverter \
	-I$(CP)/lib/HttpHeader \
	-I$(CP)/lib/I18n \
	-I$(CP)/lib/InflateReader \
	-I$(CP)/lib/JpegToBmpConverter \
	-I$(CP)/lib/JsonParser \
	-I$(CP)/lib/KOReaderSync \
	-I$(CP)/lib/LibraryIndex \
	-I$(CP)/lib/Logging \
	-I$(CP)/lib/Memory \
	-I$(CP)/lib/MiniBidi \
	-I$(CP)/lib/miniz/src \
	-I$(CP)/lib/OtShaper \
	-I$(CP)/lib/PngToBmpConverter \
	-I$(CP)/lib/Serialization \
	-I$(CP)/lib/TrustedTime \
	-I$(CP)/lib/Txt \
	-I$(CP)/lib/Utf8 \
	-I$(CP)/lib/uzlib/src \
	-I$(CP)/lib/XmlParserUtils \
	-I$(CP)/lib/Xtc \
	-I$(CP)/lib/ZipFile

# ---- Common Preprocessor Defines ----
COMMON_DEFS := \
	-DSIMULATOR \
	-DFREEINK_DEVICE_KINDLE3=1 \
	-DBOARD_HAS_PSRAM=1 \
	-DFREEINK_FONT_ENABLE_AUTOHINT=1 \
	-DARDUINOJSON_ENABLE_ARDUINO_STRING=1 \
	-DCROSSPOINT_SIMULATOR_PROJECT_WEBSERVER \
	-DCROSSPOINT_VERSION=\"2.0.0-kindle3\" \
	-DENABLE_SERIAL_LOG \
	-DLOG_LEVEL=2 \
	-DEINK_DISPLAY_SINGLE_BUFFER_MODE=1 \
	-DMINIZ_NO_ZLIB_COMPATIBLE_NAMES=1 \
	-DXML_GE=0 \
	-DXML_CONTEXT_BYTES=1024 \
	-DUSE_UTF8_LONG_NAMES=1 \
	-DMAX_WIDTH=3072 \
	-DPNG_MAX_BUFFERED_PIXELS=16416 \
	-DDISABLE_FS_H_WARNING=1 \
	-DDESTRUCTOR_CLOSES_FILE=1 \
	-DCONTENT_EXTERNAL_MINIZ=1

COMMON_WARN := -Wno-deprecated-declarations -Wno-narrowing -Wno-unused-parameter -Wno-sign-compare -Wno-date-time

# ---- Source Discovery ----
CP_APP_CPP := $(shell find $(CP)/src -name '*.cpp' \
	! -path '$(CP)/src/network/FirmwareBoardTag.cpp' \
	! -path '$(CP)/src/network/FirmwareFlasher.cpp' \
	! -path '$(CP)/src/network/OtaBootSwitch.cpp' \
	! -path '$(CP)/src/network/OtaUpdater.cpp' \
	! -path '$(CP)/src/platform/S31NimbleMemory.cpp' \
	! -path '$(CP)/src/activities/util/KeyboardEntryActivity.cpp' \
	! -path '$(CP)/src/activities/settings/SettingsActivity.cpp' \
	! -path '$(CP)/src/SdCardFontSystem.cpp' \
	! -path '$(CP)/src/components/UITheme.cpp')

CP_APP_C := $(shell find $(CP)/src -name '*.c' \
	! -path '$(CP)/src/platform/skip_efuse_blk_check.c')

CP_LIB_CPP := $(shell find $(CP)/lib -name '*.cpp' \
	! -path '$(CP)/lib/hal/*' \
	! -path '*/test/*' \
	! -path '$(CP)/lib/Epub/ContentProtection.cpp')

CP_LIB_C := $(shell find $(CP)/lib -name '*.c' \
	! -path '$(CP)/lib/hal/*' \
	! -path '*/test/*' \
	! -path '$(CP)/lib/miniz/third_party/*')

SDK_CPP := $(shell find \
	$(SDK)/network/JsonSax/src \
	$(SDK)/network/Opds/src \
	$(SDK)/network/CatalogList/src \
	$(SDK)/ui/FreeInkUI/src \
	$(SDK)/assets/ImageToneMapper/src \
	$(SDK)/assets/ProgressiveJpeg/src \
	$(SDK)/font/FreeInkFont/src \
	-name '*.cpp' 2>/dev/null)

SDK_C := $(shell find \
	$(SDK)/network/JsonSax/src \
	$(SDK)/network/Opds/src \
	$(SDK)/network/CatalogList/src \
	$(SDK)/ui/FreeInkUI/src \
	$(SDK)/assets/ImageToneMapper/src \
	$(SDK)/assets/ProgressiveJpeg/src \
	$(SDK)/font/FreeInkFont/src \
	-name '*.c' 2>/dev/null)

GIF_CPP := $(shell find $(DEPS)/AnimatedGIF/src -name '*.cpp')
GIF_C   := $(shell find $(DEPS)/AnimatedGIF/src -name '*.c')

# Shared POSIX shims from crosspoint-simulator (no SDL2 dependency)
SIM_SHARED_CPP := \
	$(SIM)/src/CrossPointWebServer.cpp \
	$(SIM)/src/ESP.cpp \
	$(SIM)/src/firmware_link_stubs.cpp \
	$(SIM)/src/HalFrontlight.cpp \
	$(SIM)/src/HalMemory.cpp \
	$(SIM)/src/HalStorage.cpp \
	$(SIM)/src/HalSystem.cpp \
	$(SIM)/src/HalTiltSensor.cpp \
	$(SIM)/src/NetworkClient.cpp \
	$(SIM)/src/qrcode.cpp \
	$(SIM)/src/SimHttpRoutes.cpp \
	$(SIM)/src/SimLog.cpp \
	$(SIM)/src/SimScreenText.cpp \
	$(SIM)/src/simulator_firmware.cpp \
	$(SIM)/src/SimulatorImageDecode.cpp \
	$(SIM)/src/SimulatorLifecycle.cpp \
	$(SIM)/src/simulator_ota.cpp \
	$(SIM)/src/WebServer.cpp \
	$(SIM)/src/WebSocketsServer.cpp

# Kindle Keyboard 3 native HAL sources (einkfb + evdev + luigi_battery + rtc + qwerty)
K3_HAL_CPP := \
	$(HAL)/HalClock_kindle3.cpp \
	$(HAL)/HalDisplay_kindle3.cpp \
	$(HAL)/HalGPIO_kindle3.cpp \
	$(HAL)/HalPowerManager_kindle3.cpp \
	$(HAL)/KeyboardEntryActivity_kindle3.cpp \
	$(HAL)/kindle3_main.cpp

K3_HAL_C := \
	$(HAL)/arm_linux_atomics.c

# Desktop SDL2 preview HAL sources (600x800 Kindle 3 geometry via SDL2)
SIM_HAL_CPP := \
	$(CP)/src/activities/util/KeyboardEntryActivity.cpp \
	$(SIM)/src/HalClock.cpp \
	$(SIM)/src/HalDisplay.cpp \
	$(SIM)/src/HalGPIO.cpp \
	$(SIM)/src/HalPowerManager.cpp \
	$(SIM)/src/simulator_main.cpp

SHARED_CPP := $(CP_APP_CPP) $(CP_LIB_CPP) $(SDK_CPP) $(GIF_CPP) $(SIM_SHARED_CPP) $(HAL)/FirmwareBoardTag_kindle3.cpp $(HAL)/UITheme_kindle3.cpp $(HAL)/SdCardFontSystem_kindle3.cpp $(HAL)/SettingsActivity_kindle3.cpp
SHARED_C   := $(CP_APP_C) $(CP_LIB_C) $(SDK_C) $(GIF_C)

# ---- Target 1: Kindle Keyboard 3 (ARMv5TE arm926ej_s static Linux musl) ----
# NOTE: Kindle 3 runs Linux 2.6.26-rt-lab126 on an ARM1136 r0 (ARMv6 UP, no HWCAP_TLS).
# Its 2.6.26 kernel has a restore_user_regs dummy-strex bug when user space executes
# ldrex/strex across a COW page fault, corrupting user r0. Targeting arm926ej_s
# (ARMv5TE) routes all musl/libc++/C++ atomics through the kernel's __kuser_cmpxchg
# helper (0xffff0fc0), matching Kindle 3's own system binaries with zero ldrex/strex.
K3_BUILD   := build/kindle3
K3_BIN     := build/crosspoint-kindle3
K3_DEBUG   := build/crosspoint-kindle3.debug
K3_CC      := $(ZIG) cc -target arm-linux-musleabi -mcpu=arm926ej_s
K3_CXX     := $(ZIG) c++ -target arm-linux-musleabi -mcpu=arm926ej_s
K3_CFLAGS  := -O2 -DKINDLE3_NATIVE=1 $(COMMON_DEFS) $(COMMON_INCLUDES) $(COMMON_WARN)
K3_CXXFLAGS:= -std=gnu++20 -O2 -DKINDLE3_NATIVE=1 -include $(HAL)/KindleCompat.h $(COMMON_DEFS) $(COMMON_INCLUDES) $(COMMON_WARN)
K3_LDFLAGS := -static -lpthread

K3_OBJS := \
	$(patsubst %.cpp,$(K3_BUILD)/%.o,$(SHARED_CPP) $(K3_HAL_CPP)) \
	$(patsubst %.c,$(K3_BUILD)/%.o,$(SHARED_C) $(K3_HAL_C))

# ---- Target 2: Desktop SDL2 600x800 Simulator ----
SIM_BUILD   := build/sim
SIM_BIN     := build/crosspoint-kindle3-sim
SIM_CC      := gcc
SIM_CXX     := g++
SDL2_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL2_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null)
SIM_CFLAGS  := -O2 $(COMMON_DEFS) $(COMMON_INCLUDES) $(SDL2_CFLAGS) $(COMMON_WARN)
SIM_CXXFLAGS:= -std=gnu++20 -O2 $(COMMON_DEFS) $(COMMON_INCLUDES) $(SDL2_CFLAGS) $(COMMON_WARN)
SIM_LDFLAGS := $(SDL2_LIBS) -lpthread

SIM_OBJS := \
	$(patsubst %.cpp,$(SIM_BUILD)/%.o,$(SHARED_CPP) $(SIM_HAL_CPP)) \
	$(patsubst %.c,$(SIM_BUILD)/%.o,$(SHARED_C))

.PHONY: all kindle3 sim package clean

all: kindle3

kindle3: $(K3_BIN)

sim: $(SIM_BIN)

$(K3_BIN): $(K3_OBJS)
	@mkdir -p $(dir $@)
	$(K3_CXX) $(K3_OBJS) -o $(K3_DEBUG) $(K3_LDFLAGS)
	$(ZIG) objcopy --strip-all $(K3_DEBUG) $@
	@echo "Built Kindle Keyboard 3 ARM binary: $@ (symbols: $(K3_DEBUG))"
	@ls -lh $@ $(K3_DEBUG)

$(K3_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(K3_CXX) $(K3_CXXFLAGS) -c $< -o $@

$(K3_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(K3_CC) $(K3_CFLAGS) -c $< -o $@

$(SIM_BIN): $(SIM_OBJS)
	@mkdir -p $(dir $@)
	$(SIM_CXX) $(SIM_OBJS) -o $@ $(SIM_LDFLAGS)
	@echo "Built desktop 600x800 simulator binary: $@"
	@ls -lh $@

$(SIM_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(SIM_CXX) $(SIM_CXXFLAGS) -c $< -o $@

$(SIM_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(SIM_CC) $(SIM_CFLAGS) -c $< -o $@

package: $(K3_BIN)
	@rm -rf dist/kual-extensions/crosspoint
	@mkdir -p dist/kual-extensions/crosspoint/bin
	cp -r kual-extension/crosspoint/* dist/kual-extensions/crosspoint/
	cp $(K3_BIN) dist/kual-extensions/crosspoint/bin/crosspoint-kindle3
	chmod +x dist/kual-extensions/crosspoint/bin/*.sh dist/kual-extensions/crosspoint/bin/crosspoint-kindle3
	tar -czf dist/crosspoint-kindle3-kual.tar.gz -C dist/kual-extensions crosspoint
	@echo "Packaged KUAL extension: dist/crosspoint-kindle3-kual.tar.gz"
	@ls -lh dist/crosspoint-kindle3-kual.tar.gz

clean:
	rm -rf build dist
