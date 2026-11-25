# Native Boot Plan: CrossPoint Reader as Primary OS UI on Kindle Keyboard 3

## Objective

Configure the **Amazon Kindle Keyboard (3rd Gen / Wi-Fi `B008`, `Linux 2.6.26-rt-lab126 armv6l`)** to boot **directly into CrossPoint Reader** from SysV init — **without loading KUAL and without ever starting Amazon's Java UI (`cvm` / `framework`)** — while preserving:

1. **Real hardware suspend-to-RAM** via Kindle 3's `powerd` (weeks of standby battery, keypad locked while asleep, CrossPoint's book-cover sleep screen retained on `/dev/fb0`, instant wake back to the open page).
2. **Fast, clean USB book transfer** (either via a direct USB Drive Mode shortcut or clean fallback to stock Kindle OS).
3. **100% brick-proof recoverability** (zero blocking in SysV init, automatic fallback to stock `/etc/init.d/framework` on error/crash, instant exit chord to stock Kindle OS, and a one-click KUAL/USB disable switch).

---

## Context & Existing Codebase

Repository: `skuthus/crosspoint-kindle` (run `./scripts/setup.sh` first on a fresh clone to fetch submodules, Zig 0.14.0, and generated CrossPoint headers).

Key existing files:
- `Makefile` — Builds static ARMv5TE musl ELF `build/crosspoint-kindle3` (`-mcpu=arm926ej_s` + `kindle3-hal/arm_linux_atomics.c` via `__kuser_cmpxchg` `0xffff0fc0` to avoid the Linux 2.6.26 ARMv6 `restore_user_regs` dummy-`strex` bug). **Never change `-mcpu=arm926ej_s` back to `arm1136jf_s`.**
- `kindle3-hal/HalGPIO_kindle3.cpp` — Evdev input for Kindle 3 (`/dev/input/event0..7`), physical QWERTY typing, Power slider (`KEY_POWER = 116`) sleep trigger, exit chords (`Alt+Q`, `Sym+Back`, `Shift+Back`), and `HalGPIO::startDeepSleep()` which calls `sync()` and `_exit(42)`.
- `kindle3-hal/kindle3_main.cpp` — Main loop (`setup()`/`loop()`), crash signal logger, and `enterDeepSleep(false)` dispatch when `gpio.consumeSimulatorSleepRequest()` fires.
- `kual-extension/crosspoint/bin/launch.sh` — Re-execs from `/var/tmp/crosspoint-launch.sh`, manages `cvm`/`framework`/`volumd`/`powerd`, and runs the `RC=42` hardware sleep-wake loop.
- `kual-extension/crosspoint/bin/autostart.sh` & `autostart-ctl.sh` — Current `S99crosspoint` auto-start (runs *after* `S95framework`, then stops `framework`).
- `kual-extension/crosspoint/menu.json` — KUAL menu entries.

On-device constraints (verified on this exact Kindle Keyboard 3):
- Kernel: `Linux 2.6.26-rt-lab126 armv6l`, SysV init (NOT upstart), rootfs `/` mounted read-only by default (`mntroot rw` / `mntroot ro`).
- Storage: `/mnt/us` (FAT32, mounted on host at `/run/media/skuthus/Kindle`). Always run `sync && udisksctl unmount -b "$DEV" && udisksctl power-off -b "/dev/$DISK"` after copying files so the Kindle's `fsl-usb2-udc` USB controller never hangs.
- Do not modify upstream `crosspoint-reader/` — keep all Kindle 3 code in `kindle3-hal/` and `kual-extension/`.

---

## Phased Execution Plan

### Phase 0 — Read-Only On-Device Discovery (MANDATORY BEFORE EDITING `/etc/`)

Do **not** assume exact `/etc/rc5.d/` symlink numbers, watchdog behavior, or how `S*framework` stops the boot progress bar. First add a temporary read-only diagnostic script (invoked once from KUAL) that writes `/mnt/us/extensions/crosspoint/sysinfo.log`:

