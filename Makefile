# CinderOS build system for Amazon Kindle Keyboard 3 ("Luigi"), Kindle DX ("Nell"/"Mario"), & Kindle Voyage ("Icewine"/"Wario")
#
# Targets:
#   make kindle3         -> build/crosspoint-kindle3       (static ARMv5TE+VFPv2 ELF binary for Kindle Keyboard 3, 600x800)
#   make kindledx        -> build/crosspoint-kindledx      (static ARMv5TE+VFPv2 ELF binary for Kindle DX / DXG, 824x1200)
#   make voyage          -> build/crosspoint-voyage        (static ARMv7-A ELF binary for Kindle Voyage, 1072x1448)
#   make sim             -> build/crosspoint-kindle3-sim   (x86_64 desktop SDL2 600x800 preview build)
#   make package         -> dist/kual-extensions/crosspoint/ + dist/crosspoint-kindle3-kual.tar.gz
#   make package-dx      -> dist/kual-extensions/crosspoint-dx/ + dist/crosspoint-kindledx-kual.tar.gz
#   make package-voyage  -> dist/kual-extensions/crosspoint-voyage/ + dist/crosspoint-voyage-kual.tar.gz
#   make pw1             -> build/crosspoint-pw1           (static ARMv7-A ELF binary for Kindle Paperwhite 2012, 758x1024)
#   make package-pw1     -> dist/kual-extensions/crosspoint-pw1/ + dist/crosspoint-pw1-kual.tar.gz
#   make pw5             -> build/crosspoint-pw5           (static ARMv8/A53 ELF binary for Kindle Paperwhite 5 / SE, 1236x1648)
#   make package-pw5     -> dist/kual-extensions/crosspoint-pw5/ + dist/crosspoint-pw5-kual.tar.gz
#   make clean           -> remove build artifacts

CINDEROS_VERSION ?= 0.2.0
ROOT        := $(CURDIR)
CP          := crosspoint-reader
SIM         := crosspoint-simulator
SDK         := $(CP)/freeink-sdk/libs
DEPS        := deps
HAL         := kindle3-hal
DX_HAL      := kindle-dx-hal
VOYAGE_HAL  := kindle-voyage-hal
PW1_HAL     := kindle-pw1-hal
PW5_HAL     := kindle-pw5-hal
HOST_OS     := $(shell uname -s)
HOST_ARCH   := $(shell uname -m)
ZIG_OS      := $(if $(filter Darwin,$(HOST_OS)),macos,linux)
ZIG_ARCH    := $(if $(filter arm64,$(HOST_ARCH)),aarch64,$(HOST_ARCH))
ZIG         := $(if $(wildcard $(ROOT)/toolchain/zig-$(ZIG_OS)-$(ZIG_ARCH)-0.14.0/zig),$(ROOT)/toolchain/zig-$(ZIG_OS)-$(ZIG_ARCH)-0.14.0/zig,$(ROOT)/toolchain/zig-linux-x86_64-0.14.0/zig)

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
COMMON_BASE_DEFS := \
	-DSIMULATOR \
	-DBOARD_HAS_PSRAM=1 \
	-DFREEINK_FONT_ENABLE_AUTOHINT=1 \
	-DARDUINOJSON_ENABLE_ARDUINO_STRING=1 \
	-DCROSSPOINT_SIMULATOR_PROJECT_WEBSERVER \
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

COMMON_DEFS := \
	-DFREEINK_DEVICE_KINDLE3=1 \
	-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 \
	-DFREEINK_FONT_ENABLE_CFF=1 \
	-DCINDEROS_VERSION=\"$(CINDEROS_VERSION)\" \
	-DCROSSPOINT_VERSION=\"$(CINDEROS_VERSION)-kindle3\" \
	$(COMMON_BASE_DEFS)

VOYAGE_DEFS := \
	-DFREEINK_DEVICE_KINDLE_VOYAGE=1 \
	-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 \
	-DFREEINK_FONT_ENABLE_CFF=1 \
	-DCINDEROS_VERSION=\"$(CINDEROS_VERSION)\" \
	-DCROSSPOINT_VERSION=\"$(CINDEROS_VERSION)-voyage\" \
	$(COMMON_BASE_DEFS)

COMMON_WARN := -Wno-deprecated-declarations -Wno-narrowing -Wno-unused-parameter -Wno-sign-compare -Wno-date-time

