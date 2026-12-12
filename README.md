# CinderOS

**A fast e-reader OS for Kindles.**

<p align="center">
  <img src="website/assets/kindle-home.png" width="300" alt="A Kindle Keyboard running CinderOS, showing the Home screen with The Time Machine currently reading and the reading ledger" />
</p>

CinderOS turns Amazon Kindles into crisp, modern EPUB readers with a ~15-second cold boot, bundled editorial typography, an offline English dictionary, and a single-file Web Installer — without touching the bootloader, kernel, or your books, and **100% reversible back to stock Kindle OS**.

> **[Launch the CinderOS Web Installer →](https://skuthus.github.io/cinderos/install/)**

---

## Supported Devices

| Device | Serial Prefix | Display | Firmware | Install Flow | Status |
|---|---|---|---|---|---|
| **Kindle Keyboard (3rd Gen) — Wi-Fi** | `B008` | 600×800 · 167 PPI | FW 3.2.1 – 3.4.3 *(FW 3.0–3.2: 2-step)* | **1-Step Stock `.bin`** | Hardware Verified |
| **Kindle Keyboard (3rd Gen) — 3G (US)** | `B006` | 600×800 · 167 PPI | FW 3.2.1 – 3.4.3 *(FW 3.0–3.2: 2-step)* | **1-Step Stock `.bin`** | Beta *(uses identical K3 binary)* |
| **Kindle Keyboard (3rd Gen) — 3G (UK/EU)** | `B00A` | 600×800 · 167 PPI | FW 3.2.1 – 3.4.3 *(FW 3.0–3.2: 2-step)* | **1-Step Stock `.bin`** | Beta *(uses identical K3 binary)* |
| **Kindle DX Graphite (9.7")** | `B009` | 824×1200 · 150 PPI | Stock FW 2.5.x *(or already jailbroken)* | **2-Step Stock** / **1-Step JB** | Hardware Verified *(JB)* · Beta *(Stock 2.5.x)* |
| **Kindle Paperwhite (1st Gen, 2012) — Wi-Fi** | `B024` | 758×1024 · 212 PPI | FW 5.x *(already jailbroken)* | **1-Step `.bin`** *(BYOJB)* | Hardware Verified |
| **Kindle Paperwhite (1st Gen, 2012) — 3G** | `B01B`–`B020` | 758×1024 · 212 PPI | FW 5.x *(already jailbroken)* | **1-Step `.bin`** *(BYOJB)* | Beta *(uses identical PW1 binary)* |
| **Kindle Paperwhite (11th Gen / PW5 & SE)** | `G001` / `G8S1` / `G002` | 1236×1648 · 300 PPI | FW 5.14+ *(already jailbroken)* | **KUAL + Safe Trial Native Boot** | Hardware Verified *(FW 5.17.1.0.3)* |

*Paperwhite 1 and Paperwhite 5 require an existing FW 5.x jailbreak (such as WinterBreak + hotfix). More models being added soon!*

---

## Screenshots (Kindle Paperwhite 5 · 300 PPI)

| Home & Reading Ledger | Reader & 300 PPI Toolbar | Brightness & Warmth | Library |
|---|---|---|---|
| ![CinderOS PW5 Home screen](website/assets/pw5-home.png) | ![CinderOS PW5 Reader with bottom toolbar](website/assets/pw5-reader.png) | ![CinderOS PW5 Brightness and Warmth controls](website/assets/pw5-frontlight.png) | ![CinderOS PW5 Library screen](website/assets/pw5-library.png) |

---

## Highlights

- **1-Step Stock Install & Web Installer:** Pick your serial prefix in the [CinderOS Web Installer](https://skuthus.github.io/cinderos/install/), download a single checksummed `.bin`, drop it on your Kindle drive root, and run **Update Your Kindle**. No unzipping, no KUAL setup, and no manual folder juggling.
- **Fast Parallel Boot (~15 s Cold Boot):** Launches natively at `/etc/rc5.d/S01` while stock Linux services (`powerd` sleep, `volumd` USB) initialize quietly in the background — never modifying `/etc/init.d/framework`.
- **Editorial Typography & Offline Dictionary Out of the Box:** Ships with **Literata**, **Bitter**, **Source Serif 4**, and **Lexend** (native FreeType hinting, live Font Weight `0..+5`, and Text Contrast tuning) plus the full **WordNet 3.1** offline English dictionary (149,400 entries).
- **Hardware-Tuned E-Ink Engine:** Hardware VFPv2 FPU builds, 4-slot bidirectional 4bpp page cache (`N-1`..`N+2`), adaptive fast-skim waveform on rapid page flips, tight dirty-rect UI updates, background next-chapter pre-indexing, and instant ~0.5 s in-RAM suspend/resume via the physical Power slider.
- **Built for Physical Keyboards & Touch:**
  - **Live Type-to-Search** directly in the Library — start typing any letters or digits to filter your books immediately (or tap Search on touch devices).
  - **Single-key Bookmarks (`B`)**, **Dictionary lookup**, **Highlights & Notes**, and a built-in **Keyboard Shortcuts Card** (`Shift + .` / `Sym + .` / `Alt + .`).
  - **Paperwhite 1 & Paperwhite 5 (300 PPI) Touch Experience:** Full touch navigation, unified on-screen keyboard, bottom-left corner tap-to-bookmark, highlight **Clip & Note**, adjustable frontlight + dual-channel warm light (PW5), two-finger tap full refresh, two-finger hold grayscale screenshots, real hardware suspend-to-RAM with magnetic cover wake, ~33 s native boot skipping Amazon's Java UI, and in-place USB Drive Mode.
  - **Notebook & Markdown Export:** Sort and filter bookmarks/highlights by book, and export clean `.md` files to `/notes/` ready for Obsidian, Notion, or Logseq. They show up in your Library too.
  - **Mark as Finished** to keep Home focused on current reads while preserving every highlight and note.
  - **Custom Sleep Screen Selector:** Vortex (default), Book Cover, Custom (`/sleep/`), or Blank.
- **Book Beam (Local Wi-Fi Transfer):** Send EPUBs wirelessly from your phone or computer on the same LAN with zero cloud accounts.
- **Calibre Compatible:** Plug in via USB Drive Mode (`Shift + U` / `Sym + U`, or via Settings / USB plug-in on Paperwhite 1) and Calibre detects your Kindle normally — just enable and prioritize **EPUB** in Calibre's Kindle 2/3/4/DX device plugin settings.

---

## Controls & Keyboard Shortcuts

| Key / Chord | Action |
|---|---|
| **Left / Right Page Turn** | Next / Previous page |
| **5-Way D-Pad & Select** | Navigate lists, tabs, menus, and text selections |
| **`B`** *(while reading)* | Toggle bookmark on current page |
| **`R`** *(anywhere)* | Force a clean full-screen e-ink refresh |
| **Type letters/digits** *(in Library)* | Live instant search (`Del` deletes, `Enter` opens, `Back` clears) |
| **`Shift + .` / `Sym + .` / `Alt + .`** | Open the quick Keyboard Shortcuts card |
| **Power Slider (flick)** | Instant hardware suspend-to-RAM with sleep screen |
| **`Shift + U` / `Sym + U`** | Enter USB Drive Mode (eject safely to resume CinderOS) |
| **`Shift + Back` / `Sym + Back`** | Exit cleanly to Stock Kindle OS |

---

## Safety & Uninstalling (100% Reversible)

CinderOS never flashes the bootloader or kernel and never deletes your books (`/documents/`), `/notes/`, or `My Clippings.txt`.

You can return to Stock Kindle OS in **three ways**:
1. **Directly on your Kindle (no computer needed):** Open **Settings → System → Reset & Uninstall** and choose:
   - *Restore Stock (Keep Files)*
   - *Full Uninstall (Keep Jailbreak)*
   - *Full Uninstall + Remove Jailbreak* *(Kindle Keyboard 3 / DX Graphite only — on Paperwhite 1, your existing FW 5.x jailbreak is always kept intact)*
2. **From the Web Installer:** Switch to the **Restore Stock Kindle** tab and download a signed uninstaller `.bin`.
3. **Emergency USB Escape Hatch (zero tools):** Plug your Kindle into any computer, open `/extensions/crosspoint/` (or `/extensions/crosspoint-pw5/` on PW5), and delete `native_boot` (or create an empty file named `disable_autostart`). Eject and reboot to boot straight into Stock Kindle OS.

---

## Building from Source

Requires Linux/macOS with `make`, `python3`, `curl`, and `tar`. `./scripts/setup.sh` fetches the Zig `0.14.0` cross-compiler and initializes submodules automatically.

```bash
# 1. Initialize submodules, Zig 0.14.0 toolchain, and generated headers
./scripts/setup.sh

# 2. Build static ARM musl binaries
make -j$(nproc) kindle3    # Kindle Keyboard 3 (B008 / B006 / B00A)
make -j$(nproc) kindledx   # Kindle DX Graphite (B009)
make -j$(nproc) pw1        # Kindle Paperwhite (1st Gen, 2012) (B024 / B01B–B020)
make -j$(nproc) pw5        # Kindle Paperwhite (11th Gen / PW5 & SE) (1236x1648, 300 PPI)
make package-pw5           # Package PW5 KUAL + Native Boot bundle (dist/crosspoint-pw5-kual.tar.gz)

# 3. Build Web Installer OTA .bin bundles + SHA-256 manifest
make installer

# 4. Preview the Web Installer locally at http://127.0.0.1:8080/
make serve-installer
```

---

## License & Acknowledgements

Original CinderOS code is released under the **MIT License** — see [LICENSE](LICENSE).

CinderOS builds on the open-source [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) reading engine (MIT License), FreeInk SDK, FreeType, Literata / Bitter / Source Serif 4 / Lexend typefaces, Princeton WordNet 3.1, NiLuJe's `0.13.N` legacy jailbreak & KindleTool, and the MobileRead community. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for full attribution and license terms.