1. Create `kual-extension/crosspoint/bin/inspect-boot.sh` and wire a temporary KUAL menu item `"Inspect Boot Init (Read-Only)"`:
   ```sh
   #!/bin/sh
   OUT="/mnt/us/extensions/crosspoint/sysinfo.log"
   {
     echo "=== UNAME ==="; uname -a
     echo "=== RC5.D ==="; ls -la /etc/rc5.d/
     echo "=== RCS.D ==="; ls -la /etc/rcS.d/
     echo "=== FRAMEWORK SCRIPT ==="; cat /etc/init.d/framework 2>/dev/null || true
     echo "=== PS ==="; ps w 2>/dev/null || ps
     echo "=== POWERD STATE ==="; lipc-get-prop com.lab126.powerd state 2>&1 || true; powerd_test -s 2>&1 || true
     echo "=== VOLUMD PROPS ==="; lipc-probe -v com.lab126.volumd 2>&1 || true
     echo "=== PROGRESSBAR ==="; ls -la /etc/init.d/*progress* /etc/init.d/*splash* /etc/init.d/*watchdog* 2>/dev/null || true
   } > "$OUT" 2>&1
   sync
   command -v eips >/dev/null 2>&1 && eips 2 38 "Saved sysinfo.log"
   ```
2. Deploy to Kindle, have the user tap **Inspect Boot Init (Read-Only)** in KUAL, reconnect USB, and read `sysinfo.log`.
3. From `sysinfo.log`, record the exact ground truth for this Kindle:
   - Exact `/etc/rc5.d/S<NN>framework` symlink name and target.
   - What `/etc/init.d/framework` does before/around launching `cvm` (especially how it clears/stops the boot progress bar, unlocks keypad, initializes `einkfb`, or signals boot completion to any watchdog/monit daemon).
   - Whether any watchdog daemon monitors `cvm` or `/etc/init.d/framework`.
   - Exact `com.lab126.volumd` LIPC properties for triggering USB Drive Mode without `cvm` (e.g., `driveModeState`).

---

### Phase 1 — Verify `powerd` Suspend-to-RAM Without `framework` (`cvm`)

