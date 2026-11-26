# CrossPoint Reader for Amazon Kindle Keyboard (3rd Generation)

A native Linux **ARMv5TE/ARMv6** port of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) for the **Amazon Kindle Keyboard (3rd Gen / codename "Luigi")** — verified running on real Kindle Keyboard 3 Wi-Fi (`B008`, `Linux 2.6.26-rt-lab126`).

Instead of replacing Amazon's locked bootloader or Linux 2.6.26 kernel, this port compiles CrossPoint Reader as a **single statically linked ARM musl ELF binary** (`crosspoint-kindle3`) that runs on top of the stock Kindle kernel via **KUAL** (or SSH), speaking directly to:
- **Display:** `/dev/fb0` (600×800 Pearl E-Ink, 4bpp packed grayscale) via Lab126 `einkfb` `FBIO_EINK_UPDATE_DISPLAY_AREA` ioctls with single-pass 4-level grayscale rendering and partial/full waveform refresh modes.
- **Input:** `/dev/input/event*` (`evdev`) with full Kindle Keyboard 3 FW 3.x (and FW 2.x fallback) key mappings.
- **Fonts:** Full `.cpfont` SD card font support AND native FreeType `.ttf`/`.otf`/`.ttc` vector font rendering with auto-hinting (`BOARD_HAS_PSRAM=1`, `FREEINK_FONT_ENABLE_AUTOHINT=1`) from `/mnt/us/fonts/` or `/mnt/us/.fonts/`.
- **Storage:** `/mnt/us` (the Kindle's USB mass storage drive; books, `.crosspoint` settings/caches, and custom fonts live directly there).
- **Battery & USB:** `/sys/devices/system/luigi_battery/luigi_battery0/battery_capacity` and `/sys/devices/platform/fsl-usb2-udc/charging`.
- **Crypto:** Self-contained RFC 1321 MD5, RFC 3174 SHA-1, and FIPS 180-4 SHA-256 (zero external OpenSSL dependency).

---

## Controls (Kindle Keyboard 3)

| Kindle Keyboard 3 Key | CrossPoint Action |
|---|---|
| **Left / Right Next Page** | Next page / Down |
| **Left / Right Prev Page** | Previous page / Up |
| **5-way D-Pad (Up / Down / Left / Right)** | Navigate menus, lists, tabs, and pages |
| **5-way Center Press / Enter / Space** | Confirm / Select *(inside text entry: physical QWERTY typing!)* |
| **Back / Del** | Back *(inside text entry: `Del` = Backspace, `Shift/Alt+Del` = Clear All)* |
| **Home** | CrossPoint Home Key (tap / double-tap / long-press configurable in Settings) |
| **Menu / Aa** | CrossPoint Power / Menu button (configurable in Settings → Controls → Power Button; hold-to-sleep disabled by default) |
| **Physical Power Slider (flick)** | **Real hardware suspend-to-RAM** via `powerd` (`goingToScreenSaver` → `SIGUSR1` displays CrossPoint's book-cover sleep screen; flick again to wake straight back to your page) |
| **Physical QWERTY (`A–Z`, `Shift`, `Alt+Q..P` = `1–0`, `Alt+A..M` = symbols, `Sym`)** | Direct physical typing in search, rename, URL, and password fields |
| **`R`** *(outside text entry)* | **Instant full-screen e-ink refresh** (`fx_update_slow` flashing waveform to clear ghosting anywhere) |
| **`Shift + U` or `Sym + U` (or `Alt + U`)** | **Direct USB Drive Mode** — mounts `/mnt/us` over USB via `volumd` without starting Amazon's Java UI; safely ejecting resumes CrossPoint immediately *(disabled inside text boxes)* |
| **`Shift + Back` or `Sym + Back` (or `Alt + Q`)** | **Cleanly exit CrossPoint back to stock Kindle OS / KUAL** *(in Native Boot mode, starts stock Kindle OS cleanly)* |

---

## Installation on a Jailbroken Kindle Keyboard 3

### Prerequisites
1. A jailbroken **Kindle Keyboard (3rd Gen)** with **KUAL** installed (standard MobileRead Kindle 3 jailbreak + KUAL).
2. Optional: USBNetwork/SSH if you want to run or debug from a terminal.

### Install via KUAL (Recommended)
1. Plug your Kindle Keyboard 3 into your computer over USB.
2. Copy the `dist/kual-extensions/crosspoint/` folder into the Kindle's `extensions/` directory so the layout on the Kindle is:
   ```text
   /mnt/us/extensions/crosspoint/
   ├── config.xml
   ├── menu.json
   └── bin/
       ├── launch.sh
       └── crosspoint-kindle3
   ```
   *(Or extract `dist/crosspoint-kindle3-kual.tar.gz` into `/mnt/us/extensions/`.)*
3. Drop your `.epub`, `.txt`, `.xtc`, or `.bmp` files anywhere under `/mnt/us/` (for example `/mnt/us/books/`).
4. Eject the Kindle, open **KUAL**, and select **CrossPoint Reader → Start CrossPoint Reader**.
5. Press **`Shift + Back`** (or **`Sym + Back`**) at any time to exit cleanly and restore the stock Kindle interface.

### Native Boot — Boot Directly into CrossPoint (Skip Amazon Kindle UI)
You can make your Kindle Keyboard 3 boot straight into CrossPoint Reader in ~10–15 seconds without loading KUAL or Amazon's Java UI (`cvm`/`framework`):

1. Open **KUAL → CrossPoint Reader → Enable Native Boot (Skip Kindle UI)** and restart the Kindle (**Menu → Settings → Menu → Restart**).
2. **Sleep / Wake:** Flick the physical **Power slider** (or hold **Menu**) to display CrossPoint's book-cover sleep screen and enter real hardware suspend-to-RAM via `powerd`; flick again to wake straight back to your open page.
3. **Add books over USB without Amazon's UI:** Press **`Shift + U`** (or **`Sym + U`**), plug in your USB cable, copy books to `/books/`, and safely eject — CrossPoint resumes automatically.
4. **Return to stock Kindle OS anytime:** Press **`Shift + Back`** (or **`Sym + Back`**) to exit CrossPoint and start stock Kindle OS.
5. **Restore stock boot:** Run **KUAL → CrossPoint Reader → Disable Native Boot (Restore Stock)** (or delete `/extensions/crosspoint/native_boot` over USB). `/etc/init.d/framework` is never modified — only the `/etc/rc5.d/S95framework` symlink is wrapped with automatic boot-loop fallback.

### Run via SSH (Optional)
```sh
/mnt/us/extensions/crosspoint/bin/launch.sh --debug
```
Debug output is saved to `/mnt/us/extensions/crosspoint/crosspoint.log`.

---

## Environment Variables (Advanced / Troubleshooting)

- `CROSSPOINT_STORAGE_ROOT=/mnt/us` — Override the root folder for books and `.crosspoint/`.
- `CROSSPOINT_K3_FB=/dev/fb0` — Override the framebuffer device path.
- `CROSSPOINT_K3_FB_POLARITY=normal` — Flip 4bpp framebuffer polarity if a device expects `0xF = white, 0x0 = black` instead of Lab126 `einkfb`'s default `0x0 = white, 0xF = black`.
- `CROSSPOINT_K3_INPUT=/dev/input/event0:/dev/input/event1` — Explicitly specify colon-separated evdev nodes instead of auto-scanning `/dev/input/event0..7`.
- `CROSSPOINT_K3_GRAB=1` — Issue `EVIOCGRAB` on opened input devices.
- `CROSSPOINT_K3_DUMP_FB=/tmp/frame` — Save 600×800 grayscale PGM screenshots on every screen refresh (great for headless QEMU testing).
- `CROSSPOINT_K3_SCRIPT="1000:DOWN;1100:DOWN_UP;2000:QUIT"` — Drive automated headless testing.

---

## Building from Source

```bash
# 0. Initialize upstream submodules, download Zig 0.14.0, and generate i18n/HTML headers
./scripts/setup.sh

# 1. Cross-compile static ARMv5TE binary for Kindle Keyboard 3 (uses Zig 0.14.0)
make -j$(nproc) kindle3
# -> build/crosspoint-kindle3 (stripped) + build/crosspoint-kindle3.debug

# 2. Package ready-to-copy KUAL extension + tarball
make package
# -> dist/kual-extensions/crosspoint/
# -> dist/crosspoint-kindle3-kual.tar.gz

# 3. Build x86_64 desktop 600x800 SDL2 preview simulator
make -j$(nproc) sim
# -> build/crosspoint-kindle3-sim
```

### Architecture Overview

```text
kindle3-hal/
├── BoardConfig.h                       # KindleKeyboard3 profile (800x600 panel, Home key, no touch/frontlight)
├── EInkDisplay.h                       # 800x600 panel buffer geometry
├── EinkFb.h                            # Lab126 einkfb ioctl & update_area_t definitions
├── HalClock_kindle3.cpp                # Real Linux RTC/system clock & timezone support
├── HalDisplay_kindle3.cpp              # /dev/fb0 4bpp/8bpp mmap + einkfb partial/full/gray refresh
├── HalGPIO_kindle3.cpp                 # /dev/input/event* evdev input + Kindle 3 keymap + QWERTY + Power slider
├── HalPowerManager.h                   # Power manager interface (including readBatteryPercentage)
├── HalPowerManager_kindle3.cpp         # Real battery reporting + hardware sleep handoff (exit code 42)
├── BatteryMonitor.h                    # luigi_battery / yoshi_battery sysfs reader
├── FirmwareBoardTag_kindle3.cpp        # Board tag ("kindle3")
├── KeyboardEntryActivity_kindle3.cpp   # Physical QWERTY keyboard hook for CrossPoint text entry
├── KindleKeyboardInput.h               # Thread-safe physical keyboard event queue
├── KindleCompat.h                      # std::from_chars float/double shim for musl libc++
├── KindleCrypto.h                      # Self-contained MD5, SHA-1, SHA-256 (zero OpenSSL)
├── MD5Builder.h / WolfsslCrypto.h / mbedtls/sha256.h / wolfssl/wolfcrypt/hash.h
├── arm_linux_atomics.c                 # ARMv5TE __sync_* helpers via Linux __kuser_cmpxchg (0xffff0fc0)
├── esp_heap_caps.h                     # Heap/PSRAM helper shim (unlocks FreeType TTF vector fonts)
└── kindle3_main.cpp                    # Entry point, /mnt/us default root, crash logger, sleep hook, 10ms loop

kual-extension/crosspoint/
├── config.xml                          # KUAL extension metadata
├── menu.json                           # KUAL menu (Start, No Framework, Debug, Enable/Disable Native Boot)
└── bin/
    ├── launch.sh                       # /var/tmp re-exec, powerd goingToScreenSaver->SIGUSR1 sleep loop, Shift+U volumd USB Drive Mode
    ├── native-boot.sh                  # True native boot handoff (clears boot progressbar, boot-loop guard, launches without framework)
    ├── autostart-ctl.sh                # One-click KUAL installer/uninstaller wrapping /etc/rc5.d/S95framework safely
    └── autostart.sh                    # Legacy post-framework auto-start script
```

---

## Hardware Notes & Limitations

- **Verified on real Kindle Keyboard 3 Wi-Fi (`B008`, `Linux 2.6.26-rt-lab126 armv6l`):** Launches from KUAL v2.7.37 (with renewed 2025 MKK developer certificates), opens `/dev/fb0` and all 3 `/dev/input/event*` devices, renders 4-level grayscale e-ink output, and loads `.cpfont` and `.ttf`/`.otf` fonts from `/mnt/us/fonts/`.
- **Why ARMv5TE (`-mcpu=arm926ej_s`):** Kindle 3's stock `2.6.26-rt-lab126` kernel on ARM1136 r0 (`HWCAP_TLS = 0`, no `clrex`) has a 2.6.26 `restore_user_regs` dummy-`strex` bug that corrupts `r0` whenever user space holds an exclusive reservation (`ldrex`) across a copy-on-write page fault. Compiling with `zig c++ -target arm-linux-musleabi -mcpu=arm926ej_s -static` and [arm_linux_atomics.c](kindle3-hal/arm_linux_atomics.c) routes all musl, `libc++`, and C++ atomics through the kernel's `__kuser_cmpxchg` (`0xffff0fc0`) helper with zero user-mode `ldrex`/`strex` instructions, matching Amazon's own system binaries.
- **Wi-Fi / HTTPS:** CrossPoint's built-in local HTTP/WebDAV transfer server works over Kindle's existing Wi-Fi connection (`http://<kindle-ip>:8080/`). Outbound HTTPS features (OPDS/KOReader Sync over TLS) rely on a system `curl` binary with modern TLS, which stock Kindle 3 does not ship by default (plain HTTP endpoints or a modern static `curl` in `PATH` work).
