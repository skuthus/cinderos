# Third-Party Notices & Acknowledgements

CinderOS is made possible by the following open-source projects, typefaces, libraries, and community tools. Each component retains its own license and copyright.

## Core Reader Engine & Graphics

| Component | License | Description |
|---|---|---|
| **CrossPoint Reader** (`Copyright (c) 2025 CrossPoint Reader organization`) | MIT License | Core EPUB/XTC reading engine, activity framework, and e-reader UI foundation (included as an unmodified git submodule). |
| **FreeInk SDK** | MIT License | E-ink typography pipeline, tone mapping, progressive image decoding, and UI primitives. |
| **FreeType** | FreeType License (FTL) / GPLv2 | TrueType and OpenType font rasterization, native bytecode hinting, and anti-aliased glyph rendering. |
| **stb (`stb_truetype`, `stb_image`)** | MIT / Public Domain | Single-header font and image helpers by Sean Barrett. |
| **MiniBidi & OtShaper** | MIT / BSD | Lightweight Unicode bidirectional text layout and OpenType shaping libraries. |

## Bundled Typefaces & Dictionary

| Component | License | Description |
|---|---|---|
| **Literata** | SIL Open Font License 1.1 | Default editorial book serif designed by TypeTogether (Veronika Burian, José Scaglione, Vera Evstafieva, Irene Vlachou). |
| **Bitter** | SIL Open Font License 1.1 | Editorial slab-serif UI and reading typeface designed by Sol Matas (Huerta Tipográfica). |
| **Source Serif 4** | SIL Open Font License 1.1 | Transitional serif book typeface designed by Frank Grießhammer (Adobe). |
| **Lexend** | SIL Open Font License 1.1 | Reading-fluency sans-serif typeface designed by Bonnie Shaver-Troup & Thomas Jockin. |
| **Noto Sans** | SIL Open Font License 1.1 | Built-in fallback UI typeface by Google. |
| **WordNet 3.1** | WordNet License (Princeton University) | Lexical English dictionary (149,400 entries) powering offline dictionary lookup. |

## Parsers, Compression & Media

| Component | License | Description |
|---|---|---|
| **ArduinoJson** | MIT License | Compact JSON parser and serializer by Benoît Blanchon. |
| **Expat XML Parser** | MIT License | Streaming XML and XHTML parser powering EPUB spine, metadata, and chapter parsing. |
| **miniz & uzlib** | MIT / Zlib License | ZIP container reader and deflate decompression for EPUB archives. |
| **AnimatedGIF & PNG/JPEG decoders** | Apache 2.0 / Public Domain | Larry Bank's AnimatedGIF and lightweight PNG/JPEG decoders for covers and illustrations. |

## Toolchain, Boot & Community Tooling

| Component | License | Description |
|---|---|---|
| **musl libc & Zig Toolchain** | MIT License | Static ARM Linux C library and cross-compilation toolchain for classic Kindles. |
| **NiLuJe 0.13.N Legacy Jailbreak (`linkjail`, `libotautils`, `3.2.1-jb.sig`)** | GPLv3 | Legacy Kindle 3 / DXG jailbreak scripts and developer signing key by NiLuJe (upstream snapshots via [MobileRead](https://www.mobileread.com/forums/showthread.php?t=225030) and [KindleModding](https://github.com/KindleModding/kindlemodding.github.io)). |
| **KindleTool** | GPLv3 | OTA update package creation, signing, and inspection tooling by Yifan Lu and NiLuJe ([github.com/NiLuJe/KindleTool](https://github.com/NiLuJe/KindleTool)). |
| **Linux & MobileRead Community** | GPLv2 / MIT | Linux kernel and the MobileRead community (KUAL, `einkfb` documentation, legacy Kindle research). |

### Modifications to Third-Party Release Packages

In CinderOS release artifacts and the Web Installer (`installer/payloads/` — built dynamically by CI and not committed to git):

- **Untouched NiLuJe 0.13.N legacy jailbreak packages** (`Update_jailbreak_*.bin`) are mirrored verbatim (SHA-256 pinned in [scripts/build-installer-payloads.sh](scripts/build-installer-payloads.sh)) for 2-step stock installs and jailbreak removal.
- **1-Step Kindle Keyboard 3 all-in-one packages** (`Update_cinderos_k3*_allinone.bin`) are built reproducibly from NiLuJe's 0.13.N K3 jailbreak by [scripts/build-installer-payloads.sh](scripts/build-installer-payloads.sh) with two documented modifications under GPLv3:
  1. `src/linkjail/bin/linkjail`: quotes `"${us_binfile}"` when calling `kindletool convert` so filenames containing spaces (e.g., browser `(1)` suffixes) do not trigger `U007`.
  2. `3.2.1-jb.sig`: preserves existing yifanlu jailbreaks instead of aborting with `U006`, guards `EIPS_MAXLINES` defaults, and appends CinderOS's `ota-install.sh` stage.
- The standalone CinderOS install/uninstall packages (`Update_cinderos_*_install.bin` and `Update_cinderos_*_uninstall.bin`) contain only CinderOS binaries, scripts, open-licensed fonts, and WordNet 3.1.
- Please report issues with CinderOS's 1-step all-in-one packages to the CinderOS repository rather than upstream NiLuJe / MobileRead threads.