Before touching `/etc/rc5.d/`, test the already-deployed **"Start CrossPoint (No Framework)"** + `--debug` mode on the real Kindle:
1. Run CrossPoint with `--framework-stop --debug`.
2. Flick the physical Power slider to trigger sleep (`exit 42`), wait 20 seconds (confirming screen holds CrossPoint's book cover and D-pad presses do nothing), then flick the Power slider to wake.
3. Exit with `Alt+Q` / `Sym+Back`, reconnect USB, and inspect `/mnt/us/extensions/crosspoint/crosspoint.log`:
   - Confirm `powerd` transitioned cleanly through `Screen Saver` -> `Ready to suspend` -> `Suspended` -> `outOfScreenSaver` with `cvm` completely stopped.
   - If `powerd` did **not** suspend or `lipc-wait-event` behaved differently without `cvm`, adjust `do_hardware_sleep()` in `kual-extension/crosspoint/bin/launch.sh` (e.g., handling `readyToSuspend` or falling back to `echo mem > /sys/power/state` with keypad lock via `/proc/keypad` & `/proc/fiveway`) and re-verify before moving to Phase 2.

---

### Phase 2 — Add Direct USB Drive Mode Shortcut (`Alt + U`, Exit Code `43`)

When Amazon's `framework` (`cvm`) never boots, the user should be able to mount `/mnt/us` over USB **without** having to boot Amazon's slow Java UI every time they add a book:

1. **`kindle3-hal/HalGPIO_kindle3.cpp`**:
   - Outside text-input mode (`!textActive`), add an `Alt + U` (`altHeld && code == 22`) chord that logs `[K3-INPUT] USB drive mode requested (exit 43)`, flushes/syncs, and exits cleanly with code **`43`** (distinct from `0` = return to stock Kindle OS, and `42` = real hardware sleep).
   - *(Optional polish: render a brief "USB Drive Mode — Eject safely to resume CrossPoint" message on `/dev/fb0` before `_exit(43)`.)*
2. **`kual-extension/crosspoint/bin/launch.sh`**:
   - Handle `RC=43` in the main `while true` loop:
     1. `sync` and `cd /` (CRITICAL: release working directory on `/mnt/us` so `volumd` can cleanly unmount `/mnt/us`!).
     2. Copy/keep `crosspoint-kindle3` only referenced after remount; `launch.sh` is already running from `/var/tmp/crosspoint-launch.sh`, so zero open FDs remain on `/mnt/us`.
     3. Resume `volumd` (`killall -CONT volumd`).
     4. Trigger USB Mass Storage using the exact `volumd` property confirmed in Phase 0 (typically `lipc-set-prop -i com.lab126.volumd driveModeState 1`, or wait for `usbConfigured` -> `driveModeState`).
     5. Display status via `eips` ("USB Drive Mode active. Safely eject to return to CrossPoint.").
     6. Wait via `lipc-wait-event com.lab126.volumd driveModeStateChanged` (or poll until `/mnt/us/extensions/crosspoint/bin/crosspoint-kindle3` is mounted again after ejection).
     7. Pause `volumd` (`killall -STOP volumd`), `cd "$CROSSPOINT_STORAGE_ROOT"`, and `continue` the loop to immediately relaunch CrossPoint (with newly copied books ready to index!).
   - If `volumd` refuses to enter USBMS without `framework` on this FW 3.x build, fall back cleanly to exiting `launch.sh` and starting `/etc/init.d/framework start` (which always brings up native USB Drive Mode).

---

### Phase 3 — Implement True Native Boot Hook (Replacing `S<NN>framework` Safely)

**Design Principle: NEVER modify or overwrite `/etc/init.d/framework`.** Only intercept the `/etc/rc5.d/` symlink with a tiny, audited wrapper `/etc/init.d/crosspoint-boot` that either boots CrossPoint natively or delegates verbatim to `/etc/init.d/framework`.

1. **Create `/etc/init.d/crosspoint-boot`** (installed by `autostart-ctl.sh enable-native`):
   ```sh
   #!/bin/sh
   # Native boot wrapper for CrossPoint Reader on Kindle Keyboard 3.
   # Replaces /etc/rc5.d/S<NN>framework symlink; /etc/init.d/framework stays untouched.
   case "$1" in
     start)
       # Run handoff in background so SysV init NEVER blocks or hangs.
       if [ -f /mnt/us/extensions/crosspoint/bin/native-boot.sh ]; then
         /bin/sh /mnt/us/extensions/crosspoint/bin/native-boot.sh >/dev/null 2>&1 &
       else
         exec /etc/init.d/framework start
       fi
       ;;
     stop|restart|*)
       exec /etc/init.d/framework "$@"
       ;;
   esac
   exit 0
   ```
   *(Double-check from Phase 0 `sysinfo.log`: if `/etc/rc5.d/` expects anything synchronous before `S<NN>framework` returns — e.g. stopping `progressbar` or touching a boot-complete flag — handle that exact line identically to `/etc/init.d/framework`.)*

2. **Create `kual-extension/crosspoint/bin/native-boot.sh`**:
   - **Step 1 (Wait for `/mnt/us` + `powerd`):** Poll up to 12 seconds (1s interval) for `[ -f /mnt/us/extensions/crosspoint/bin/launch.sh ] && pidof powerd >/dev/null 2>&1`.
   - **Step 2 (Check enable/escape flags):**
     - If `/mnt/us/extensions/crosspoint/native_boot` does **NOT** exist, OR `/mnt/us/extensions/crosspoint/disable_autostart` **DOES** exist, OR `bin/crosspoint-kindle3` is missing:
       `exec /etc/init.d/framework start` (transparent normal Amazon Kindle boot!).
   - **Step 3 (Boot-loop protection):**
     - Check `/var/tmp/crosspoint-boot-attempts`; if CrossPoint already crashed within 5 seconds of starting on this boot, do NOT retry — `exec /etc/init.d/framework start` immediately!
   - **Step 4 (Stop boot progress bar cleanly):**
     - Perform whatever minimal screen/boot cleanup Phase 0 revealed `/etc/init.d/framework` does (e.g., stopping `progressbar` / `showlog` so it doesn't paint over `/dev/fb0`, unlocking `/proc/keypad` and `/proc/fiveway`).
   - **Step 5 (Launch CrossPoint natively):**
     - Run `/bin/sh /mnt/us/extensions/crosspoint/bin/launch.sh --native-boot` (where `--native-boot` means: do NOT call `/etc/init.d/framework stop` on startup because `framework` was never started, AND on exit `cleanup()` ALWAYS runs `/etc/init.d/framework start` so pressing `Alt+Q` / `Sym+Back` / `Shift+Back` — or any unexpected crash — drops you cleanly into stock Kindle OS!).

3. **Update `kual-extension/crosspoint/bin/autostart-ctl.sh`**:
   - Support clean subcommands:
     - `enable-native`:
       1. Auto-detect exact framework symlink in `/etc/rc5.d/` (e.g., `S95framework` — abort with `eips` error if not found or already wrapped without backup).
       2. `mntroot rw`
       3. Save original symlink basename to `/etc/crosspoint-boot.orig` (e.g., `S95framework`).
       4. Write `/etc/init.d/crosspoint-boot` (`chmod 755`).
       5. Remove any old `/etc/rc5.d/S99crosspoint` / `/etc/init.d/crosspoint`.
       6. Replace `/etc/rc5.d/$ORIG_LINK` symlink target with `/etc/init.d/crosspoint-boot`.
       7. `sync && mntroot ro`
       8. `rm -f "$EXTDIR/disable_autostart" && touch "$EXTDIR/native_boot" && sync`
       9. Display `"CrossPoint Native Boot: ENABLED (next reboot)"` via `eips`.
     - `disable`:
       1. `rm -f "$EXTDIR/native_boot" "$EXTDIR/autostart"`
       2. `mntroot rw`
       3. Read `/etc/crosspoint-boot.orig` (default `S95framework`), restore `ln -sf /etc/init.d/framework "/etc/rc5.d/$ORIG_LINK"`.
       4. Remove `/etc/init.d/crosspoint-boot`, `/etc/crosspoint-boot.orig`, `/etc/rc5.d/S99crosspoint`, `/etc/init.d/crosspoint`.
       5. `sync && mntroot ro`
       6. Display `"CrossPoint Native Boot: DISABLED (stock boot)"` via `eips`.
   - Update `kual-extension/crosspoint/menu.json` with clear entries:
     - `Start CrossPoint Reader`
     - `Start CrossPoint (Debug Log)`
     - `Enable Native Boot (Skip Kindle UI)` (`autostart-ctl.sh enable-native`)
     - `Disable Native Boot (Restore Stock)` (`autostart-ctl.sh disable`)

---

### Phase 4 — Verification Checklist (In Exact Order)

1. **Host verification:**
   - `sh -n` on every script in `kual-extension/crosspoint/bin/*.sh`.
   - `make -j$(nproc) kindle3 package` builds cleanly with zero errors.
   - `llvm-objdump -d build/crosspoint-kindle3.debug | grep -E "ldrex|strex"` shows **only** the 2 unreachable `__a_cas_v6`/`__a_cas_v7` stubs (zero user-mode `ldrex`/`strex`).
   - `qemu-arm-static` smoke test confirms normal boot, sleep exit `42`, and quit exit `0`.
2. **Pre-enable dry run on real Kindle:**
   - Verify Phase 0 `sysinfo.log` matches every assumption in `native-boot.sh` and `autostart-ctl.sh`.
   - Verify Phase 1 hardware sleep/wake works reliably with `framework` stopped (`crosspoint.log` shows `powerd` suspend + `outOfScreenSaver` wake).
   - Verify `Alt+U` USB Drive Mode (Phase 2) cleanly mounts on host and returns to CrossPoint on safe eject.
3. **Live Native Boot test on real Kindle:**
   - Enable via **KUAL → CrossPoint Reader → Enable Native Boot (Skip Kindle UI)**.
   - Reboot Kindle (`Alt+Shift+R` or Settings → Restart).
   - Confirm:
     - Boots straight into CrossPoint in ~10–15s with **no Amazon Home screen and no KUAL**.
     - Flicking the Power slider enters real hardware suspend-to-RAM with CrossPoint's book cover on screen; flicking again wakes straight back to the page.
     - Pressing `Alt+U` enters USB Drive Mode (and ejecting resumes CrossPoint).
     - Pressing `Alt+Q` / `Sym+Back` / `Shift+Back` cleanly exits CrossPoint and boots stock Amazon Kindle OS.
     - Running **KUAL → CrossPoint Reader → Disable Native Boot (Restore Stock)** cleanly restores stock boot on next reboot.
4. **Cleanup & Git Push:**
   - Remove the temporary Phase 0 `inspect-boot.sh` menu item (or keep it tucked at the bottom as a debug utility).
   - Update `README.md` with Native Boot + `Alt+U` USB Drive Mode docs.
   - Commit and push to `skuthus/crosspoint-kindle`.

---

## Recovery / Safety Guarantees

| Failure Mode | Automatic Recovery |
|---|---|
| CrossPoint binary missing or corrupted | `native-boot.sh` falls through to `exec /etc/init.d/framework start` (stock Kindle OS) |
| CrossPoint crashes at startup | `launch.sh` `trap cleanup EXIT` starts `/etc/init.d/framework start` + resumes `volumd` (never bootloops) |
| Need stock Kindle OS / KUAL anytime | Tap `Alt+Q`, `Sym+Back`, or `Shift+Back` -> exits CrossPoint and starts stock Kindle OS |
| Need to disable Native Boot from PC | Enter USB mode (`Alt+U` or exit to Kindle OS) and delete `/extensions/crosspoint/native_boot` (or create `disable_autostart`) |
| Init script bug | `/etc/init.d/framework` is never modified; `autostart-ctl.sh disable` restores the exact original `/etc/rc5.d/` symlink |
