# Kindle Keyboard 3 ("Luigi") Optimization, Battery & Polish Roadmap

A prioritized implementation record for pushing CrossPoint Reader on **Kindle Keyboard 3 (ARM1136 @ 532 MHz, 600×800 167 PPI Pearl E-Ink, FW 3.x)** to the physical hardware limits of responsiveness, typography crispness, boot speed, and multi-week battery life.

---

## Shipped & Hardware-Verified (`B008A0A000241337`)

### Baseline Optimizations (`271efe7`)
- [x] Single-pass full-frame grayscale rendering (`STRIP_ROWS = gh`: 17 passes → 3 passes per AA page turn)
- [x] Direct sequential row-major 4bpp white-skipping blitter into `/dev/fb0` (~25× faster blitting)
- [x] Background 1-slot e-ink `ioctl` worker thread (overlaps `progress.bin` writes, prewarming, and input with glass refresh)
- [x] `fx_update_fast` (~220 ms DU) for pure-B/W UI menus & non-AA pages; `fx_update_full` for changed full refreshes; `fx_update_slow` reserved for manual `R` clears
- [x] Full in-RAM TTF font residency (≤ 4 MB) — zero flash seeks during glyph rasterization
- [x] Instant `poll()` evdev wake + `LOG_LEVEL=1` + `kMinManualTurnGapMs = 40` + tuned `ondemand` CPU governor (`up_threshold=20`, `sampling_rate_min`)

### Phase 1 — Battery Life, Wireless & Boot Speed (Completed)
- [x] **Hardware Wi-Fi Toggle & Default-Off Airplane Mode** (`Kindle3Radio.h`, `SettingsActivity_kindle3.cpp`, `launch.sh`): Wi-Fi defaults to Off (`/.crosspoint/wifi_enabled.txt`) via asynchronous `com.lab126.cmd wirelessEnable 0` with live **Settings → Network → Wi-Fi** toggle.
- [x] **Adaptive Idle `poll()` Timeout** (`kindle3_main.cpp`, `HalGPIO_kindle3.cpp`): Uses `15 ms` cadence only while input or background builds/pre-renders are active; drops to `250 ms` kernel `poll()` when idle (~16× fewer idle CPU wakeups, <0.1 ms keypress wake).
- [x] **Safe Background Slimming** (`launch.sh`): Pauses non-D-Bus `crond` while reading (restored on exit/reboot) without ever `SIGSTOP`ping LIPC/D-Bus daemons so `powerd` sleep stays 100% reliable.
- [x] **Debounced `progress.bin` Writes** (`scripts/patch-k3-epub-reader.py`, `HalGPIO_kindle3.cpp`, `kindle3_main.cpp`): Defers intra-chapter FUSE+vfat progress writes by `1.5 s` with guaranteed immediate flush on chapter change, sleep, exit, or USB mode.
- [x] **30-Second Cached Battery Reads** (`HalPowerManager_kindle3.cpp`): Eliminates per-turn sysfs `open`/`read`/`close` overhead.
- [x] **Early Parallel Native Boot (`S01crosspoint-early`)** (`autostart-ctl.sh`, `native-boot.sh`, `launch.sh`, `SettingsActivity_kindle3.cpp`): Launches CrossPoint at the very start of `/etc/rc5.d/` (calling `platform_startup_end` to clear `RCS_FLAGS_SYSTEM_STARTUP` so neither `update_boot_progress()` nor `set_boot_progress()` ever paints over CrossPoint) while keeping 100% stock `/etc/rc5.d/` (`powerd`, `volumd`) intact in the background — achieving **~15 s cold boot from power-off** and **45 s full reboot** (down from 1m 21s / ~2m 15s stock) with working Power slider sleep and USB Drive Mode!

