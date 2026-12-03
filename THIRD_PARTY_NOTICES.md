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
| **NiLuJe 0.13.N Legacy Jailbreak & KindleTool** | GPLv3 / MIT | Legacy Kindle jailbreak and OTA package signing/conversion tooling by NiLuJe and Yifan Lu. |
| **Linux & MobileRead Community** | GPLv2 / MIT | Linux kernel and the MobileRead community (KUAL, `einkfb` documentation, legacy Kindle research). |
