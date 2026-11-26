# Kindle Voyage — Planned Feature Roadmap

Follow-up enhancements queued for future work on the Amazon Kindle Voyage (`icewine` / `wario`, 1072×1448 @ 300 PPI) port of CrossPoint Reader:

---

## 1. Auto Frontlight (Ambient Light Sensor + Nightlight)
- **Hardware:** MAX44009 Ambient Light Sensor (`max44009_int`, IRQ 366) exposed via `com.lab126.powerd` (`alsLux`, `flAuto`, `alsNightlightEn`).
- **Goal:** Add **Auto Frontlight** (and optional **Nightlight** gradual dim) toggles in **Settings → Display** (persisted under `/.crosspoint/`), backed by Voyage's native `powerd` auto-brightness or a smooth `alsLux` curve, while preserving manual override whenever the user adjusts brightness directly.

## 2. PagePress Sensitivity & Haptic Feedback Strength
- **Hardware:** `fsr_keypad` (`/dev/input/event2`) pressure bezels + Voyage haptic motor, controlled via `com.lab126.deviced` / sysfs (`fsrkeypadEnable`, sensitivity, and haptic intensity properties — probe `lipc-probe -v com.lab126.deviced` & `/sys/devices/platform/fsr_keypad.0/` on device).
- **Goal:** Expose **PagePress Sensitivity** (`Low` / `Medium` / `High`) and **Haptic Feedback** (`Off` / `Low` / `Medium` / `High`) in **Settings → Controls**, persisted under `/.crosspoint/` and re-applied on boot & wake from suspend.

## 3. Left-Edge Frontlight Swipe Gesture (In-Book)
- **Hardware:** `cyttsp4_mt` multi-touch (`/dev/input/event1`).
- **Goal:** Recognize vertical drag gestures starting inside the left edge strip (e.g., `x < 80 px` in portrait) while reading an ebook to smoothly step frontlight brightness up/down on the fly (with a lightweight brightness indicator and without triggering a page turn or menu).

## 4. Two-Finger Pinch to Resize Reader Font (In-Book)
- **Hardware:** `cyttsp4_mt` dual-slot multi-touch tracking (`ABS_MT_SLOT` 0 & 1).
- **Goal:** Track Euclidean distance change between two simultaneous touch points in `HalGPIO_voyage.cpp` (distinguishing pinch-in / pinch-out from a stationary 2-finger full-screen refresh tap) to step `SETTINGS.fontPointSize` down/up on the fly while reading.

## 5. Offline Dictionaries
- **Support:** CrossPoint already supports offline dictionaries in `/mnt/us/dictionaries/`.
- **Goal:** Verify CrossPoint's dictionary format/lookup flow on Kindle Voyage, install a clean offline English dictionary (e.g., WordNet / Wiktionary) into `/mnt/us/dictionaries/`, and verify long-press word lookup renders cleanly at 300 PPI.