# ---- Source Discovery ----
CP_APP_CPP := $(shell find $(CP)/src -name '*.cpp' \
	! -path '$(CP)/src/network/FirmwareBoardTag.cpp' \
	! -path '$(CP)/src/network/FirmwareFlasher.cpp' \
	! -path '$(CP)/src/network/OtaBootSwitch.cpp' \
	! -path '$(CP)/src/network/OtaUpdater.cpp' \
	! -path '$(CP)/src/platform/S31NimbleMemory.cpp' \
	! -path '$(CP)/src/activities/boot_sleep/BootActivity.cpp' \
	! -path '$(CP)/src/activities/util/KeyboardEntryActivity.cpp' \
	! -path '$(CP)/src/activities/settings/AboutActivity.cpp' \
	! -path '$(CP)/src/activities/settings/SettingsActivity.cpp' \
	! -path '$(CP)/src/activities/settings/ClockSettingsActivity.cpp' \
	! -path '$(CP)/src/activities/settings/TextSettingsActivity.cpp' \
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
	$(HAL)/KindleQrCode.cpp \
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
	$(HAL)/HalStorage_kindle3.cpp \
	$(HAL)/KeyboardEntryActivity_kindle3.cpp \
	$(HAL)/OnboardingActivity_kindle3.cpp \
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
	$(SIM)/src/simulator_main.cpp \
	$(HAL)/OnboardingActivity_kindle3.cpp \
	$(HAL)/SimStubs_kindle3.cpp

K3_APP_CPP := $(filter-out $(CP)/src/activities/home/HomeActivity.cpp,$(CP_APP_CPP))
SHARED_CPP := $(K3_APP_CPP) $(CP_LIB_CPP) $(SDK_CPP) $(GIF_CPP) $(SIM_SHARED_CPP) $(HAL)/FirmwareBoardTag_kindle3.cpp $(HAL)/UITheme_kindle3.cpp $(HAL)/SdCardFontSystem_kindle3.cpp $(HAL)/AboutActivity_kindle3.cpp $(HAL)/NoteEditorActivity_kindle3.cpp $(HAL)/NotebookActivity_kindle3.cpp $(HAL)/ShortcutsActivity_kindle3.cpp $(HAL)/SettingsActivity_kindle3.cpp $(HAL)/ClockSettingsActivity_kindle3.cpp $(HAL)/TextSettingsActivity_kindle3.cpp $(HAL)/BootActivity_kindle3.cpp $(HAL)/HomeActivity_kindle3.cpp $(HAL)/KindleEmbeddedBitter.cpp
SHARED_C   := $(CP_APP_C) $(CP_LIB_C) $(SDK_C) $(GIF_C)

# Bitter is compiled into every K3-interface binary as the built-in UI font (.incbin).
EMBEDDED_BITTER_TTF := $(wildcard kual-extension/crosspoint/fonts/Bitter-TTF/*.ttf)

# ---- Target 1: Kindle Keyboard 3 (ARMv5TE arm926ej_s static Linux musl) ----
# NOTE: Kindle 3 runs Linux 2.6.26-rt-lab126 on an ARM1136 r0 (ARMv6 UP, no HWCAP_TLS).
# Its 2.6.26 kernel has a restore_user_regs dummy-strex bug when user space executes
# ldrex/strex across a COW page fault, corrupting user r0. Targeting arm926ej_s
# (ARMv5TE) routes all musl/libc++/C++ atomics through the kernel's __kuser_cmpxchg
# helper (0xffff0fc0), matching Kindle 3's own system binaries with zero ldrex/strex.
K3_BUILD   := build/kindle3
K3_BIN     := build/crosspoint-kindle3
K3_DEBUG   := build/crosspoint-kindle3.debug
K3_CC      := $(ZIG) cc -target arm-linux-musleabi -mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp
K3_CXX     := $(ZIG) c++ -target arm-linux-musleabi -mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp
K3_CFLAGS  := -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 $(COMMON_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(COMMON_INCLUDES) $(COMMON_WARN)
K3_CXXFLAGS:= -std=gnu++20 -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -include $(HAL)/KindleCompat.h $(COMMON_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(COMMON_INCLUDES) $(COMMON_WARN)
K3_LDFLAGS := -static -Wl,--gc-sections -lpthread

K3_SHARED_CPP := $(filter-out $(SIM)/src/HalStorage.cpp,$(SHARED_CPP))
K3_OBJS := \
	$(patsubst %.cpp,$(K3_BUILD)/%.o,$(K3_SHARED_CPP) $(K3_HAL_CPP)) \
	$(patsubst %.c,$(K3_BUILD)/%.o,$(SHARED_C) $(K3_HAL_C))

# ---- Target 1b: Kindle DX / DX Graphite (824x1200 @ 150 PPI, ARM1136 i.MX31, Linux 2.6.22, hwcap=0x1d7) ----
DX_BUILD    := build/kindledx
DX_BIN      := build/crosspoint-kindledx
DX_DEBUG    := build/crosspoint-kindledx.debug
DX_INCLUDES := -I$(DX_HAL) $(COMMON_INCLUDES)
DX_DEFS     := \
	-DFREEINK_DEVICE_KINDLE3=1 \
	-DFREEINK_DEVICE_KINDLE_DX=1 \
	-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 \
	-DFREEINK_FONT_ENABLE_CFF=1 \
	-DCINDEROS_VERSION=\"$(CINDEROS_VERSION)\" \
	-DCROSSPOINT_VERSION=\"$(CINDEROS_VERSION)-kindledx\" \
	$(COMMON_BASE_DEFS)
DX_CFLAGS   := -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -DKINDLE_DX_NATIVE=1 $(DX_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(DX_INCLUDES) $(COMMON_WARN)
DX_CXXFLAGS := -std=gnu++20 -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -DKINDLE_DX_NATIVE=1 -include $(HAL)/KindleCompat.h $(DX_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(DX_INCLUDES) $(COMMON_WARN)

DX_OBJS := \
	$(patsubst %.cpp,$(DX_BUILD)/%.o,$(K3_SHARED_CPP) $(K3_HAL_CPP)) \
	$(patsubst %.c,$(DX_BUILD)/%.o,$(SHARED_C) $(K3_HAL_C))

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

# Kindle Voyage native HAL sources (mxcfb 1072x1448 + cyttsp4_mt touch + fsr_keypad PagePress + max77696 frontlight)
VOYAGE_INCLUDES := -I$(VOYAGE_HAL) -I$(CP)/src/activities/reader -I$(CP)/src/activities/boot_sleep $(COMMON_INCLUDES)

SIM_SHARED_NO_FL_CPP := $(filter-out $(SIM)/src/HalFrontlight.cpp $(SIM)/src/ESP.cpp,$(SIM_SHARED_CPP))

VOYAGE_HAL_CPP := \
	$(CP)/src/activities/util/KeyboardEntryActivity.cpp \
	$(HAL)/HalClock_kindle3.cpp \
	$(VOYAGE_HAL)/ESP_voyage.cpp \
	$(VOYAGE_HAL)/HalPowerManager_voyage.cpp \
	$(VOYAGE_HAL)/FirmwareBoardTag_voyage.cpp \
	$(VOYAGE_HAL)/UITheme_voyage.cpp \
	$(VOYAGE_HAL)/SdCardFontRegistry_voyage.cpp \
	$(VOYAGE_HAL)/SdCardFontSystem_voyage.cpp \
	$(HAL)/AboutActivity_kindle3.cpp \
	$(VOYAGE_HAL)/SettingsActivity_voyage.cpp \
	$(HAL)/ClockSettingsActivity_kindle3.cpp \
	$(VOYAGE_HAL)/BootActivity_voyage.cpp \
	$(VOYAGE_HAL)/SleepActivity_voyage.cpp \
	$(VOYAGE_HAL)/EpubReaderActivity_voyage.cpp \
	$(VOYAGE_HAL)/ReaderToolbarUi_voyage.cpp \
	$(VOYAGE_HAL)/TextSettingsActivity_voyage.cpp \
	$(VOYAGE_HAL)/TextSettingsPreview_voyage.cpp \
	$(VOYAGE_HAL)/HalDisplay_voyage.cpp \
	$(VOYAGE_HAL)/HalGPIO_voyage.cpp \
	$(VOYAGE_HAL)/HalFrontlight_voyage.cpp \
	$(VOYAGE_HAL)/HalWiFi_voyage.cpp \
	$(VOYAGE_HAL)/VoyageKindleHandoff.cpp \
	$(VOYAGE_HAL)/voyage_main.cpp

VOYAGE_APP_CPP := $(filter-out \
	$(CP)/src/activities/boot_sleep/BootActivity.cpp \
	$(CP)/src/activities/boot_sleep/SleepActivity.cpp \
	$(CP)/src/activities/reader/EpubReaderActivity.cpp \
	$(CP)/src/activities/reader/ReaderToolbarUi.cpp \
	$(CP)/src/activities/settings/TextSettingsActivity.cpp \
	$(CP)/src/activities/settings/TextSettingsPreview.cpp,$(CP_APP_CPP))

VOYAGE_LIB_CPP := $(filter-out \
	$(CP)/lib/EpdFont/SdCardFontRegistry.cpp,$(CP_LIB_CPP))

VOYAGE_SHARED_CPP := $(VOYAGE_APP_CPP) $(VOYAGE_LIB_CPP) $(SDK_CPP) $(GIF_CPP) $(SIM_SHARED_NO_FL_CPP)

# ---- Target 3: Kindle Voyage (ARMv7-A i.MX6SL Cortex-A9 without NEON, static Linux musl) ----
# NOTE: Freescale i.MX6SL ("Wario") is an ARMv7-A Cortex-A9 WITHOUT NEON (VFPv3-D16 only),
# running Linux 3.0.35 EABI5. Targeting cortex_a9-neon gives full ARMv7 performance and
# native ldrex/strex atomics with zero illegal NEON instructions.
VOYAGE_BUILD    := build/voyage
VOYAGE_BIN      := build/crosspoint-voyage
VOYAGE_DEBUG    := build/crosspoint-voyage.debug
VOYAGE_DROPBEAR := build/dropbear-voyage/dropbearmulti
VOYAGE_CC       := $(ZIG) cc -target arm-linux-musleabi -mcpu=cortex_a9-neon
VOYAGE_CXX      := $(ZIG) c++ -target arm-linux-musleabi -mcpu=cortex_a9-neon
VOYAGE_CFLAGS   := -O2 -DKINDLE_VOYAGE_NATIVE=1 $(VOYAGE_DEFS) $(VOYAGE_INCLUDES) $(COMMON_WARN)
VOYAGE_CXXFLAGS := -std=gnu++20 -O2 -DKINDLE_VOYAGE_NATIVE=1 -include $(HAL)/KindleCompat.h $(VOYAGE_DEFS) $(VOYAGE_INCLUDES) $(COMMON_WARN)
VOYAGE_LDFLAGS  := -static -lpthread

VOYAGE_OBJS := \
	$(patsubst %.cpp,$(VOYAGE_BUILD)/%.o,$(VOYAGE_SHARED_CPP) $(VOYAGE_HAL_CPP)) \
	$(patsubst %.c,$(VOYAGE_BUILD)/%.o,$(SHARED_C))

# ---- Target 4: Kindle Paperwhite 2012 (758x1024 @ 212 PPI, i.MX50 Cortex-A8, Linux 2.6.31, FW 5.x) ----
# Runs the exact Kindle Keyboard 3 CinderOS interface (Editorial theme, Home ledger, Notebook,
# Settings, reader patches) on top of PW1 hardware drivers in kindle-pw1-hal/: mxcfb display,
# cyttsp/zForce touch, fl_tps6116x frontlight, yoshi battery and wlan0 Wi-Fi.
# -I$(PW1_HAL) comes first so its BoardConfig/EInkDisplay/DirectPixelWriter/WiFi headers win.
PW1_BUILD    := build/pw1
PW1_BIN      := build/crosspoint-pw1
PW1_DEBUG    := build/crosspoint-pw1.debug
PW1_INCLUDES := -I$(PW1_HAL) $(COMMON_INCLUDES)
PW1_DEFS     := \
	-DFREEINK_DEVICE_KINDLE_PW1=1 \
	-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 \
	-DFREEINK_FONT_ENABLE_CFF=1 \
	-DCINDEROS_VERSION=\"$(CINDEROS_VERSION)\" \
	-DCROSSPOINT_VERSION=\"$(CINDEROS_VERSION)-pw1\" \
	$(COMMON_BASE_DEFS)
PW1_CC       := $(ZIG) cc -target arm-linux-musleabi -mcpu=cortex_a8
PW1_CXX      := $(ZIG) c++ -target arm-linux-musleabi -mcpu=cortex_a8
PW1_CFLAGS   := -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -DKINDLE_PW1_NATIVE=1 $(PW1_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(PW1_INCLUDES) $(COMMON_WARN)
PW1_CXXFLAGS := -std=gnu++20 -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -DKINDLE_PW1_NATIVE=1 -include $(HAL)/KindleCompat.h $(PW1_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(PW1_INCLUDES) $(COMMON_WARN)
PW1_LDFLAGS  := -static -Wl,--gc-sections -lpthread

# Shared K3 app layer, minus the simulator/K3 pieces PW1 replaces with real hardware drivers.
PW1_SHARED_CPP := $(filter-out $(SIM)/src/HalStorage.cpp $(SIM)/src/HalFrontlight.cpp $(SIM)/src/ESP.cpp,$(SHARED_CPP))
PW1_HAL_CPP := \
	$(CP)/src/activities/util/KeyboardEntryActivity.cpp \
	$(HAL)/HalClock_kindle3.cpp \
	$(HAL)/HalStorage_kindle3.cpp \
	$(HAL)/OnboardingActivity_kindle3.cpp \
	$(PW1_HAL)/ESP_pw1.cpp \
	$(PW1_HAL)/HalDisplay_pw1.cpp \
	$(PW1_HAL)/HalGPIO_pw1.cpp \
	$(PW1_HAL)/HalPowerManager_pw1.cpp \
	$(PW1_HAL)/HalFrontlight_pw1.cpp \
	$(PW1_HAL)/HalWiFi_pw1.cpp \
	$(PW1_HAL)/pw1_main.cpp

PW1_OBJS := \
	$(patsubst %.cpp,$(PW1_BUILD)/%.o,$(PW1_SHARED_CPP) $(PW1_HAL_CPP)) \
	$(patsubst %.c,$(PW1_BUILD)/%.o,$(SHARED_C))

# ---- Target 5: Kindle Paperwhite 5 / SE (1236x1648 @ 300 PPI, MT8110/MT8113 Cortex-A53, FW 5.14+) ----
# Runs the Kindle touch CinderOS interface (Editorial theme, Home ledger, Notebook, Settings,
# Frontlight + Warmth panel, reader patches) on top of PW5 MediaTek EPDC drivers in kindle-pw5-hal/.
# Defines both KINDLE_PW1_NATIVE (enables shared touch UI) and KINDLE_PW5_NATIVE (300 PPI overrides).
PW5_BUILD    := build/pw5
PW5_BIN      := build/crosspoint-pw5
PW5_DEBUG    := build/crosspoint-pw5.debug
PW5_INCLUDES := -I$(PW5_HAL) $(COMMON_INCLUDES)
PW5_DEFS     := \
	-DFREEINK_DEVICE_KINDLE_PW5=1 \
	-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 \
	-DFREEINK_FONT_ENABLE_CFF=1 \
	-DCINDEROS_VERSION=\"$(CINDEROS_VERSION)\" \
	-DCROSSPOINT_VERSION=\"$(CINDEROS_VERSION)-pw5\" \
	$(COMMON_BASE_DEFS)
PW5_CC       := $(ZIG) cc -target arm-linux-musleabihf -mcpu=cortex_a53
PW5_CXX      := $(ZIG) c++ -target arm-linux-musleabihf -mcpu=cortex_a53
PW5_CFLAGS   := -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -DKINDLE_PW1_NATIVE=1 -DKINDLE_PW5_NATIVE=1 $(PW5_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(PW5_INCLUDES) $(COMMON_WARN)
PW5_CXXFLAGS := -std=gnu++20 -O2 -ffunction-sections -fdata-sections -DKINDLE3_NATIVE=1 -DKINDLE_PW1_NATIVE=1 -DKINDLE_PW5_NATIVE=1 -include $(HAL)/KindleCompat.h $(PW5_DEFS) -ULOG_LEVEL -DLOG_LEVEL=1 $(PW5_INCLUDES) $(COMMON_WARN)
PW5_LDFLAGS  := -static -Wl,--gc-sections -lpthread

PW5_SHARED_CPP := $(filter-out $(SIM)/src/HalStorage.cpp $(SIM)/src/HalFrontlight.cpp $(SIM)/src/ESP.cpp,$(SHARED_CPP))
PW5_HAL_CPP := \
	$(CP)/src/activities/util/KeyboardEntryActivity.cpp \
	$(HAL)/HalClock_kindle3.cpp \
	$(HAL)/HalStorage_kindle3.cpp \
	$(HAL)/OnboardingActivity_kindle3.cpp \
	$(PW5_HAL)/ESP_pw5.cpp \
	$(PW5_HAL)/HalDisplay_pw5.cpp \
	$(PW5_HAL)/HalGPIO_pw5.cpp \
	$(PW5_HAL)/HalPowerManager_pw5.cpp \
	$(PW5_HAL)/HalFrontlight_pw5.cpp \
	$(PW5_HAL)/HalWiFi_pw5.cpp \
	$(PW5_HAL)/pw5_main.cpp

PW5_OBJS := \
	$(patsubst %.cpp,$(PW5_BUILD)/%.o,$(PW5_SHARED_CPP) $(PW5_HAL_CPP)) \
	$(patsubst %.c,$(PW5_BUILD)/%.o,$(SHARED_C))

$(K3_BUILD)/$(HAL)/KindleEmbeddedBitter.o $(DX_BUILD)/$(HAL)/KindleEmbeddedBitter.o $(PW1_BUILD)/$(HAL)/KindleEmbeddedBitter.o $(PW5_BUILD)/$(HAL)/KindleEmbeddedBitter.o $(SIM_BUILD)/$(HAL)/KindleEmbeddedBitter.o: $(EMBEDDED_BITTER_TTF)

.PHONY: all kindle3 kindledx voyage dropbear-voyage pw1 pw5 sim package package-dx package-voyage package-pw1 package-pw5 installer serve-installer clean

all: kindle3

kindle3: $(K3_BIN)

kindledx: $(DX_BIN)

voyage: $(VOYAGE_BIN)

pw1: $(PW1_BIN)

pw5: $(PW5_BIN)

dropbear-voyage: $(VOYAGE_DROPBEAR)

sim: $(SIM_BIN)

$(K3_BIN): $(K3_OBJS)
	@mkdir -p $(dir $@)
	$(K3_CXX) $(K3_OBJS) -o $(K3_DEBUG) $(K3_LDFLAGS)
	$(K3_CXX) $(K3_OBJS) -o $@ $(K3_LDFLAGS) -Wl,-s
	@echo "Built Kindle Keyboard 3 ARM binary: $@ (symbols: $(K3_DEBUG))"
	@ls -lh $@ $(K3_DEBUG)

$(K3_BUILD)/$(CP)/src/activities/reader/EpubReaderActivity.o: $(CP)/src/activities/reader/EpubReaderActivity.cpp scripts/patch-k3-epub-reader.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3PageCache.h $(HAL)/Kindle3ReaderJump.h $(HAL)/Kindle3ReadingStats.h $(HAL)/Kindle3TextTone.h $(HAL)/NoteEditorActivity.h $(HAL)/PageHighlightsActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-epub-reader.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/reader/EpubReaderMenuActivity.o: $(CP)/src/activities/reader/EpubReaderMenuActivity.cpp scripts/patch-k3-reader-menu.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesStore.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-reader-menu.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/reader/ClipSelectionActivity.o: $(CP)/src/activities/reader/ClipSelectionActivity.cpp scripts/patch-k3-clip-selection.py $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clip-selection.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/reader/EpubReaderClippingListActivity.o: $(CP)/src/activities/reader/EpubReaderClippingListActivity.cpp scripts/patch-k3-clipping-list.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3NotesStore.h $(HAL)/NoteEditorActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clipping-list.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/reader/DictionaryWordSelectActivity.o: $(CP)/src/activities/reader/DictionaryWordSelectActivity.cpp scripts/patch-k3-dict-popup.py $(HAL)/DictionaryPopupActivity.h $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-dict-popup.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/library/LibraryListActivity.o: $(CP)/src/activities/library/LibraryListActivity.cpp scripts/patch-k3-library-files-tab.py $(HAL)/Kindle3BookUnread.h $(HAL)/Kindle3FinishedBooks.h $(HAL)/Kindle3HiddenBooks.h $(HAL)/KindleKeyboardInput.h $(CP)/src/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-library-files-tab.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/library -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/boot_sleep/SleepActivity.o: $(CP)/src/activities/boot_sleep/SleepActivity.cpp scripts/patch-k3-sleep-screen.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-sleep-screen.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/boot_sleep -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Inject Kindle Keyboard 3 reader Font Weight (embolden26_6) + Unicode space/joiner fallback into TtfEpdFont
$(K3_BUILD)/$(CP)/lib/EpdFont/TtfEpdFont.o: $(CP)/lib/EpdFont/TtfEpdFont.cpp $(HAL)/Kindle3TextTone.h $(HAL)/KindleUnicodeSpaceFallback.h scripts/patch-ttf-epdfont.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-ttf-epdfont.py kindle3 $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Inject Kindle Keyboard 3 ebook-only Library & File Browser filter (Show All Files toggle, default Off)
$(K3_BUILD)/$(CP)/lib/LibraryIndex/LibraryBuilder.o: $(CP)/lib/LibraryIndex/LibraryBuilder.cpp $(HAL)/Kindle3FileFilter.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "LibraryBuilder.h"@#include "LibraryBuilder.h"\n#include "Kindle3FileFilter.h"@' \
	    -e 's@constexpr std::string_view ROOTS\[\] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@if (kindle3::file_filter::isSkippedLibraryDir(isNormalizedPath ? path : normalizeLibraryRootAliases(path))) return true; constexpr std::string_view ROOTS[] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@' \
	    -e 's@return FsHelpers::checkFileExtension(path, "\.epub") || FsHelpers::checkFileExtension(path, "\.txt") ||@return kindle3::file_filter::isAllowedLibraryExtension(path); if (false) return FsHelpers::checkFileExtension(path, ".epub") || FsHelpers::checkFileExtension(path, ".txt") ||@' $< > $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/lib/LibraryIndex -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(CP)/src/activities/home/FileBrowserActivity.o: $(CP)/src/activities/home/FileBrowserActivity.cpp scripts/patch-k3-file-browser.py $(HAL)/Kindle3FileFilter.h $(HAL)/KindleTouch.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-file-browser.py $< $@.gen.cpp && \
	$(K3_CXX) $(K3_CXXFLAGS) -I$(CP)/src/activities/home -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(K3_BUILD)/$(HAL)/%.o: $(HAL)/%.cpp $(wildcard $(HAL)/*.h)
	@mkdir -p $(dir $@)
	$(K3_CXX) $(K3_CXXFLAGS) -c $< -o $@

$(K3_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(K3_CXX) $(K3_CXXFLAGS) -c $< -o $@

$(K3_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(K3_CC) $(K3_CFLAGS) -c $< -o $@

$(DX_BIN): $(DX_OBJS)
	@mkdir -p $(dir $@)
	$(K3_CXX) $(DX_OBJS) -o $(DX_DEBUG) $(K3_LDFLAGS)
	$(K3_CXX) $(DX_OBJS) -o $@ $(K3_LDFLAGS) -Wl,-s
	@echo "Built Kindle DX ARM binary: $@ (symbols: $(DX_DEBUG))"
	@ls -lh $@ $(DX_DEBUG)

# Use 32-bit DirectPixelWriter.h on 824x1200 DX (123,600 B framebuffer > uint16_t max 65,535).
# -I$(DX_HAL) is first in DX_INCLUDES, so "Epub/converters/DirectPixelWriter.h" resolves to kindle-dx-hal/.
$(DX_BUILD)/$(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.o: $(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.cpp $(DX_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	sed 's|#include "DirectPixelWriter.h"|#include "Epub/converters/DirectPixelWriter.h"|' $< > $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/lib/Epub/Epub/converters -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/lib/Epub/Epub/blocks/ImageBlock.o: $(CP)/lib/Epub/Epub/blocks/ImageBlock.cpp $(DX_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	$(K3_CXX) $(DX_CXXFLAGS) -c $< -o $@

$(DX_BUILD)/$(CP)/src/activities/reader/EpubReaderActivity.o: $(CP)/src/activities/reader/EpubReaderActivity.cpp scripts/patch-k3-epub-reader.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3PageCache.h $(HAL)/Kindle3ReaderJump.h $(HAL)/Kindle3ReadingStats.h $(HAL)/Kindle3TextTone.h $(HAL)/NoteEditorActivity.h $(HAL)/PageHighlightsActivity.h $(DX_HAL)/EpubReaderChapterSelectionActivity_dx.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-epub-reader.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/reader/EpubReaderMenuActivity.o: $(CP)/src/activities/reader/EpubReaderMenuActivity.cpp scripts/patch-k3-reader-menu.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesStore.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-reader-menu.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/reader/ClipSelectionActivity.o: $(CP)/src/activities/reader/ClipSelectionActivity.cpp scripts/patch-k3-clip-selection.py $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clip-selection.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/reader/EpubReaderClippingListActivity.o: $(CP)/src/activities/reader/EpubReaderClippingListActivity.cpp scripts/patch-k3-clipping-list.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3NotesStore.h $(HAL)/NoteEditorActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clipping-list.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/reader/DictionaryWordSelectActivity.o: $(CP)/src/activities/reader/DictionaryWordSelectActivity.cpp scripts/patch-k3-dict-popup.py $(HAL)/DictionaryPopupActivity.h $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-dict-popup.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/library/LibraryListActivity.o: $(CP)/src/activities/library/LibraryListActivity.cpp scripts/patch-k3-library-files-tab.py $(HAL)/Kindle3BookUnread.h $(HAL)/Kindle3FinishedBooks.h $(HAL)/Kindle3HiddenBooks.h $(HAL)/KindleKeyboardInput.h $(CP)/src/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-library-files-tab.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/library -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/boot_sleep/SleepActivity.o: $(CP)/src/activities/boot_sleep/SleepActivity.cpp scripts/patch-k3-sleep-screen.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-sleep-screen.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/boot_sleep -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Kindle DX (1200px tall) fits ~31 TOC rows: enlarge TOC_WINDOW to 48 and set itemsWindowCount
$(DX_BUILD)/$(CP)/src/activities/reader/EpubReaderChapterSelectionActivity.o: $(CP)/src/activities/reader/EpubReaderChapterSelectionActivity.cpp $(DX_HAL)/EpubReaderChapterSelectionActivity_dx.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "EpubReaderChapterSelectionActivity.h"@#include "EpubReaderChapterSelectionActivity_dx.h"@' \
	    -e 's@props\.itemsWindowFirst = static_cast<uint16_t>(windowStart);@props.itemsWindowFirst = static_cast<uint16_t>(windowStart);\n  props.itemsWindowCount = static_cast<uint16_t>(windowCount);@' $< > $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/lib/EpdFont/TtfEpdFont.o: $(CP)/lib/EpdFont/TtfEpdFont.cpp $(HAL)/Kindle3TextTone.h $(HAL)/KindleUnicodeSpaceFallback.h scripts/patch-ttf-epdfont.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-ttf-epdfont.py kindle3 $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/lib/LibraryIndex/LibraryBuilder.o: $(CP)/lib/LibraryIndex/LibraryBuilder.cpp $(HAL)/Kindle3FileFilter.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "LibraryBuilder.h"@#include "LibraryBuilder.h"\n#include "Kindle3FileFilter.h"@' \
	    -e 's@constexpr std::string_view ROOTS\[\] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@if (kindle3::file_filter::isSkippedLibraryDir(isNormalizedPath ? path : normalizeLibraryRootAliases(path))) return true; constexpr std::string_view ROOTS[] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@' \
	    -e 's@return FsHelpers::checkFileExtension(path, "\.epub") || FsHelpers::checkFileExtension(path, "\.txt") ||@return kindle3::file_filter::isAllowedLibraryExtension(path); if (false) return FsHelpers::checkFileExtension(path, ".epub") || FsHelpers::checkFileExtension(path, ".txt") ||@' $< > $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/lib/LibraryIndex -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(CP)/src/activities/home/FileBrowserActivity.o: $(CP)/src/activities/home/FileBrowserActivity.cpp scripts/patch-k3-file-browser.py $(HAL)/Kindle3FileFilter.h $(HAL)/KindleTouch.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-file-browser.py $< $@.gen.cpp && \
	$(K3_CXX) $(DX_CXXFLAGS) -I$(CP)/src/activities/home -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(DX_BUILD)/$(HAL)/%.o: $(HAL)/%.cpp $(wildcard $(HAL)/*.h) $(wildcard $(DX_HAL)/*.h)
	@mkdir -p $(dir $@)
	$(K3_CXX) $(DX_CXXFLAGS) -c $< -o $@

$(DX_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(K3_CXX) $(DX_CXXFLAGS) -c $< -o $@

$(DX_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(K3_CC) $(DX_CFLAGS) -c $< -o $@

$(VOYAGE_BIN): $(VOYAGE_OBJS)
	@mkdir -p $(dir $@)
	$(VOYAGE_CXX) $(VOYAGE_OBJS) -o $(VOYAGE_DEBUG) $(VOYAGE_LDFLAGS)
	$(VOYAGE_CXX) $(VOYAGE_OBJS) -o $@ $(VOYAGE_LDFLAGS) -Wl,-s
	@echo "Built Kindle Voyage ARM binary: $@ (symbols: $(VOYAGE_DEBUG))"
	@ls -lh $@ $(VOYAGE_DEBUG)

# Ensure Voyage's 32-bit DirectPixelWriter.h is used by all EPUB image decoders (avoids 16-bit fb index wrap at 1448x1072)
$(VOYAGE_BUILD)/$(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.o: $(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.cpp $(VOYAGE_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	sed 's|#include "DirectPixelWriter.h"|#include "Epub/converters/DirectPixelWriter.h"|' $< > $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/lib/Epub/Epub/converters -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(VOYAGE_BUILD)/$(CP)/lib/Epub/Epub/blocks/ImageBlock.o: $(CP)/lib/Epub/Epub/blocks/ImageBlock.cpp $(VOYAGE_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -c $< -o $@

# Inject Kindle Voyage reader Font Weight (embolden26_6) + Unicode space/joiner fallback into TtfEpdFont
$(VOYAGE_BUILD)/$(CP)/lib/EpdFont/TtfEpdFont.o: $(CP)/lib/EpdFont/TtfEpdFont.cpp $(VOYAGE_HAL)/VoyageTextTone.h $(HAL)/KindleUnicodeSpaceFallback.h scripts/patch-ttf-epdfont.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-ttf-epdfont.py voyage $< $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Inject Kindle Voyage ebook-only Library & File Browser filter + cc.db Kindle book metadata & handoff
$(VOYAGE_BUILD)/$(CP)/lib/LibraryIndex/LibraryBuilder.o: $(CP)/lib/LibraryIndex/LibraryBuilder.cpp $(VOYAGE_HAL)/VoyageFileFilter.h $(VOYAGE_HAL)/VoyageKindleBooks.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "LibraryBuilder.h"@#include "LibraryBuilder.h"\n#include "VoyageFileFilter.h"@' \
	    -e 's@constexpr std::string_view ROOTS\[\] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@if (kindle_voyage::file_filter::isSkippedLibraryDir(isNormalizedPath ? path : normalizeLibraryRootAliases(path))) return true; constexpr std::string_view ROOTS[] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@' \
	    -e 's@const bool extractionExpected = st\.readMetadata && (FsHelpers::hasEpubExtension(name) || isXtc);@const bool extractionExpected = st.readMetadata \&\& (FsHelpers::hasEpubExtension(name) || isXtc || kindle_voyage::kindle_books::isKindleBookExtension(name));@' \
	    -e 's@Epub epub(fullPath, CACHE_DIR);@if (kindle_voyage::kindle_books::isKindleBookExtension(fullPath)) { loaded = kindle_voyage::kindle_books::lookupMetadata(fullPath, bookTitle, author); } else { Epub epub(fullPath, CACHE_DIR);@' \
	    -e 's@loaded = epub\.loadMetadata(bookTitle, author);@loaded = epub.loadMetadata(bookTitle, author); }@' \
	    -e 's@return FsHelpers::checkFileExtension(path, "\.epub") || FsHelpers::checkFileExtension(path, "\.txt") ||@return kindle_voyage::file_filter::isAllowedLibraryExtension(path); if (false) return FsHelpers::checkFileExtension(path, ".epub") || FsHelpers::checkFileExtension(path, ".txt") ||@' $< > $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/lib/LibraryIndex -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(VOYAGE_BUILD)/$(CP)/src/activities/home/FileBrowserActivity.o: $(CP)/src/activities/home/FileBrowserActivity.cpp $(VOYAGE_HAL)/VoyageFileFilter.h $(VOYAGE_HAL)/VoyageKindleBooks.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "FileBrowserActivity.h"@#include "FileBrowserActivity.h"\n#include "VoyageFileFilter.h"@' \
	    -e 's@files\.emplace_back(std::string(fileNameBuffer\.get()) + "/");@if (kindle_voyage::file_filter::shouldShowDirectory(basepath, fileNameBuffer.get())) files.emplace_back(std::string(fileNameBuffer.get()) + "/");@' \
	    -e 's@} else if (FsHelpers::hasReflowableBookExtension(filename) || FsHelpers::hasXtcExtension(filename) ||@} else if (kindle_voyage::file_filter::shouldShowFile(filename) \&\& (true || FsHelpers::hasReflowableBookExtension(filename) || FsHelpers::hasXtcExtension(filename) ||@' \
	    -e 's@FsHelpers::hasImageExtension(filename)) {@FsHelpers::hasImageExtension(filename))) {@' \
	    -e 's@item\.icon = listIconFor(UITheme::getFileIcon(entry));@item.icon = listIconFor(UITheme::getFileIcon(entry)); if (kindle_voyage::kindle_books::isKindleBookExtension(entry)) item.value = "Kindle";@' $< > $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/src/activities/home -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Show crisp "Kindle" badge on Kindle-format books in Library (Title, Author, Recent, Search)
$(VOYAGE_BUILD)/$(CP)/src/activities/library/LibraryListActivity.o: $(CP)/src/activities/library/LibraryListActivity.cpp $(VOYAGE_HAL)/VoyageKindleBooks.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "LibraryListActivity.h"@#include "LibraryListActivity.h"\n#include "VoyageKindleBooks.h"@' \
	    -e 's@if (!groupsCollapsed && !rowFile\.empty()) item\.icon = listIconFor(UITheme::getFileIcon(rowFile), 32);@if (!groupsCollapsed \&\& !rowFile.empty()) { item.icon = listIconFor(UITheme::getFileIcon(rowFile), 32); if (kindle_voyage::kindle_books::isKindleBookExtension(rowFile)) item.value = "Kindle"; }@' $< > $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/src/activities/library -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Route Kindle-format books (.kfx/.azw3/.azw/.mobi/.prc) to seamless Kindle Reader handoff
$(VOYAGE_BUILD)/$(CP)/src/activities/ActivityManager.o: $(CP)/src/activities/ActivityManager.cpp $(VOYAGE_HAL)/VoyageKindleBooks.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "ActivityManager.h"@#include "ActivityManager.h"\n#include "VoyageKindleBooks.h"@' \
	    -e 's@if (FsHelpers::hasImageExtension(path)) {@if (kindle_voyage::kindle_books::isKindleBookExtension(path)) { kindle_voyage::kindle_handoff::openInKindleReader(renderer, path); return; } if (FsHelpers::hasImageExtension(path)) {@' $< > $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/src/activities -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Render Kindle Store book cover art in CrossPoint Home Cover Grid & Recent Books (and honor Show Kindle Books toggle)
$(VOYAGE_BUILD)/$(CP)/src/activities/home/HomeActivity.o: $(CP)/src/activities/home/HomeActivity.cpp $(VOYAGE_HAL)/VoyageKindleBooks.h $(VOYAGE_HAL)/VoyageFileFilter.h
	@mkdir -p $(dir $@)
	python3 -c 'import sys; s = open(sys.argv[1]).read(); s = s.replace("#include \"HomeActivity.h\"", "#include \"HomeActivity.h\"\n#include \"VoyageFileFilter.h\"\n#include \"VoyageKindleBooks.h\"", 1); r1 = "if (RecentBooksStore::isMissing(book)) {\n      continue;\n    }"; r2 = "if ((!kindle_voyage::file_filter::isShowKindleBooks() && kindle_voyage::kindle_books::isKindleBookExtension(book.path)) || RecentBooksStore::isMissing(book)) {\n      continue;\n    }"; r3 = "RecentBooksStore::isMissing(book))\n      continue;"; r4 = "(!kindle_voyage::file_filter::isShowKindleBooks() && kindle_voyage::kindle_books::isKindleBookExtension(book.path)) || RecentBooksStore::isMissing(book))\n      continue;"; a = "} else if (FsHelpers::hasXtcExtension(book.path)) {\n      auto xtc = makeUniqueNoThrow<Xtc>(book.path, \"/.crosspoint\");"; b = "} else if (kindle_voyage::kindle_books::isKindleBookExtension(book.path)) {\n      book.coverBmpPath = kindle_voyage::kindle_books::getThumbBmpPath(book.path);\n    " + a; c = "} else if (FsHelpers::hasXtcExtension(book.path)) {\n    auto xtc = makeUniqueNoThrow<Xtc>(book.path, \"/.crosspoint\");"; d = "} else if (kindle_voyage::kindle_books::isKindleBookExtension(book.path)) {\n    book.coverBmpPath = kindle_voyage::kindle_books::getThumbBmpPath(book.path);\n    if (kindle_voyage::kindle_books::generateThumbBmp(book.path, height)) return;\n  " + c; e = "} else if (FsHelpers::hasXtcExtension(book.path)) {\n          // Handle XTC file"; f = "} else if (kindle_voyage::kindle_books::isKindleBookExtension(book.path)) {\n          if (kindle_voyage::kindle_books::generateThumbBmp(book.path, thumbHeight)) { coverRendered = false; requestUpdate(); }\n        " + e; assert r1 in s and r3 in s and a in s and c in s and e in s, "HomeActivity hook mismatch"; s = s.replace(r1, r2, 1).replace(r3, r4, 1).replace(a, b, 1).replace(c, d, 1).replace(e, f, 1); open(sys.argv[2], "w").write(s)' $< $@.gen.cpp && \
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -I$(CP)/src/activities/home -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(VOYAGE_BUILD)/$(HAL)/%.o: $(HAL)/%.cpp $(wildcard $(HAL)/*.h)
	@mkdir -p $(dir $@)
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -c $< -o $@

$(VOYAGE_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(VOYAGE_CXX) $(VOYAGE_CXXFLAGS) -c $< -o $@

$(VOYAGE_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(VOYAGE_CC) $(VOYAGE_CFLAGS) -c $< -o $@

$(SIM_BIN): $(SIM_OBJS)
	@mkdir -p $(dir $@)
	$(SIM_CXX) $(SIM_OBJS) -o $@ $(SIM_LDFLAGS)
	@echo "Built desktop 600x800 simulator binary: $@"
	@ls -lh $@

$(SIM_BUILD)/$(CP)/src/activities/boot_sleep/SleepActivity.o: $(CP)/src/activities/boot_sleep/SleepActivity.cpp scripts/patch-k3-sleep-screen.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-sleep-screen.py $< $@.gen.cpp && \
	$(SIM_CXX) $(SIM_CXXFLAGS) -I$(CP)/src/activities/boot_sleep -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(SIM_BUILD)/$(CP)/lib/EpdFont/TtfEpdFont.o: $(CP)/lib/EpdFont/TtfEpdFont.cpp $(HAL)/Kindle3TextTone.h $(HAL)/KindleUnicodeSpaceFallback.h scripts/patch-ttf-epdfont.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-ttf-epdfont.py kindle3 $< $@.gen.cpp && \
	$(SIM_CXX) $(SIM_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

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

package-dx: $(DX_BIN)
	@rm -rf dist/kual-extensions/crosspoint-dx
	@mkdir -p dist/kual-extensions/crosspoint-dx/bin
	cp -r kual-extension/crosspoint/* dist/kual-extensions/crosspoint-dx/
	cp $(DX_BIN) dist/kual-extensions/crosspoint-dx/bin/crosspoint-kindledx
	chmod +x dist/kual-extensions/crosspoint-dx/bin/*.sh dist/kual-extensions/crosspoint-dx/bin/crosspoint-kindledx
	@rm -rf dist/stage-dx && mkdir -p dist/stage-dx
	cp -r dist/kual-extensions/crosspoint-dx dist/stage-dx/crosspoint
	tar -czf dist/crosspoint-kindledx-kual.tar.gz -C dist/stage-dx crosspoint
	@rm -rf dist/stage-dx
	@echo "Packaged Kindle DX KUAL extension: dist/crosspoint-kindledx-kual.tar.gz"
	@ls -lh dist/crosspoint-kindledx-kual.tar.gz

$(VOYAGE_DROPBEAR): scripts/build-dropbear-voyage.sh
	bash scripts/build-dropbear-voyage.sh

package-voyage: $(VOYAGE_BIN) $(VOYAGE_DROPBEAR)
	@rm -rf dist/kual-extensions/crosspoint-voyage
	@mkdir -p dist/kual-extensions/crosspoint-voyage/bin \
		dist/kual-extensions/crosspoint-voyage/fonts/ui \
		dist/kual-extensions/crosspoint-voyage/fonts/reader \
		dist/kual-extensions/crosspoint-voyage/fonts/preloaded/NotoSerif \
		dist/kual-extensions/crosspoint-voyage/fonts/preloaded/OpenDyslexic \
		dist/kual-extensions/crosspoint-voyage/fonts/preloaded/Ubuntu
	cp -r kual-extension/crosspoint-voyage/* dist/kual-extensions/crosspoint-voyage/
	cp $(VOYAGE_BIN) dist/kual-extensions/crosspoint-voyage/bin/crosspoint-voyage
	cp $(VOYAGE_DROPBEAR) dist/kual-extensions/crosspoint-voyage/bin/dropbear
	cp $(CP)/lib/EpdFont/builtinFonts/source/Ubuntu/Ubuntu-Regular.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/Ubuntu/Ubuntu-Bold.ttf \
	   dist/kual-extensions/crosspoint-voyage/fonts/ui/
	cp $(CP)/lib/EpdFont/builtinFonts/source/NotoSans/NotoSans-Regular.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/NotoSans/NotoSans-Bold.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/NotoSans/NotoSans-Italic.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/NotoSans/NotoSans-BoldItalic.ttf \
	   dist/kual-extensions/crosspoint-voyage/fonts/reader/
	cp $(CP)/lib/EpdFont/builtinFonts/source/NotoSerif/NotoSerif-Regular.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/NotoSerif/NotoSerif-Bold.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/NotoSerif/NotoSerif-Italic.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/NotoSerif/NotoSerif-BoldItalic.ttf \
	   dist/kual-extensions/crosspoint-voyage/fonts/preloaded/NotoSerif/
	cp $(CP)/lib/EpdFont/builtinFonts/source/OpenDyslexic/OpenDyslexic-Regular.otf \
	   $(CP)/lib/EpdFont/builtinFonts/source/OpenDyslexic/OpenDyslexic-Bold.otf \
	   $(CP)/lib/EpdFont/builtinFonts/source/OpenDyslexic/OpenDyslexic-Italic.otf \
	   $(CP)/lib/EpdFont/builtinFonts/source/OpenDyslexic/OpenDyslexic-BoldItalic.otf \
	   dist/kual-extensions/crosspoint-voyage/fonts/preloaded/OpenDyslexic/
	cp $(CP)/lib/EpdFont/builtinFonts/source/Ubuntu/Ubuntu-Regular.ttf \
	   $(CP)/lib/EpdFont/builtinFonts/source/Ubuntu/Ubuntu-Bold.ttf \
	   dist/kual-extensions/crosspoint-voyage/fonts/preloaded/Ubuntu/
	chmod +x dist/kual-extensions/crosspoint-voyage/bin/*.sh dist/kual-extensions/crosspoint-voyage/bin/crosspoint-voyage
	@if [ -f dist/kual-extensions/crosspoint-voyage/bin/dropbear ]; then \
		chmod +x dist/kual-extensions/crosspoint-voyage/bin/dropbear; \
	fi
	@rm -rf dist/stage-voyage && mkdir -p dist/stage-voyage
	cp -r dist/kual-extensions/crosspoint-voyage dist/stage-voyage/crosspoint
	tar -czf dist/crosspoint-voyage-kual.tar.gz -C dist/stage-voyage crosspoint
	@rm -rf dist/stage-voyage
	@echo "Packaged Kindle Voyage KUAL extension: dist/crosspoint-voyage-kual.tar.gz"
	@ls -lh dist/crosspoint-voyage-kual.tar.gz

# ---- Kindle Paperwhite 2012 rules (K3 interface + PW1 drivers) ----
$(PW1_BIN): $(PW1_OBJS)
	@mkdir -p $(dir $@)
	$(PW1_CXX) $(PW1_OBJS) -o $(PW1_DEBUG) $(PW1_LDFLAGS)
	$(PW1_CXX) $(PW1_OBJS) -o $@ $(PW1_LDFLAGS) -Wl,-s
	@echo "Built Kindle Paperwhite ARM binary: $@ (symbols: $(PW1_DEBUG))"
	@ls -lh $@ $(PW1_DEBUG)

$(PW1_BUILD)/$(CP)/src/activities/reader/EpubReaderActivity.o: $(CP)/src/activities/reader/EpubReaderActivity.cpp scripts/patch-k3-epub-reader.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3PageCache.h $(HAL)/Kindle3ReaderJump.h $(HAL)/Kindle3ReadingStats.h $(HAL)/Kindle3TextTone.h $(HAL)/NoteEditorActivity.h $(HAL)/PageHighlightsActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-epub-reader.py $< $@.gen0.cpp && \
	sed -e '$(PW1_MARGIN_SED)' $@.gen0.cpp > $@.gen.cpp && rm -f $@.gen0.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# The Text Settings preview uses the same scaled margin as the reader.
$(PW1_BUILD)/$(CP)/src/activities/settings/TextSettingsPreview.o: $(CP)/src/activities/settings/TextSettingsPreview.cpp
	@mkdir -p $(dir $@)
	@grep -q 'SETTINGS.screenMargin' $< || { echo "PW1 margin anchor missing in $<" >&2; exit 1; }
	sed -e '$(PW1_MARGIN_SED)' $< > $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/settings -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/reader/EpubReaderMenuActivity.o: $(CP)/src/activities/reader/EpubReaderMenuActivity.cpp scripts/patch-k3-reader-menu.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesStore.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-reader-menu.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/reader/ClipSelectionActivity.o: $(CP)/src/activities/reader/ClipSelectionActivity.cpp scripts/patch-k3-clip-selection.py $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clip-selection.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/reader/EpubReaderClippingListActivity.o: $(CP)/src/activities/reader/EpubReaderClippingListActivity.cpp scripts/patch-k3-clipping-list.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3NotesStore.h $(HAL)/NoteEditorActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clipping-list.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/reader/DictionaryWordSelectActivity.o: $(CP)/src/activities/reader/DictionaryWordSelectActivity.cpp scripts/patch-k3-dict-popup.py $(HAL)/DictionaryPopupActivity.h $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-dict-popup.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/library/LibraryListActivity.o: $(CP)/src/activities/library/LibraryListActivity.cpp scripts/patch-k3-library-files-tab.py $(HAL)/Kindle3BookUnread.h $(HAL)/Kindle3FinishedBooks.h $(HAL)/Kindle3HiddenBooks.h $(HAL)/KindleKeyboardInput.h $(CP)/src/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-library-files-tab.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/library -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/boot_sleep/SleepActivity.o: $(CP)/src/activities/boot_sleep/SleepActivity.cpp scripts/patch-k3-sleep-screen.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-sleep-screen.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/boot_sleep -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Inject Kindle Keyboard 3 reader Font Weight (embolden26_6) + Unicode space/joiner fallback into TtfEpdFont
$(PW1_BUILD)/$(CP)/lib/EpdFont/TtfEpdFont.o: $(CP)/lib/EpdFont/TtfEpdFont.cpp $(HAL)/Kindle3TextTone.h $(HAL)/KindleUnicodeSpaceFallback.h scripts/patch-ttf-epdfont.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-ttf-epdfont.py kindle3-pw1 $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# The periodic "[MEM] Free: ..." log is the ESP32 heap report; on the Kindle its numbers are fixed
# placeholders, and every 10 s it grows the RAM log the launcher copies to the userstore. Disabled on PW1.
$(PW1_BUILD)/$(CP)/src/main.o: $(CP)/src/main.cpp
	@mkdir -p $(dir $@)
	@grep -q 'millis() - lastMemPrint >= 10000' $< || { echo "PW1 MEM-log anchor missing in $<" >&2; exit 1; }
	sed -e 's@millis() - lastMemPrint >= 10000@false \&\& millis() - lastMemPrint >= 10000@' $< > $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Reader margins at the PW1's 212 PPI: Screen Margin is in pixels, so the K3's 30 px (0.18") came out
# 0.14" on the Paperwhite and its text column physically wider. Scale every read of it by 212/167
# (rounded) so each setting gives the K3's physical margin. The stored setting is unchanged.
PW1_MARGIN_SED := s@SETTINGS\.screenMargin@((SETTINGS.screenMargin * 212 + 83) / 167)@g

# Line spacing at the PW1's 190-DPI raster: glyphs are rasterized at 190 DPI (patch-ttf-epdfont.py
# kindle3-pw1), but line height comes from EpdFontFamily's point size at FONT_RASTER_DPI (150), which
# left PW1 lines at K3 pixel pitch, physically ~21% tighter. Scale it by the same 190/150.
$(PW1_BUILD)/$(CP)/lib/GfxRenderer/GfxRenderer.o: $(CP)/lib/GfxRenderer/GfxRenderer.cpp
	@mkdir -p $(dir $@)
	@grep -q 'getSizeInPixels() \* compression' $< || { echo "PW1 line-height anchor missing in $<" >&2; exit 1; }
	sed -e 's@getSizeInPixels() \* compression@getSizeInPixels() * (190.0f / FONT_RASTER_DPI) * compression@' $< > $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/lib/GfxRenderer -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Inject Kindle Keyboard 3 ebook-only Library & File Browser filter (Show All Files toggle, default Off)
$(PW1_BUILD)/$(CP)/lib/LibraryIndex/LibraryBuilder.o: $(CP)/lib/LibraryIndex/LibraryBuilder.cpp $(HAL)/Kindle3FileFilter.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "LibraryBuilder.h"@#include "LibraryBuilder.h"\n#include "Kindle3FileFilter.h"@' \
	    -e 's@constexpr std::string_view ROOTS\[\] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@if (kindle3::file_filter::isSkippedLibraryDir(isNormalizedPath ? path : normalizeLibraryRootAliases(path))) return true; constexpr std::string_view ROOTS[] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@' \
	    -e 's@return FsHelpers::checkFileExtension(path, "\.epub") || FsHelpers::checkFileExtension(path, "\.txt") ||@return kindle3::file_filter::isAllowedLibraryExtension(path); if (false) return FsHelpers::checkFileExtension(path, ".epub") || FsHelpers::checkFileExtension(path, ".txt") ||@' $< > $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/lib/LibraryIndex -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/src/activities/home/FileBrowserActivity.o: $(CP)/src/activities/home/FileBrowserActivity.cpp scripts/patch-k3-file-browser.py $(HAL)/Kindle3FileFilter.h $(HAL)/KindleTouch.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-file-browser.py $< $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/src/activities/home -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(HAL)/%.o: $(HAL)/%.cpp $(wildcard $(HAL)/*.h) $(wildcard $(PW1_HAL)/*.h)
	@mkdir -p $(dir $@)
	$(PW1_CXX) $(PW1_CXXFLAGS) -c $< -o $@

$(PW1_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(PW1_CXX) $(PW1_CXXFLAGS) -c $< -o $@

$(PW1_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(PW1_CC) $(PW1_CFLAGS) -c $< -o $@

# Use 32-bit DirectPixelWriter.h on 1024x758 PW1 (97,024 B framebuffer > uint16_t max 65,535).
# -I$(PW1_HAL) is first in PW1_INCLUDES, so "Epub/converters/DirectPixelWriter.h" resolves to kindle-pw1-hal/.
$(PW1_BUILD)/$(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.o: $(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.cpp $(PW1_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	sed 's|#include "DirectPixelWriter.h"|#include "Epub/converters/DirectPixelWriter.h"|' $< > $@.gen.cpp && \
	$(PW1_CXX) $(PW1_CXXFLAGS) -I$(CP)/lib/Epub/Epub/converters -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW1_BUILD)/$(CP)/lib/Epub/Epub/blocks/ImageBlock.o: $(CP)/lib/Epub/Epub/blocks/ImageBlock.cpp $(PW1_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	$(PW1_CXX) $(PW1_CXXFLAGS) -c $< -o $@

package-pw1: $(PW1_BIN)

pw5: $(PW5_BIN)
	@rm -rf dist/kual-extensions/crosspoint-pw1
	@mkdir -p dist/kual-extensions/crosspoint-pw1/bin dist/kual-extensions/crosspoint-pw1/sleep
	cp -r kual-extension/crosspoint-pw1/* dist/kual-extensions/crosspoint-pw1/
	cp $(PW1_BIN) dist/kual-extensions/crosspoint-pw1/bin/crosspoint-pw1
	cp kual-extension/crosspoint/sleep/*.bmp dist/kual-extensions/crosspoint-pw1/sleep/
	chmod +x dist/kual-extensions/crosspoint-pw1/bin/*.sh dist/kual-extensions/crosspoint-pw1/bin/crosspoint-pw1
	@rm -rf dist/stage-pw1 && mkdir -p dist/stage-pw1
	cp -r dist/kual-extensions/crosspoint-pw1 dist/stage-pw1/crosspoint
	tar -czf dist/crosspoint-pw1-kual.tar.gz -C dist/stage-pw1 crosspoint
	@rm -rf dist/stage-pw1
	@echo "Packaged Kindle Paperwhite KUAL extension: dist/crosspoint-pw1-kual.tar.gz"
	@ls -lh dist/crosspoint-pw1-kual.tar.gz

# ---- Kindle Paperwhite 5 / SE rules (300 PPI Carta 1200 + MTK EPDC drivers) ----
PW5_MARGIN_SED := s@SETTINGS\.screenMargin@((SETTINGS.screenMargin * 300 + 83) / 167)@g

$(PW5_BIN): $(PW5_OBJS)
	@mkdir -p $(dir $@)
	$(PW5_CXX) $(PW5_OBJS) -o $(PW5_DEBUG) $(PW5_LDFLAGS)
	$(PW5_CXX) $(PW5_OBJS) -o $@ $(PW5_LDFLAGS) -Wl,-s
	@echo "Built Kindle Paperwhite 5 ARM binary: $@ (symbols: $(PW5_DEBUG))"
	@ls -lh $@ $(PW5_DEBUG)

$(PW5_BUILD)/$(CP)/src/activities/reader/EpubReaderActivity.o: $(CP)/src/activities/reader/EpubReaderActivity.cpp scripts/patch-k3-epub-reader.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3PageCache.h $(HAL)/Kindle3ReaderJump.h $(HAL)/Kindle3ReadingStats.h $(HAL)/Kindle3TextTone.h $(HAL)/NoteEditorActivity.h $(HAL)/PageHighlightsActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-epub-reader.py $< $@.gen0.cpp && \
	sed -e '$(PW5_MARGIN_SED)' $@.gen0.cpp > $@.gen.cpp && rm -f $@.gen0.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/settings/TextSettingsPreview.o: $(CP)/src/activities/settings/TextSettingsPreview.cpp
	@mkdir -p $(dir $@)
	@grep -q 'SETTINGS.screenMargin' $< || { echo "PW5 margin anchor missing in $<" >&2; exit 1; }
	sed -e '$(PW5_MARGIN_SED)' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/settings -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/reader/EpubReaderMenuActivity.o: $(CP)/src/activities/reader/EpubReaderMenuActivity.cpp scripts/patch-k3-reader-menu.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesStore.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-reader-menu.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/reader/ClipSelectionActivity.o: $(CP)/src/activities/reader/ClipSelectionActivity.cpp scripts/patch-k3-clip-selection.py $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clip-selection.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/reader/EpubReaderClippingListActivity.o: $(CP)/src/activities/reader/EpubReaderClippingListActivity.cpp scripts/patch-k3-clipping-list.py $(HAL)/Kindle3ClipNoteIntent.h $(HAL)/Kindle3NotesExport.h $(HAL)/Kindle3NotesStore.h $(HAL)/NoteEditorActivity.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-clipping-list.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/reader/DictionaryWordSelectActivity.o: $(CP)/src/activities/reader/DictionaryWordSelectActivity.cpp scripts/patch-k3-dict-popup.py $(HAL)/DictionaryPopupActivity.h $(HAL)/Kindle3ClipNoteIntent.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-dict-popup.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/library/LibraryListActivity.o: $(CP)/src/activities/library/LibraryListActivity.cpp scripts/patch-k3-library-files-tab.py $(HAL)/Kindle3BookUnread.h $(HAL)/Kindle3FinishedBooks.h $(HAL)/Kindle3HiddenBooks.h $(HAL)/KindleKeyboardInput.h $(PW5_HAL)/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-library-files-tab.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/library -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/boot_sleep/SleepActivity.o: $(CP)/src/activities/boot_sleep/SleepActivity.cpp scripts/patch-k3-sleep-screen.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-sleep-screen.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/boot_sleep -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/lib/EpdFont/TtfEpdFont.o: $(CP)/lib/EpdFont/TtfEpdFont.cpp $(HAL)/Kindle3TextTone.h $(HAL)/KindleUnicodeSpaceFallback.h scripts/patch-ttf-epdfont.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-ttf-epdfont.py kindle3-pw5 $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/main.o: $(CP)/src/main.cpp
	@mkdir -p $(dir $@)
	@grep -q 'millis() - lastMemPrint >= 10000' $< || { echo "PW5 MEM-log anchor missing in $<" >&2; exit 1; }
	sed -e 's@millis() - lastMemPrint >= 10000@false \&\& millis() - lastMemPrint >= 10000@' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/lib/GfxRenderer/GfxRenderer.o: $(CP)/lib/GfxRenderer/GfxRenderer.cpp
	@mkdir -p $(dir $@)
	@grep -q 'getSizeInPixels() \* compression' $< || { echo "PW5 line-height anchor missing in $<" >&2; exit 1; }
	sed -e 's@getSizeInPixels() \* compression@getSizeInPixels() * (270.0f / FONT_RASTER_DPI) * compression@' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/lib/GfxRenderer -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/lib/LibraryIndex/LibraryBuilder.o: $(CP)/lib/LibraryIndex/LibraryBuilder.cpp $(HAL)/Kindle3FileFilter.h
	@mkdir -p $(dir $@)
	sed -e 's@#include "LibraryBuilder.h"@#include "LibraryBuilder.h"\n#include "Kindle3FileFilter.h"@' \
	    -e 's@constexpr std::string_view ROOTS\[\] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@if (kindle3::file_filter::isSkippedLibraryDir(isNormalizedPath ? path : normalizeLibraryRootAliases(path))) return true; constexpr std::string_view ROOTS[] = {"fonts", "dictionaries", "plugins", "sleep", "sleep-overlay"};@' \
	    -e 's@return FsHelpers::checkFileExtension(path, "\.epub") || FsHelpers::checkFileExtension(path, "\.txt") ||@return kindle3::file_filter::isAllowedLibraryExtension(path); if (false) return FsHelpers::checkFileExtension(path, ".epub") || FsHelpers::checkFileExtension(path, ".txt") ||@' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/lib/LibraryIndex -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/activities/home/FileBrowserActivity.o: $(CP)/src/activities/home/FileBrowserActivity.cpp scripts/patch-k3-file-browser.py $(HAL)/Kindle3FileFilter.h $(HAL)/KindleTouch.h
	@mkdir -p $(dir $@)
	python3 scripts/patch-k3-file-browser.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/home -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Route CatalogScreens and MappedInputManager through PW5's 300-PPI HeaderBackTapTarget.h.
# MappedInputManager.cpp lives in $(CP)/src/, where quoted "components/HeaderBackTapTarget.h"
# would otherwise resolve to $(CP)/src/components/HeaderBackTapTarget.h (12px padding) before -I$(PW5_HAL).
$(PW5_BUILD)/$(CP)/src/components/CatalogScreens.o: $(CP)/src/components/CatalogScreens.cpp $(PW5_HAL)/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	sed 's|#include "HeaderBackTapTarget.h"|#include <components/HeaderBackTapTarget.h>|' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/components -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/src/MappedInputManager.o: $(CP)/src/MappedInputManager.cpp $(PW5_HAL)/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	@grep -q '#include "components/HeaderBackTapTarget.h"' $< || { echo "PW5 HeaderBackTapTarget anchor missing in $<" >&2; exit 1; }
	sed 's|#include "components/HeaderBackTapTarget.h"|#include <components/HeaderBackTapTarget.h>|' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Reuse FontDecompressor page slots for the same fontData across accumulating prewarm passes.
$(PW5_BUILD)/$(CP)/lib/EpdFont/FontDecompressor.o: $(CP)/lib/EpdFont/FontDecompressor.cpp scripts/patch-pw5-font-decompressor.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-pw5-font-decompressor.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/lib/EpdFont -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Scale the reader bottom toolbar (<, >, scrubber, tool icons, panel checkboxes) for 300 PPI.
$(PW5_BUILD)/$(CP)/src/activities/reader/ReaderToolbarUi.o: $(CP)/src/activities/reader/ReaderToolbarUi.cpp scripts/patch-pw5-reader-toolbar.py
	@mkdir -p $(dir $@)
	python3 scripts/patch-pw5-reader-toolbar.py $< $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities/reader -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Scale the top status-bar tap target for opening the frontlight/warmth panel to 300 PPI (44px -> 88px).
$(PW5_BUILD)/$(CP)/src/activities/ActivityManager.o: $(CP)/src/activities/ActivityManager.cpp $(PW5_HAL)/components/HeaderBackTapTarget.h
	@mkdir -p $(dir $@)
	@grep -q 'ty < 44 && !HeaderBackTapTarget::contains' $< || { echo "PW5 status-bar tap anchor missing in $<" >&2; exit 1; }
	sed 's|ty < 44 && !HeaderBackTapTarget::contains|ty < 88 \&\& !HeaderBackTapTarget::contains|' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/src/activities -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

# Use 32-bit DirectPixelWriter.h on 1236x1648 PW5 (254,616 B framebuffer > uint16_t max 65,535).
# Must appear BEFORE the generic $(PW5_BUILD)/%.o: %.cpp rule so GNU Make 3.81 matches it first.
$(PW5_BUILD)/$(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.o: $(CP)/lib/Epub/Epub/converters/%ToFramebufferConverter.cpp $(PW5_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	@grep -q '#include "DirectPixelWriter.h"' $< || { echo "PW5 DirectPixelWriter anchor missing in $<" >&2; exit 1; }
	sed 's|#include "DirectPixelWriter.h"|#include <Epub/converters/DirectPixelWriter.h>|' $< > $@.gen.cpp && \
	$(PW5_CXX) $(PW5_CXXFLAGS) -I$(CP)/lib/Epub/Epub/converters -c $@.gen.cpp -o $@ && rm -f $@.gen.cpp

$(PW5_BUILD)/$(CP)/lib/Epub/Epub/blocks/ImageBlock.o: $(CP)/lib/Epub/Epub/blocks/ImageBlock.cpp $(PW5_HAL)/Epub/converters/DirectPixelWriter.h
	@mkdir -p $(dir $@)
	$(PW5_CXX) $(PW5_CXXFLAGS) -c $< -o $@

$(PW5_BUILD)/$(HAL)/%.o: $(HAL)/%.cpp $(wildcard $(HAL)/*.h) $(wildcard $(PW5_HAL)/*.h) $(wildcard $(PW5_HAL)/components/*.h)
	@mkdir -p $(dir $@)
	$(PW5_CXX) $(PW5_CXXFLAGS) -c $< -o $@

$(PW5_BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(PW5_CXX) $(PW5_CXXFLAGS) -c $< -o $@

$(PW5_BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(PW5_CC) $(PW5_CFLAGS) -c $< -o $@

package-pw5: $(PW5_BIN)
	@rm -rf dist/kual-extensions/crosspoint-pw5
	@mkdir -p dist/kual-extensions/crosspoint-pw5/bin dist/kual-extensions/crosspoint-pw5/sleep
	cp -r kual-extension/crosspoint-pw5/* dist/kual-extensions/crosspoint-pw5/
	cp $(PW5_BIN) dist/kual-extensions/crosspoint-pw5/bin/crosspoint-pw5
	cp kual-extension/crosspoint/sleep/*.bmp dist/kual-extensions/crosspoint-pw5/sleep/
	chmod +x dist/kual-extensions/crosspoint-pw5/bin/*.sh dist/kual-extensions/crosspoint-pw5/bin/crosspoint-pw5
	@rm -rf dist/stage-pw5 && mkdir -p dist/stage-pw5
	cp -r dist/kual-extensions/crosspoint-pw5 dist/stage-pw5/crosspoint-pw5
	tar -czf dist/crosspoint-pw5-kual.tar.gz -C dist/stage-pw5 crosspoint-pw5
	@rm -rf dist/stage-pw5
	@echo "Packaged Kindle Paperwhite 5 KUAL extension: dist/crosspoint-pw5-kual.tar.gz"
	@ls -lh dist/crosspoint-pw5-kual.tar.gz

installer: $(K3_BIN) $(DX_BIN) $(PW1_BIN)
	CINDEROS_VERSION="$(CINDEROS_VERSION)" bash scripts/build-installer-payloads.sh

serve-installer: installer
	@echo "Serving CinderOS Web Installer at http://127.0.0.1:8080 (use Chrome/Edge)"
	python3 -m http.server 8080 --bind 127.0.0.1 --directory installer

clean:
	rm -rf build dist installer/payloads
