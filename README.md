# CrossPoint Reader for Amazon Kindle

Native Linux ports of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) for jailbroken **Amazon Kindle** e-readers — verified running on real hardware for:

1. **Amazon Kindle Voyage** (`icewine` / `wario`, 1072×1448 @ 300 PPI Carta E-Ink, FW 5.13.6, `Linux 3.0.35-lab126`, i.MX6SL Cortex-A9)
2. **Amazon Kindle Keyboard (3rd Generation)** (`luigi`, 600×800 @ 167 PPI Pearl E-Ink, `B008`, `Linux 2.6.26-rt-lab126`, ARM1136)
3. **Amazon Kindle DX / DX Graphite** (`nell` / `mario`, 824×1200 @ 150 PPI 9.7" Pearl E-Ink, `B009`, `Linux 2.6.22.19-lab126`, i.MX31 ARM1136)

Instead of replacing Amazon's locked bootloader or kernel, each target compiles CrossPoint Reader as a **single statically linked ARM musl ELF binary** that runs on top of the stock Kindle kernel via **KUAL**, **Native Boot**, or **SSH**, keeping the upstream `crosspoint-reader/` submodule completely untouched.

---

## Amazon Kindle Voyage

### Hardware Integration
- **Display:** `/dev/fb0` (1072×1448 @ 300 PPI Carta, 8bpp grayscale `mmap`) via Lab126 `mxcfb` (`MXCFB_SEND_UPDATE`) with Carta optical-gamma tone ramp, fast non-blocking `GC16_FAST` page turns (~250–280 ms), single-pass anti-aliased grayscale rendering, and on-demand flashing `GC16 FULL` screen refresh.
- **300-PPI Scaling, Crisp Fonts & Weight/Contrast:** Tuned 300-PPI UI chrome (`2.1×`), crisp UI typography (`1.7×`), `2×` reader font & margin scaling, `48×48` reader toolbar icons, FreeType native TrueType v40 bytecode hinting (`FREEINK_FONT_ENABLE_NATIVE_HINTING=1`) + OpenType CFF `.otf` support (`FREEINK_FONT_ENABLE_CFF=1`), and configurable **Font Weight** (`0`..`+5` real FreeType outline emboldening) and **Text Contrast** (`Light`..`Max` optical AA curve) in both **Aa → Style** and **Settings → Reader**. Preloads **Noto Sans**, **Noto Serif**, **OpenDyslexic**, and **Ubuntu** out of the box.
- **Input:** Multi-touch capacitive touchscreen (`cyttsp4_mt`), WhisperTouch **PagePress** side bezel buttons (`fsr_keypad`, auto-enabled via `deviced`), and physical **Power** button (`max77696-onkey`) + magnetic Hall-sensor cover sleep/wake.
- **Frontlight:** Direct single-channel hardware frontlight control (`/sys/class/backlight/max77696-bl/brightness` & `powerd flIntensity`).
- **Real Wi-Fi & Standalone SSH:** Real Kindle Voyage Wi-Fi scanning/connection backed by `wpa_cli -i wlan0` and `com.lab126.wifid`, plus a **self-contained static Dropbear v2025.87 Wi-Fi SSH server** (zero KOReader dependency) toggled directly inside **Settings → Network → Wi-Fi SSH Server**.
- **Sleep, Auto-USB, Library Filter & Lifecycle:** Real hardware suspend-to-RAM (`/sys/power/state mem`) preserving CrossPoint's 300-PPI book-cover/custom sleep screens with instant first-press Power button wake, detached **Auto-USB Drive Mode** handoff on USB plug-in, clean ebook-only library & file filtering by default (hiding Kindle system folders, `.sdr` sidecars, logs, and screenshots — toggleable via **Settings → General → Show All Files**), and in-app **Restart CrossPoint / Exit to Kindle / Reboot Kindle** controls.
- **Seamless Kindle Store & Book Handoff:** Legitimately downloaded Amazon Kindle Store books (`.kfx` / `.azw3` / `.mobi` / `.tpz` cataloged in `/var/local/cc.db`) appear natively alongside your EPUBs in **Library**, **Home** (with official cover thumbnails), **Recent Books**, and **Files**, clearly marked with a right-aligned **`Kindle`** badge (toggleable anytime via **Settings → Library → Show Kindle Books**). You can also open Amazon's native Kindle Store directly via **Settings → Library → Open Kindle Store** (new downloads auto-index when you return). Tapping a Kindle book or the Store hands off directly to Amazon's unmodified reader/store in ~2 seconds via **Warm-Pause** (`SIGSTOP`/`SIGCONT`, 0% CPU while reading in CrossPoint, zero DRM bypass); tapping **← Library / Home** blanks cleanly and returns straight back to CrossPoint automatically.

### Controls (Kindle Voyage)

| Input / Gesture | CrossPoint Action |
|---|---|
| **Tap / Swipe on screen** | Full upstream CrossPoint touch UI, page turns, menus, and on-screen keyboard |
| **Left / Right PagePress Bezels** | Next page / Previous page (`fsr_keypad`) |
| **2-Finger or 3-Finger Tap** *(anywhere)* | **Instant full-screen e-ink refresh** (flashing `GC16 FULL` waveform to clear ghosting without turning pages) |
| **Physical Power Button / Magnetic Cover** | **Real hardware suspend-to-RAM** with CrossPoint's book-cover sleep screen; press again or open cover to wake immediately |
| **Plug in USB Cable** | **Auto-USB Drive Mode** — cleanly exits to Kindle USB export; safely ejecting resumes CrossPoint automatically |
| **Settings → General → Restart / Exit / Reboot** | Reload CrossPoint (picks up updated binaries over SSH), exit back to stock Kindle OS, or reboot Kindle |
| **Settings → Network → Wi-Fi** | Toggle Kindle Voyage hardware Wi-Fi radio On/Off (real Airplane Mode / battery saving; stops SSH when Off) |
| **Settings → Network → Wi-Fi SSH Server** | Toggle standalone Wi-Fi SSH (`ssh root@<kindle-ip> -p 2222`, blank password; falls back to `2223` if `2222` is occupied) |

### Custom Fonts on Kindle Voyage
Place custom `.ttf` / `.otf` / `.ttc` font families under **`/mnt/us/.fonts/<FamilyName>/`** (recommended — the leading dot hides them from stock Kindle FW 5.x, which otherwise renames colliding TTFs in `/mnt/us/fonts/` to `*.ttf_incompatible` on boot). CrossPoint scans `/.fonts/`, `/fonts/` (automatically grouping loose variant files by family name), and `/extensions/crosspoint/fonts/preloaded/`.

### Installation & Native Boot (Kindle Voyage)
1. Copy `dist/kual-extensions/crosspoint-voyage/` to `/mnt/us/extensions/crosspoint/` (or extract `dist/crosspoint-voyage-kual.tar.gz` into `/mnt/us/extensions/`):
   ```text
   /mnt/us/extensions/crosspoint/
   ├── config.xml
   ├── menu.json
   ├── crosspoint-autostart.conf
   ├── fonts/
   └── bin/
       ├── launch.sh
       ├── crosspoint-voyage
       ├── dropbear
       ├── ssh-ctl.sh
       ├── usb-handoff.sh
       ├── kindle-handoff.sh
       ├── autostart-ctl.sh
       └── inspect-voyage.sh
   ```
2. Open **KUAL → CrossPoint Reader → Launch CrossPoint**.
3. **Native Boot (Optional):** Run **KUAL → CrossPoint Reader → Enable Native Boot (Replaces Primer)** and reboot. Your Voyage boots straight into CrossPoint via Upstart (`/etc/upstart/crosspoint-autostart.conf`, cleanly disabling Primer's `koreader-autostart.conf` if present).
   - Return to stock Kindle OS anytime via **Settings → General → Exit to Kindle**.
   - Restore stock boot via **KUAL → CrossPoint Reader → Disable Native Boot (Restore Stock)**.

---

## Amazon Kindle Keyboard (3rd Generation)

### Hardware Integration
- **Display & Speed:** `/dev/fb0` (600×800 Pearl E-Ink, 4bpp packed grayscale) via Lab126 `einkfb` `FBIO_EINK_UPDATE_DISPLAY_AREA` ioctls with direct row-major white-skipping 4bpp blitting, **tight 8-pixel-aligned dirty-rect partial updates** (+ zero-diff no-op skip) for ultra-snappy UI/list scrolling, single-pass 4-level grayscale rendering (`STRIP_ROWS = gh`), a **4-slot bidirectional 4bpp page cache** (`N-1`, `N`, `N+1`, `N+2` — ~0.5 ms CPU turn latency forward & backward), **adaptive skim DU waveform** (auto-switches to ~220 ms `fx_update_fast` when rapid-flipping within 650 ms, crisp 4-level AA for normal reading), **background next-chapter pre-indexing** (`spine + 1` in the last 2 pages), **EPUB RAM page-cache pre-warming** (`POSIX_FADV_WILLNEED` + ≤ 8 MB background warm), background e-ink `ioctl` worker thread, and **hardware VFPv2 FPU** compilation (`-mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp`, zero user-mode `ldrex`/`strex`).
- **Input, Instant Wake, Battery & Wireless:** `/dev/input/event*` (`evdev`) with **adaptive idle `poll()`** (`15 ms` active → `250 ms` idle for ~16× fewer idle CPU wakeups, <0.1 ms keypress wake), **instant In-RAM Suspend/Resume** (~0.4–0.6 s Power slider wake keeping fonts, open book, and 4-slot page cache warm across real hardware suspend-to-RAM), full Kindle Keyboard 3 FW 3.x (and FW 2.x fallback) key mappings, physical QWERTY text entry, **default-off Wi-Fi / Airplane Mode** with live **Settings → Network → Wi-Fi** toggle (`com.lab126.cmd wirelessEnable`), debounced `progress.bin` flash writes (~1.5 s with guaranteed flush on chapter change/sleep/exit/USB), 30 s cached battery reads, and fast-ramping tuned `ondemand` CPU scaling (`up_threshold=20`, `sampling_rate_min`).
- **Fonts & Typography Polish:** Full `.cpfont` SD card font support AND native FreeType `.ttf`/`.otf`/`.ttc` vector font rendering with **native TrueType hinting** (`FREEINK_FONT_ENABLE_NATIVE_HINTING=1`), **OpenType CFF (`.otf`)** (`FREEINK_FONT_ENABLE_CFF=1`), full in-RAM font residency (≤ 4 MB) from `/mnt/us/fonts/` or `/mnt/us/.fonts/`, and live **Font Weight** (`0`..`+5` FreeType outline emboldening) & **Text Contrast** (`Light`..`Max` 4bpp Pearl AA levels) in both **Aa → Style** and **Settings → Reader**.
- **Library Filter, Boot & Lifecycle:** Clean ebook-only Library & File Browser filter by default (hiding `system/`, `extensions/`, `fonts/`, `.sdr/`, logs — toggleable via **Settings → General → Show All Files**), in-app **Parallel Boot (`S01`) / USB Drive Mode / Restart CrossPoint / Exit to Kindle / Reboot Kindle / Power Down** controls, and **Splash-Free Early Parallel Native Boot** (`S01crosspoint-early`, **~15 s** cold boot from power-off / ~45 s full reboot vs ~2m 15s stock, cleanly suppressing the boot progress bar via `platform_startup_end` while keeping 100% stock `rc5.d` `powerd` sleep & `volumd` USB intact).
- **Storage & Power:** `/mnt/us` storage root, `/sys/devices/system/luigi_battery/luigi_battery0/battery_capacity`, and `/sys/devices/platform/fsl-usb2-udc/charging`.
- **Crypto:** Self-contained RFC 1321 MD5, RFC 3174 SHA-1, and FIPS 180-4 SHA-256 (zero external OpenSSL dependency).

### Controls (Kindle Keyboard 3)

| Kindle Keyboard 3 Key | CrossPoint Action |
|---|---|
| **Left / Right Next Page** | Next page / Down |
| **Left / Right Prev Page** | Previous page / Up |
| **5-way D-Pad (Up / Down / Left / Right)** | Navigate menus, lists, tabs, and pages |
| **Volume Up / Down** | Disabled by default (opt-in page turn via **Settings → Controls → Volume Keys Turn Pages**) |
| **5-way Center Press / Enter / Space** | Confirm / Select *(inside text entry: physical QWERTY typing!)* |
| **Back / Del** | Back *(inside text entry: `Del` = Backspace, `Shift/Alt+Del` = Clear All)* |
| **Home** | CrossPoint Home Key (tap / double-tap / long-press configurable in Settings) |
| **Menu / Aa** | CrossPoint Power / Menu button (configurable in Settings → Controls → Power Button; hold-to-sleep disabled by default) |
| **Physical Power Slider (flick)** | **Real hardware suspend-to-RAM** via `powerd` (`goingToScreenSaver` → `SIGUSR1` displays CrossPoint's book-cover sleep screen; flick again to wake straight back to your page) |
| **Physical QWERTY (`A–Z`, `Shift`, `Alt+Q..P` = `1–0`, `Alt+A..M` = symbols, `Sym`)** | Direct physical typing in search, rename, URL, and password fields |
| **`R`** *(outside text entry)* | **Instant full-screen e-ink refresh** (`fx_update_slow` flashing waveform to clear ghosting anywhere) |
| **`Shift + U` or `Sym + U` (or `Alt + U`)** | **Direct USB Drive Mode** — mounts `/mnt/us` over USB via `volumd` without starting Amazon's Java UI; safely ejecting resumes CrossPoint immediately *(disabled inside text boxes)* |
| **`Shift + Back` or `Sym + Back` (or `Alt + Q`)** | **Cleanly exit CrossPoint back to stock Kindle OS / KUAL** *(in Native Boot mode, starts stock Kindle OS cleanly)* |

### Installation & Native Boot (Kindle Keyboard 3)
1. Copy `dist/kual-extensions/crosspoint/` into `/mnt/us/extensions/` (or extract `dist/crosspoint-kindle3-kual.tar.gz` into `/mnt/us/extensions/`).
2. Drop `.epub`, `.txt`, `.xtc`, or `.bmp` books anywhere under `/mnt/us/` (e.g. `/mnt/us/books/`).
3. Open **KUAL → CrossPoint Reader → Start CrossPoint Reader**.
4. **Native Boot & Early Parallel Boot (Optional):** Select **KUAL → CrossPoint Reader → Enable Native Boot (Skip Kindle UI)** (or toggle **Settings → General → Parallel Boot** inside CrossPoint) and restart. CrossPoint launches at `/etc/rc5.d/S01crosspoint-early` (**~15 s** cold boot from power-off / ~45 s full reboot) while keeping 100% of stock `rc5.d` (`powerd`, `volumd`) intact. Restoring stock boot via KUAL (or deleting `/extensions/crosspoint/native_boot` over USB) cleanly unwraps both `S01crosspoint-early` and `S95framework` without modifying `/etc/init.d/framework`.

---

## Amazon Kindle DX / DX Graphite (9.7", 824×1200)

Shares the entire Kindle 3 Pinnacle engine (`kindle-dx-hal/` 824×1200 overlay + `kindle3-hal/`) with dedicated hardware tuning for **Kindle DX Graphite (`B009`, `Linux 2.6.22.19-lab126`, i.MX31 ARM1136, `hwcap=0x1d7`)**:
- **Native 824×1200 4bpp Pearl E-Ink:** 32-bit framebuffer indexing ([DirectPixelWriter.h](kindle-dx-hal/Epub/converters/DirectPixelWriter.h) for the 123,600-byte 1bpp buffer), `Linux 2.6.22`-compatible `einkfb` waveform handling (`fx_update_partial` dirty-rect transfers + direct `FBIO_EINK_UPDATE_DISPLAY` full-panel refreshes), forced full-screen clean flash on **`R`**, automatic UI → book transition flash, Every-5-pages default refresh cadence, and **Dark** default text contrast for aging 9.7" Pearl panels.
- **Full K3 Pinnacle Speed & Battery Parity:** Hardware VFPv2 FPU (`-mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp`), 4-slot bidirectional 4bpp page cache (`N-1`, `N`, `N+1`, `N+2`), background next-chapter pre-indexing, EPUB RAM pre-warmer, `MX31` instant 532 MHz awake performance (restored to `ondemand` before sleep), `gasgauge-info` / `charger/vbatt` battery & USB telemetry, opt-in **Volume Keys Turn Pages** (default Off), instant in-RAM Power slider suspend/resume, direct USB Drive Mode, **Power Down**, and **Splash-Free Early Parallel Native Boot (`S01crosspoint-early`)**.

---

## Building from Source

```bash
# 0. Initialize upstream submodules, download Zig 0.14.0, and generate i18n/HTML headers
./scripts/setup.sh

# ---- Amazon Kindle Voyage (ARMv7-A Cortex-A9 without NEON) ----
make -j$(nproc) voyage
# -> build/crosspoint-voyage (stripped) + build/crosspoint-voyage.debug

make package-voyage
# -> builds standalone static Dropbear SSH (if needed), bundles preloaded fonts, and outputs:
# -> dist/kual-extensions/crosspoint-voyage/
# -> dist/crosspoint-voyage-kual.tar.gz

# ---- Amazon Kindle Keyboard 3 (ARMv5TE+VFPv2, 600x800) ----
make -j$(nproc) kindle3
# -> build/crosspoint-kindle3 (stripped) + build/crosspoint-kindle3.debug

make package
# -> dist/kual-extensions/crosspoint/
# -> dist/crosspoint-kindle3-kual.tar.gz

# ---- Amazon Kindle DX / DX Graphite (ARMv5TE+VFPv2, 824x1200) ----
make -j$(nproc) kindledx
# -> build/crosspoint-kindledx (stripped) + build/crosspoint-kindledx.debug

make package-dx
# -> dist/kual-extensions/crosspoint-dx/
# -> dist/crosspoint-kindledx-kual.tar.gz

# ---- Desktop 600x800 SDL2 Preview Simulator ----
make -j$(nproc) sim
# -> build/crosspoint-kindle3-sim
```

### Architecture Overview

```text
kindle-voyage-hal/                      # Kindle Voyage (1072x1448 @ 300 PPI, ARMv7-A no-NEON)
├── BoardConfig.h / EInkDisplay.h       # 1448x1072 panel geometry, touch + frontlight capabilities
├── MxcFb.h / VoyageScale.h             # Lab126 mxcfb ioctls & 300-PPI scaling ratios
├── HalDisplay_voyage.cpp               # /dev/fb0 8bpp mmap, fast white-skip blitter, GC16_FAST / GC16 FULL
├── HalGPIO_voyage.cpp                  # cyttsp4_mt touch, 2/3-finger refresh, PagePress, Power, Auto-USB
├── HalFrontlight_voyage.cpp            # max77696-bl + powerd frontlight driver
├── HalPowerManager_voyage.cpp          # Battery + hardware sleep (RC=42) & USB handoff (RC=43)
├── HalWiFi_voyage.cpp / WiFi.h         # Real wlan0 wpa_cli + com.lab126.wifid driver
├── UITheme_voyage.cpp                  # 300-PPI scaled Lyra / Base / Rounded / Covers themes
├── SdCardFontRegistry_voyage.cpp       # Loose family grouping + /.fonts, /fonts, preloaded scanning
├── SdCardFontSystem_voyage.cpp         # 300-PPI UI/reader font defaults + UI Font Size setting
├── ReaderToolbarUi_voyage.cpp          # 2x (48x48) reader bottom toolbar icons & hit targets
├── EpubReaderActivity_voyage.cpp       # 2x scaled margins + single-pass AA grayscale rendering
├── BootActivity_voyage.cpp / SleepActivity_voyage.cpp  # 2x (240x240) logos & non-overlapping labels
├── SettingsActivity_voyage.cpp         # UI Font Size, Wi-Fi & SSH toggles, Restart / Exit / Reboot
├── VoyageKindleBooks.h / VoyageKindleHandoff.cpp       # cc.db Kindle catalog, covers, & ~2s reader handoff
└── voyage_main.cpp                     # Entry point, /mnt/us root, crash logger, sleep/USB hooks

kindle3-hal/                            # Kindle Keyboard 3 (600x800 @ 167 PPI, ARMv5TE)
├── BoardConfig.h / EInkDisplay.h / EinkFb.h
├── HalDisplay_kindle3.cpp / HalGPIO_kindle3.cpp / HalClock_kindle3.cpp
├── HalPowerManager_kindle3.cpp / BatteryMonitor.h / KeyboardEntryActivity_kindle3.cpp
├── KindleCompat.h / KindleCrypto.h / arm_linux_atomics.c / kindle3_main.cpp
└── UITheme_kindle3.cpp / SdCardFontSystem_kindle3.cpp / SettingsActivity_kindle3.cpp

kual-extension/
├── crosspoint-voyage/                  # Kindle Voyage KUAL + Upstart native boot + Dropbear SSH scripts
└── crosspoint/                         # Kindle Keyboard 3 KUAL + S95framework native boot scripts

scripts/
├── setup.sh                            # Submodule init, Zig 0.14.0 download, i18n/HTML codegen
└── build-dropbear-voyage.sh            # Reproducible static ARMv7-A (no NEON) Dropbear v2025.87 builder
```

---

## Hardware Notes & Constraints

- **Kindle Voyage (`-mcpu=cortex_a9-neon`):** The Freescale i.MX6SL ("Wario") SoC has a Cortex-A9 with VFPv3-D16 and **no NEON** unit. Both `crosspoint-voyage` and the bundled static `dropbear` binary are compiled with `-mcpu=cortex_a9-neon` so zero illegal NEON instructions are ever emitted.
- **Kindle Keyboard 3 (`-mcpu=arm926ej_s`):** Kindle 3's stock `2.6.26-rt-lab126` kernel on ARM1136 r0 (`HWCAP_TLS = 0`, no `clrex`) has a `restore_user_regs` dummy-`strex` bug that corrupts `r0` across COW page faults if user space executes `ldrex`/`strex`. Compiling with `-mcpu=arm926ej_s` and [arm_linux_atomics.c](kindle3-hal/arm_linux_atomics.c) routes all musl/`libc++`/C++ atomics through the kernel's `__kuser_cmpxchg` (`0xffff0fc0`) helper, matching Amazon's own binaries.
- **Headless / Debug Environment Variables:**
  - `CROSSPOINT_STORAGE_ROOT=/mnt/us` — Override the root folder for books and `.crosspoint/`.
  - `CROSSPOINT_VOYAGE_DUMP_FB=/tmp/frame` / `CROSSPOINT_K3_DUMP_FB=/tmp/frame` — Dump grayscale PGM frames on every refresh (useful for QEMU verification).
  - `CROSSPOINT_K3_SCRIPT="1000:DOWN;1100:DOWN_UP;2000:QUIT"` — Automated headless input testing.
