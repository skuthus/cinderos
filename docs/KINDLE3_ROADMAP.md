# Kindle Keyboard 3 ("Luigi") Optimization, Battery & Polish Roadmap

A prioritized implementation plan to push CrossPoint Reader on **Kindle Keyboard 3 (ARM1136 @ 532 MHz, 600×800 167 PPI Pearl E-Ink, FW 3.x)** to the physical hardware limits of responsiveness, typography crispness, and multi-week battery life.

---

## Already Shipped (Baseline `271efe7`)
- Single-pass full-frame grayscale rendering (`STRIP_ROWS = gh`: 17 passes → 3 passes per AA page turn)
- Direct sequential row-major 4bpp white-skipping blitter into `/dev/fb0` (~25× faster blitting)
- Background 1-slot e-ink `ioctl` worker thread (overlaps `progress.bin` writes, prewarming, and input with glass refresh)
- `fx_update_fast` (~220 ms DU) for pure-B/W UI menus & non-AA pages; `fx_update_full` for changed full refreshes; `fx_update_slow` reserved for manual `R` clears
- Full in-RAM TTF font residency (≤ 4 MB) — zero flash seeks during glyph rasterization
- Instant `poll()` evdev wake + `LOG_LEVEL=1` + `kMinManualTurnGapMs = 40` + tuned `ondemand` CPU governor (`up_threshold=20`, `sampling_rate_min`)

---

## Phase 1 — Battery Life & Kindle OS Slimming (Highest Priority)

### 1.1 Hardware Wi-Fi / Wireless Radio Toggle & Default-Off Airplane Mode
- **Current status:** Wi-Fi is **not** disabled by default on K3, and there is currently no hardware Wi-Fi On/Off toggle in K3 Settings (`launch.sh` and `native-boot.sh` leave `com.lab126.cmd wirelessEnable` in whatever state Kindle OS left it).
- **Plan:**
  - Add a dedicated `HalWiFi_kindle3.cpp` (or radio control helper) using `lipc-set-prop com.lab126.cmd wirelessEnable 0|1` (and `wan` off on 3G `B006` models) + real `wlan0` / `wpa_cli` support.
  - Add **Settings → Network → Wi-Fi** (`On` / `Off`) persisted in `/.crosspoint/wifi_enabled.txt`, **defaulting to `Off`** on launch / Native Boot so the radio never burns battery scanning in the background.

### 1.2 Adaptive Idle `poll()` Timeout (15×–30× Fewer Idle CPU Wakeups)
- **Current status:** `kindle3_main.cpp` calls `waitForEvents(15)`, waking the ARM1136 ~66 times/second even while sitting motionless on a page.
- **Plan:**
  - Use `15 ms` timeout only while keys are held (`rawInputActive()`), within 500 ms of recent activity, or during active background chapter builds; otherwise ramp to `250–500 ms`.
  - `poll()` still wakes in **<0.1 ms** the instant any physical button is pressed, while letting the ARM1136 stay in deep `WFI` clock-gated sleep between turns.

### 1.3 Trim Unnecessary Kindle OS Background Daemons
- **Current status:** Native Boot already skips Java `framework`/`cvm` (massive RAM & battery win), and `launch.sh` pauses `cvm` + `volumd`. However, SysV init (`/etc/rc5.d/`) still runs Amazon telemetry/sync/media daemons (`tmd`, `phd`, `audioServer`, `browserd`, `wand`, `crond`, `syslog-ng` periodic log rotation).
- **Plan:**
  - Inspect running processes on the live K3 (`ps w`) in Native Boot vs KUAL mode.
  - Pause/stop non-essential Amazon background daemons while CrossPoint is active (keeping `powerd`, `dbus-daemon`, `lipc-daemon`, and `volumd` when USB is needed), and cleanly restore them on `Exit to Kindle`.
  - Disable unused hardware LEDs / audio codecs if powered when idle.

### 1.4 Debounced `progress.bin` Writes on Rapid Flipping
- **Plan:** Avoid writing `progress.bin` to FUSE+vfat flash on every single rapid page flip when skimming 5–10 pages in a row; debounce saves by ~1.5 s after the last turn (and flush immediately on sleep, exit, or USB handoff).

---

## Phase 2 — Maximum Computational Speed ("Faster Than Stock Kindle 3")

