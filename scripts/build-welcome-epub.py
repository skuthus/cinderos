#!/usr/bin/env python3
"""Generate the bundled 'Welcome to CinderOS.epub' user guide.

Creates a clean, valid EPUB 2.0.1 with an editorial monochrome cover rendered
using CinderOS's own Bitter typography (via ImageMagick when available, with a
zero-dependency PNG fallback) and 6 concise chapters tailored to Kindle Keyboard 3
and Kindle DX Graphite hardware.
"""

import os
import shutil
import struct
import subprocess
import tempfile
import uuid
import xml.etree.ElementTree as ET
from xml.sax.saxutils import escape as xml_escape
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_EPUB = os.path.join(ROOT, "kual-extension", "crosspoint", "books", "Welcome to CinderOS.epub")
FONTS_DIR = os.path.join(ROOT, "kual-extension", "crosspoint", "fonts", "Bitter-TTF")
VERSION = "v0.1.0"


def make_fallback_cover_png(width: int = 450, height: int = 600) -> bytes:
    """Pure-Python crisp geometric monochrome editorial cover PNG (fallback)."""
    rows = []
    for y in range(height):
        row = bytearray([0])  # filter type 0
        for x in range(width):
            v = 255
            # Outer hairline frame
            if (24 <= x <= width - 25 and (y == 24 or y == height - 25)) or (
                24 <= y <= height - 25 and (x == 24 or x == width - 25)
            ):
                v = 0
            # Top dark editorial header band
            elif 42 <= x <= width - 43 and 48 <= y <= 54:
                v = 0
            elif 42 <= x <= width - 43 and 220 <= y <= 223:
                v = 0
            elif 42 <= x <= width - 43 and height - 70 <= y <= height - 68:
                v = 0
            # Centered diamond emblem
            elif abs(x - width // 2) + abs(y - 340) <= 38:
                d = abs(x - width // 2) + abs(y - 340)
                if d >= 32 or d <= 14:
                    v = 0
            row.append(v)
        rows.append(bytes(row))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)  # 8-bit grayscale
    idat = zlib.compress(b"".join(rows), 9)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")


def render_cover_png() -> bytes:
    magick = shutil.which("magick") or shutil.which("convert")
    bitter_bold = os.path.join(FONTS_DIR, "Bitter-Bold.ttf")
    bitter_reg = os.path.join(FONTS_DIR, "Bitter-Regular.ttf")
    bitter_ital = os.path.join(FONTS_DIR, "Bitter-Italic.ttf")

    if not magick or not os.path.isfile(bitter_bold):
        return make_fallback_cover_png()

    with tempfile.NamedTemporaryFile(suffix=".png", delete=False) as tf:
        out_path = tf.name

    try:
        cmd = [
            magick,
            "-size", "450x600",
            "xc:#ffffff",
            # Editorial outer double frame
            "-fill", "none", "-stroke", "#111111", "-strokewidth", "2",
            "-draw", "rectangle 22,22 428,578",
            "-stroke", "#777777", "-strokewidth", "1",
            "-draw", "rectangle 30,30 420,570",
            # Top thick editorial bar
            "-fill", "#111111", "-stroke", "none",
            "-draw", "rectangle 48,66 402,73",
            # Kicker
            "-font", bitter_reg, "-pointsize", "14", "-fill", "#444444",
            "-gravity", "North", "-annotate", "+0+92", "WELCOME  &  USER  GUIDE",
            # Main title
            "-font", bitter_bold, "-pointsize", "54", "-fill", "#111111",
            "-gravity", "North", "-annotate", "+0+148", "CinderOS",
            # Hairline rule beneath title
            "-fill", "#111111",
            "-draw", "rectangle 145,232 305,234",
            # Subtitle
            "-font", bitter_ital, "-pointsize", "19", "-fill", "#333333",
            "-gravity", "North", "-annotate", "+0+254", "A quiet reading space for\nclassic Kindle hardware",
            # Subtle geometric ember mark in lower middle
            "-fill", "#111111",
            "-draw", "polygon 225,356 254,394 225,432 196,394",
            "-fill", "#ffffff",
            "-draw", "polygon 225,374 240,394 225,414 210,394",
            "-fill", "#111111",
            "-draw", "polygon 225,384 232,394 225,404 218,394",
            # Bottom metadata
            "-fill", "#999999",
            "-draw", "rectangle 48,494 402,495",
            "-font", bitter_reg, "-pointsize", "14", "-fill", "#444444",
            "-gravity", "South", "-annotate", "+0+68", f"Kindle Keyboard 3  ·  Kindle DX Graphite",
            "-font", bitter_bold, "-pointsize", "13", "-fill", "#111111",
            "-gravity", "South", "-annotate", "+0+44", f"RELEASE {VERSION}",
            "-colorspace", "Gray",
            "-depth", "8",
            out_path,
        ]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with open(out_path, "rb") as f:
            return f.read()
    except Exception:
        return make_fallback_cover_png()
    finally:
        if os.path.exists(out_path):
            os.remove(out_path)


STYLE_CSS = """\
body {
  font-family: serif;
  line-height: 1.5;
  margin: 0.6em;
  color: #000000;
}
h1 {
  font-size: 1.65em;
  margin-top: 0.3em;
  margin-bottom: 0.6em;
  border-bottom: 1px solid #000000;
  padding-bottom: 0.25em;
}
h2 {
  font-size: 1.2em;
  margin-top: 1.2em;
  margin-bottom: 0.4em;
}
p {
  margin-top: 0;
  margin-bottom: 0.8em;
}
ul, ol {
  margin-top: 0.3em;
  margin-bottom: 0.9em;
  padding-left: 1.4em;
}
li {
  margin-bottom: 0.4em;
}
blockquote {
  margin: 0.9em 0;
  padding: 0.5em 0.9em;
  border-left: 3px solid #000000;
  font-style: italic;
}
.kicker {
  font-size: 0.85em;
  letter-spacing: 0.08em;
  text-transform: uppercase;
  margin-bottom: 0.2em;
}
"""


def xhtml_page(title: str, body: str) -> str:
    safe_title = xml_escape(title)
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en">
<head>
  <title>{safe_title}</title>
  <link rel="stylesheet" type="text/css" href="style.css" />
</head>
<body>
{body}
</body>
</html>
"""


CHAPTERS = [
    (
        "ch01_welcome",
        "1. Welcome to CinderOS",
        """\
<p class="kicker">Chapter 1</p>
<h1>Welcome to CinderOS</h1>
<p>Welcome to <strong>CinderOS</strong>, a fast, quiet, editorial e-reader operating system crafted for classic Kindle hardware (Kindle Keyboard 3 and Kindle DX Graphite).</p>
<p>Everything you need to start reading is already installed and configured:</p>
<ul>
  <li><strong>Parallel Boot:</strong> Your Kindle boots directly into CinderOS in roughly fifteen seconds without waiting for Amazon's Java interface.</li>
  <li><strong>Bitter Editorial Typography:</strong> Preloaded with Regular, Bold, Italic, and Bold Italic font faces tuned for crisp E-Ink rendering.</li>
  <li><strong>Offline WordNet 3.1 Dictionary:</strong> 149,400 English definitions ready right inside any book with no Wi-Fi required.</li>
  <li><strong>Highlights &amp; Plain-Text Notes:</strong> Every highlight and personal note is saved locally to <code>/My Clippings.txt</code> and <code>/notes/</code> so your marginalia always belongs to you.</li>
  <li><strong>100% Reversible:</strong> Stock Kindle OS remains untouched underneath, and you can switch back or uninstall at any time.</li>
</ul>
<blockquote>Turn the page with the physical Next Page button on the side of your Kindle to learn the essential shortcuts.</blockquote>
""",
    ),
    (
        "ch02_controls",
        "2. Controls & One-Key Shortcuts",
        """\
<p class="kicker">Chapter 2</p>
<h1>Controls &amp; One-Key Shortcuts</h1>
<p>CinderOS is built around the tactile physical keys of your Kindle. You never need a touchscreen to move quickly.</p>

<h2>Navigation Basics</h2>
<ul>
  <li><strong>Next / Previous Page Keys:</strong> Turn pages while reading, or scroll pages in long lists.</li>
  <li><strong>5-Way D-Pad &amp; Select:</strong> Move between items, chapters, or words. While reading, press <strong>Select</strong> to trigger Dictionary Lookup right on the page.</li>
  <li><strong>Back Key:</strong> Return to the previous screen, dismiss popups, or step out of a book to your Home screen.</li>
  <li><strong>Aa Key:</strong> Open <strong>Text Settings</strong> directly from anywhere to adjust font, size, spacing, and contrast.</li>
  <li><strong>Menu Key:</strong> While reading, open the Reader Menu (chapters, bookmarks, notes, shortcuts). On Home or Library, open book options (<strong>Mark as Finished</strong>, <strong>Mark as Unread</strong>, <strong>Hide Book</strong>, <strong>Refresh Library</strong>).</li>
  <li><strong>Home Key:</strong> Return directly to the CinderOS Home screen from anywhere.</li>
  <li><strong>Power Slider:</strong> Slide and release to enter instant hardware sleep (suspend-to-RAM). Slide again to wake immediately to your page.</li>
</ul>

<h2>One-Key Reader Shortcuts</h2>
<p>While reading any book, press a single letter on the keyboard for instant actions:</p>
<ul>
  <li><strong>D — Dictionary Lookup:</strong> Highlight any word on the page and press <strong>Select</strong> to open a floating definition card without leaving your book.</li>
  <li><strong>H — Highlight &amp; Highlight Note:</strong> Select a passage to highlight it and optionally attach a Highlight Note.</li>
  <li><strong>N — Book Note:</strong> Open your running whole-book notepad immediately from any page to jot thoughts continually as you read (also in <strong>Menu → Book Note</strong>).</li>
  <li><strong>B — Toggle Bookmark:</strong> Instantly bookmark (or remove a bookmark from) the current page without opening a menu.</li>
  <li><strong>Type or . (in Library) — Live Book Search:</strong> Start typing any title or author right on the Library screen to filter immediately.</li>
  <li><strong>Shift + . — Keyboard Shortcuts Card:</strong> Open a quick one-page reference card of all shortcuts from anywhere (also in <strong>Reader Menu</strong> and <strong>Settings → Controls</strong>).</li>
  <li><strong>Shift + H — Show / Hide Hidden Books:</strong> Temporarily reveal or re-hide hidden books in Home and Library.</li>
  <li><strong>R — Full Screen Refresh:</strong> Trigger a crisp full-panel e-ink refresh at any time.</li>
  <li><strong>Shift + Space — Grayscale Screenshot:</strong> Save a 16-level grayscale screenshot to <code>/screenshots/</code>.</li>
  <li><strong>Shift / Alt + U — USB Drive Mode:</strong> Immediately connect to your computer over USB to copy books or export notes.</li>
  <li><strong>Shift + Back / Alt + Q — Exit to Stock Kindle OS:</strong> Cleanly hand control back to Amazon's stock Kindle interface whenever you want.</li>
</ul>
""",
    ),
    (
        "ch03_reading_notes",
        "3. Reading, Highlights & Notebook",
        """\
<p class="kicker">Chapter 3</p>
<h1>Reading, Highlights &amp; Notebook</h1>

<h2>Highlighting &amp; Marginalia</h2>
<p>Press <strong>H</strong> while reading to enter word selection. Move the cursor with the 5-way D-pad to the start of a passage, press <strong>Select</strong>, move to the end of the passage, and press <strong>Select</strong> again.</p>
<p>You can choose either <strong>Highlight</strong> or <strong>Highlight &amp; Add Note</strong>. If you already know you want to write a note, press <strong>N</strong> directly from the page.</p>
<p>Highlights stay softly shaded right on the page as you read. If you move the selection cursor over an existing highlight and press <strong>Select</strong>, you can jump straight to adding/editing its note or removing the highlight.</p>

<h2>The Notebook</h2>
<p>Open <strong>Notebook</strong> from the Home screen to browse every bookmark, highlight, and note across your library. Press <strong>Menu</strong> in <strong>Bookmarks</strong> or <strong>Highlights</strong> to sort or filter by book, and organize notes cleanly by book (or create a new Book Note for any book via live search).</p>
<p>All highlights and notes are automatically mirrored to two human-readable files on your Kindle drive:</p>
<ul>
  <li><code>/My Clippings.txt</code> — compatible with Calibre, Readwise, and standard Kindle clipping tools.</li>
  <li><code>/notes/&lt;Book Title&gt;.md</code> — clean Markdown files ready to copy straight into Obsidian, Notion, or any text editor.</li>
</ul>

<h2>Typography &amp; Page Layout</h2>
<p>Press <strong>Menu</strong> while reading and open <strong>Text Settings</strong> to tune font size, font weight (Light / Regular / Medium / Bold), line spacing, margins, and justification. CinderOS remembers your typography preferences across all books.</p>
""",
    ),
    (
        "ch04_dictionary",
        "4. Using the Built-In Dictionary",
        """\
<p class="kicker">Chapter 4</p>
<h1>Using the Built-In Dictionary</h1>
<p>CinderOS ships with the complete <strong>Princeton WordNet 3.1 English Dictionary</strong> (149,400 entries) preinstalled and indexed for instant offline lookups.</p>

<h2>Looking Up a Word</h2>
<ol>
  <li>While reading a page, press <strong>Select</strong> on the 5-way D-pad (or press <strong>D</strong> on the keyboard).</li>
  <li>Use the 5-way D-pad to move the word highlight to the word you want to define.</li>
  <li>Press <strong>Select</strong>.</li>
</ol>
<p>A floating editorial card appears cleanly over the opposite half of the page — keeping the sentence you were reading visible right beside the definition.</p>
<ul>
  <li>Use <strong>Up / Down</strong> (or Page keys) if a long definition spans multiple pages.</li>
  <li>Press <strong>Back</strong> to dismiss the card and keep reading right where you left off.</li>
</ul>
<p>Try it right now on this page: press <strong>D</strong>, highlight the word <em>ephemeral</em>, and press <strong>Select</strong>!</p>
""",
    ),
    (
        "ch05_adding_books",
        "5. Adding Books & Managing Files",
        """\
<p class="kicker">Chapter 5</p>
<h1>Adding Books &amp; Managing Files</h1>
<p>CinderOS reads DRM-free <strong>EPUB</strong> and plain text (<strong>TXT</strong>) books directly from your Kindle's USB storage — no conversion or Amazon account required.</p>

<h2>Copying Books Over USB</h2>
<ol>
  <li>Connect your Kindle to any computer with a USB cable.</li>
  <li>Press <strong>Alt + U</strong> (or open <strong>Settings → System → USB Drive Mode</strong>).</li>
  <li>Copy your <code>.epub</code> or <code>.txt</code> files into the <code>/documents/</code> folder on the Kindle drive.</li>
  <li><strong>Safely Eject</strong> the Kindle drive from your computer and unplug the cable.</li>
</ol>
<p>CinderOS automatically detects the USB disconnect, refreshes your library index, and returns straight to where you were in a few seconds.</p>

<h2>Library vs. Files View</h2>
<p>From the Home screen, open <strong>Library</strong> to browse your books by title, author, or recent reading, or switch to the <strong>Files</strong> tab to navigate folders directly. CinderOS hides system folders automatically so your library stays clutter-free.</p>

<h2>Adding Custom Fonts &amp; Sleep Screens</h2>
<p>Want another typeface? Drop any <code>.ttf</code> or <code>.otf</code> font family folder into <code>/fonts/</code> on your Kindle drive, and it will appear automatically in <strong>Text Settings</strong>.</p>
<p>To customize your lock screen, open <strong>Settings → Display → Sleep Screen</strong> and choose between <strong>Vortex</strong> (default), <strong>Book Cover</strong>, <strong>Custom (/sleep/)</strong> (drop <code>.bmp</code> images into <code>/sleep/</code>), or <strong>Blank</strong>.</p>
""",
    ),
    (
        "ch06_power_recovery",
        "6. Power, Wi-Fi & Returning to Stock Kindle",
        """\
<p class="kicker">Chapter 6</p>
<h1>Power, Wi-Fi &amp; Returning to Stock Kindle</h1>

<h2>Sleep &amp; Battery Life</h2>
<p>Slide the physical <strong>Power</strong> switch at the bottom of your Kindle to put the device into real hardware suspend-to-RAM sleep. CinderOS also puts the device to sleep automatically after inactivity (configurable in <strong>Settings → Display</strong>).</p>
<p>On Kindle Keyboard 3, Wi-Fi defaults to <strong>Off (Airplane Mode)</strong> so your battery lasts weeks between charges. You can toggle Wi-Fi anytime under <strong>Settings → System</strong>.</p>

<h2>Clock &amp; Device Name</h2>
<p>You can update your device name, timezone, or manual date and time anytime from <strong>Settings → System</strong> and <strong>Settings → Clock</strong>. Clock updates are written directly to the Kindle's hardware RTC so time persists across reboots.</p>

<h2>Switching Back to Stock Kindle OS</h2>
<p>Amazon's original Kindle operating system is completely intact underneath CinderOS:</p>
<ul>
  <li><strong>Temporary Switch:</strong> Open <strong>Settings → System → Power &amp; Session → Exit to Kindle OS</strong> (or press <strong>Alt + Q</strong>). Your Kindle will launch stock Kindle OS until the next reboot.</li>
  <li><strong>Emergency USB Escape Hatch:</strong> Plug into any computer over USB, open <code>/extensions/crosspoint/</code>, and delete the file named <code>native_boot</code> (or create an empty file named <code>disable_autostart</code>). Rebooting boots straight into Stock Kindle OS.</li>
  <li><strong>Full Uninstall:</strong> Use the <strong>Restore Stock Kindle</strong> tab in the CinderOS Web Installer to remove all Parallel Boot hooks cleanly while keeping your books and notes intact.</li>
</ul>
<blockquote>Happy reading — press <strong>Home</strong> whenever you are ready to explore your library.</blockquote>
""",
    ),
]


def build_epub() -> None:
    os.makedirs(os.path.dirname(OUT_EPUB), exist_ok=True)
    book_uuid = str(uuid.uuid5(uuid.NAMESPACE_DNS, "cinderos.welcome.guide.v1"))
    cover_bytes = render_cover_png()

    cover_xhtml = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en">
<head>
  <title>Cover</title>
  <style type="text/css">
    body { margin: 0; padding: 0; text-align: center; }
    img { max-width: 100%; max-height: 100%; }
  </style>
</head>
<body>
  <div><img src="cover.png" alt="Welcome to CinderOS" /></div>
</body>
</html>
"""

    manifest_items = [
        '    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
        '    <item id="css" href="style.css" media-type="text/css"/>',
        '    <item id="cover-image" href="cover.png" media-type="image/png"/>',
        '    <item id="cover" href="cover.xhtml" media-type="application/xhtml+xml"/>',
    ]
    spine_items = ['    <itemref idref="cover" linear="yes"/>']
    nav_points = []

    for idx, (cid, title, _) in enumerate(CHAPTERS, start=1):
        safe_title = xml_escape(title)
        manifest_items.append(f'    <item id="{cid}" href="{cid}.xhtml" media-type="application/xhtml+xml"/>')
        spine_items.append(f'    <itemref idref="{cid}"/>')
        nav_points.append(
            f"""    <navPoint id="navPoint-{idx}" playOrder="{idx}">
      <navLabel><text>{safe_title}</text></navLabel>
      <content src="{cid}.xhtml"/>
    </navPoint>"""
        )

    content_opf = f"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" unique-identifier="BookId" version="2.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:opf="http://www.idpf.org/2007/opf">
    <dc:title>Welcome to CinderOS</dc:title>
    <dc:creator opf:role="aut">CinderOS</dc:creator>
    <dc:language>en</dc:language>
    <dc:identifier id="BookId" opf:scheme="UUID">urn:uuid:{book_uuid}</dc:identifier>
    <dc:description>Quick-start user guide for CinderOS on Kindle Keyboard 3 and Kindle DX Graphite.</dc:description>
    <meta name="cover" content="cover-image"/>
  </metadata>
  <manifest>
{chr(10).join(manifest_items)}
  </manifest>
  <spine toc="ncx">
{chr(10).join(spine_items)}
  </spine>
  <guide>
    <reference type="cover" title="Cover" href="cover.xhtml"/>
    <reference type="text" title="Start Reading" href="ch01_welcome.xhtml"/>
  </guide>
</package>
"""

    toc_ncx = f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE ncx PUBLIC "-//NISO//DTD ncx 2005-1//EN" "http://www.daisy.org/z3986/2005/ncx-2005-1.dtd">
<ncx xmlns="http://www.daisy.org/2005/ncx/" version="2005-1">
  <head>
    <meta name="dtb:uid" content="urn:uuid:{book_uuid}"/>
    <meta name="dtb:depth" content="1"/>
    <meta name="dtb:totalPageCount" content="0"/>
    <meta name="dtb:maxPageNumber" content="0"/>
  </head>
  <docTitle><text>Welcome to CinderOS</text></docTitle>
  <navMap>
{chr(10).join(nav_points)}
  </navMap>
</ncx>
"""

    container_xml = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>
"""

    with zipfile.ZipFile(OUT_EPUB, "w") as zf:
        # EPUB spec requires uncompressed mimetype as the very first entry
        zf.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        zf.writestr("META-INF/container.xml", container_xml, compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("OEBPS/content.opf", content_opf, compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("OEBPS/toc.ncx", toc_ncx, compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("OEBPS/style.css", STYLE_CSS, compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("OEBPS/cover.png", cover_bytes, compress_type=zipfile.ZIP_STORED)
        zf.writestr("OEBPS/cover.xhtml", cover_xhtml, compress_type=zipfile.ZIP_DEFLATED)
        for cid, title, body in CHAPTERS:
            zf.writestr(f"OEBPS/{cid}.xhtml", xhtml_page(title, body), compress_type=zipfile.ZIP_DEFLATED)

    # Validate every XML/XHTML document inside the archive so malformed XML can never ship
    with zipfile.ZipFile(OUT_EPUB, "r") as zf:
        for info in zf.infolist():
            if info.filename.endswith((".xml", ".opf", ".ncx", ".xhtml")):
                ET.fromstring(zf.read(info.filename))

    print(f"Generated {OUT_EPUB} ({os.path.getsize(OUT_EPUB)} bytes, cover={len(cover_bytes)} bytes, XML verified)")


if __name__ == "__main__":
    build_epub()