### Phase 2 — Maximum Computational Speed (Completed)
- [x] **4-Slot Bidirectional 4bpp Page Cache (`N-1`, `N`, `N+1`, `N+2`)** (`Kindle3PageCache.h`, `HalDisplay_kindle3.cpp`, `scripts/patch-k3-epub-reader.py`): Pre-renders `N+1` & `N+2` off-screen into 240 KB 4bpp Pearl buffers and retains `N` in LRU cache (~1.2 MB total), making both forward rapid double-taps and backward turns **~0.5 ms `memcpy` hits** (even on periodic full refreshes).
- [x] **Tight Dirty-Rect Partial E-Ink Updates + Zero-Diff Skip** (`HalDisplay_kindle3.cpp`): 32-bit word-wise 240 KB shadow diff (~0.25 ms) crops `fx_update_fast`/`fx_update_partial` transfers to the exact 8-pixel-aligned changed bounding box (and skips `ioctl` completely on identical no-op repaints), making menus, lists, and checkboxes feel dramatically snappier.
- [x] **Full Binary Hardware VFPv2 FPU** (`Makefile`): Compiled all 296 K3 object files with `-mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp` (**3,002 VFPv2 instructions**, **0 NEON**, **0 compiler `ldrex`/`strex`** — verified on `hwcap=0x1d7`).
- [x] **Native Host-Arch Zig Toolchain** (`Makefile`, `scripts/setup.sh`, `scripts/build-dropbear-voyage.sh`): Auto-selects native `zig-linux-aarch64-0.14.0` on ARM64 Linux hosts (eliminating `qemu-x86_64-static` emulation; incremental builds dropped from minutes to **~4 seconds**!).

### Phase 3 — Typography Crispness & Visual Polish (Completed)
- [x] **Native TrueType Hinting + OpenType CFF (`.otf`)** (`Makefile`): Enabled `-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1 -DFREEINK_FONT_ENABLE_CFF=1` for crisp 167 PPI grid-fitted Bookerly/Caecilia and native `.otf` support.
- [x] **Live Font Weight (`0`..`+5`) & Text Contrast (`Light`..`Max`)** (`Kindle3TextTone.h`, `SdCardFontSystem_kindle3.cpp`, `TextSettingsActivity_kindle3.cpp`, `SettingsActivity_kindle3.cpp`, `HalDisplay_kindle3.cpp`): Real FreeType outline emboldening + tunable 4bpp Pearl AA tone curves in both **Aa → Style** (live preview) and **Settings → Reader**.
- [x] **Ebook-Only Library & File Browser Filter** (`Kindle3FileFilter.h`, `Makefile`, `SettingsActivity_kindle3.cpp`): Hides Kindle system directories, `extensions/`, `fonts/`, `.sdr/` sidecars, logs, and non-ebook clutter by default (toggleable via **Settings → General → Show All Files**).
- [x] **In-App Boot, USB & Power Controls** (`SettingsActivity_kindle3.cpp`, `launch.sh`): Added **Parallel Boot**, **USB Drive Mode**, **Restart CrossPoint**, **Exit to Kindle**, **Reboot Kindle**, and **Power Down** (clean blank-screen `poweroff` via exit code `46`) under **Settings → General**.

### Phase 4 — Pinnacle Tier Upgrades (Completed & Hardware-Verified)
- [x] **Instant In-RAM Suspend/Resume (~0.4–0.6 s Wake)** (`kindle3_main.cpp`, `HalDisplay_kindle3.cpp`, `HalGPIO_kindle3.cpp`, `launch.sh`): Keeps CrossPoint, RAM-resident fonts, open EPUB, and the 4-slot page cache alive across real `powerd` hardware suspend-to-RAM; wakes by blitting the saved 240 KB 4bpp page back in ~0.4 ms with zero process restart or reload.
- [x] **Adaptive Skim Waveform (Auto-DU ~220 ms)** (`HalDisplay_kindle3.cpp`): Automatically switches AA page turns to hardware DU (`fx_update_fast`, ~220 ms) when rapid-flipping within 650 ms, staying in crisp 4-level AA grayscale (`fx_update_partial`) for normal reading.
- [x] **Zero-Stall Background Next-Chapter Pre-Indexing (`spine + 1`)** (`scripts/patch-k3-epub-reader.py`): Incrementally builds the next chapter's `.sec` cache in the background when within the final 2 pages of a chapter (yielding immediately on any keypress).
- [x] **EPUB RAM Page-Cache Pre-Warmer** (`scripts/patch-k3-epub-reader.py`): Asynchronously warms opened EPUBs (≤ 8 MB) into Linux's 256 MB RAM page cache via `POSIX_FADV_WILLNEED` + sequential read.
- [x] **Splash-Free Native Boot** (`BootActivity_kindle3.cpp`, `HalDisplay_kindle3.cpp`, `launch.sh`): Skips the transient splash screen on Native Boot and promotes the very first painted frame to `fx_update_full` so the Amazon tree boot screen clears cleanly on entry.
- *(Note: `-flto=thin` was evaluated and intentionally excluded because Zig 0.14.0's LTO `compiler-rt` overrides musl's runtime `__aeabi_read_tp` with CP15 `cr13`, which returns `0` on Kindle 3's Linux 2.6.26 kernel lacking `HWCAP_TLS`.)*