### 2.1 Background Next-Page Pre-Render Cache (The Ultimate Speedup)
- **Idea:** While the user reads Page `N`, render Page `N+1` (and optionally `N-1`) into a pre-packed **240 KB 4bpp buffer** in RAM (K3 has 256 MB RAM — 240 KB is 0.1%).
- **Result:** Pressing **Next Page** becomes a **~0.5 ms `memcpy` into `/dev/fb0` + immediate `ioctl`**, dropping CPU turn overhead to effectively **0 ms** — hitting the physical speed limit of the Pearl e-ink glass (~220 ms non-AA / ~400 ms AA).

### 2.2 Hardware VFPv2 FPU Compilation (`-mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp`)
- **Verified:** Zig 0.14.0 emits real VFPv2 instructions (`vmla.f32`, `vldr`, `vmov`) with **0 `ldrex`/`strex`** instructions (keeping the Linux 2.6.26 `__kuser_cmpxchg` safety guarantee 100% intact) and full `musleabi` ABI compatibility.
- **Plan:** Verify `vfp` in K3 `/proc/cpuinfo` (`AT_HWCAP`), then enable `-mcpu=arm926ej_s+vfp2 -mfloat-abi=softfp` for K3 builds to accelerate all float layout, CSS scaling, progress math, and image tone-mapping.

### 2.3 Skip Redundant `PrewarmScope` Walk for Warm Resident TTF Fonts
- **Plan:** When using a 100% RAM-resident TTF font whose glyph cache already covers Latin/ASCII, avoid doing an extra full `page->render()` tree walk before the BW pass (cutting 4 total passes → 3, or 2 → 1 when AA is off!).

### 2.4 Fast-Path `GfxRenderer::drawPixel` / Glyph Blit for Portrait Orientation
- **Plan:** Check profiling logs (`CROSSPOINT_K3_PROFILE=1`) to see if `GfxRenderer::drawGlyph` per-pixel rotation is still a measurable chunk of `bw_render` / `gray_lsb` / `gray_msb`; if so, optimize the hot 1bpp/2bpp glyph span blit.

---

## Phase 3 — Typography Crispness & Visual Polish (Bringing Voyage Upgrades to K3)

### 3.1 Native TrueType Hinting + OpenType CFF (`.otf`) Support
- **Current status:** K3 currently builds with only `-DFREEINK_FONT_ENABLE_AUTOHINT=1`, whereas Voyage also enables `-DFREEINK_FONT_ENABLE_NATIVE_HINTING=1` and `-DFREEINK_FONT_ENABLE_CFF=1`.
- **Plan:** Enable both flags for K3 so hinted fonts (Bookerly, Caecilia, Literata) snap sharply to the 167 PPI pixel grid and `.otf` fonts (OpenDyslexic, Adobe/Source CFF fonts) render natively.

### 3.2 Live Font Weight (`0`..`+5`) & Text Contrast (`Light`..`Max`) Controls
- **Plan:** Port `VoyageTextTone.h` (`embolden26_6` FreeType outline emboldening + tunable 4bpp Pearl AA gray levels `kNibbleDark` / `kNibbleLight`) to K3 in **Aa → Style** and **Settings → Reader**. On a 167 PPI Pearl panel, `+1`/`+2` Font Weight and high-contrast AA curves make serif body text noticeably darker and crisper.

### 3.3 Clean Ebook-Only Library & File Browser Filter
- **Plan:** Port `VoyageFileFilter.h` (`Show All Files` toggle in **Settings → General**, default Off) to K3 to hide `extensions/`, `fonts/`, `system/`, `.sdr/` sidecars, logs, and non-ebook clutter.

### 3.4 In-App Power & USB Menu (`Settings → General`)
- **Plan:** Add **USB Drive Mode**, **Restart CrossPoint**, **Exit to Kindle**, and **Reboot Kindle** rows to K3's **Settings → General** (complementing the existing `Shift+U` / `Shift+Back` keyboard shortcuts).

---

## Suggested Execution Order (Next Session)
1. **Phase 1.1 + 1.2** (Wi-Fi radio toggle defaulting Off + adaptive idle `poll()` timeout) → immediate, huge battery win.
2. **Phase 3.1 + 3.2** (Native TrueType hinting + `.otf` + Font Weight & Text Contrast) → biggest visual crispness upgrade on 167 PPI Pearl.
3. **Phase 2.1 + 2.2** (Next-page 4bpp pre-render cache + hardware VFPv2) → zero-CPU-latency page turns.
4. **Phase 1.3 + 3.3 + 3.4** (Live K3 daemon audit + ebook-only file filter + in-app USB/power menu).
