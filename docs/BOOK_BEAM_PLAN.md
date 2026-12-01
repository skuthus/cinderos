# CinderOS Book Beam (Kindle-to-Kindle Wi-Fi Sharing) — Future Plan

**Status:** Saved for future implementation  
**Target Devices:** Kindle Keyboard 3 (`B008`), Kindle Voyage, and future Wi-Fi Kindles *(Kindle DX Graphite has no Wi-Fi hardware — USB only).*

## Goal
Allow one CinderOS Kindle to beam a selected book (EPUB/XTC/TXT) directly to another CinderOS Kindle over shared local Wi-Fi (home LAN or phone hotspot) with **zero IP typing** and automatic Wi-Fi power management.

## Proposed User Flow
1. **Receiver** opens **`Receive Book`** (from Library or Home):
   - Auto-enables Wi-Fi if currently Off (restoring previous Wi-Fi state on exit).
   - Starts TCP listener (e.g. port `47777`) and broadcasts a UDP discovery beacon every ~1 s on LAN (`CINDER_RECV|v1|<DeviceName>|<port>|<freeMB>`).
   - Displays `"Waiting to receive as <DeviceName>..."` plus optional LAN IP fallback for networks with AP/broadcast isolation.
2. **Sender** selects a book in Library → **`Send to Another Kindle`**:
   - Auto-enables Wi-Fi if Off (restored on exit).
   - Listens for UDP beacons and shows nearby receiving Kindles live by custom **Device Name**.
   - Optional toggle before sending: **Clean Book Only** vs **Include Reading Progress, Bookmarks, Highlights & Notes** (ideal when transferring between the user's own Kindles).
3. **Handshake & Transfer**:
   - Sender opens TCP connection to chosen receiver and sends JSON metadata (`filename`, `title`, `author`, `sizeBytes`, `sha256`, optional bundle flag).
   - Receiver shows confirmation card (`Incoming from "<SenderName>": <Title> — <Author> (<size>)` → `[ Accept ]` / `[ Decline ]`).
   - On Accept, sender streams file in 32 KB chunks with live progress bar on both screens (~1–3 s for typical EPUBs).
   - Receiver verifies `sha256`, writes atomically (`*.tmp` → `/documents/<filename>`), marks `LibraryIndex` dirty, and offers `[ Open Now ]` / `[ Done ]`.

## Optional Phase-2 Bonus
- Expose a tiny HTTP upload endpoint + QR code (`http://<kindle-ip>:8080`) on the same **`Receive Book`** screen so books can also be beamed from a phone/laptop browser without extra apps.

## Architecture Notes
- Pure POSIX BSD sockets (`socket`/`bind`/`sendto`/`recvfrom`/`connect`) — no cloud service, no accounts, no upstream `crosspoint-reader/` submodule modifications.
- Avoid Linux 2.6 ad-hoc/IBSS Wi-Fi driver hacks on Kindle 3 (`ar6000`); shared Wi-Fi or phone hotspot is reliable across all Wi-Fi Kindles.
- Implement as self-contained HAL activities (`SendBookActivity` / `ReceiveBookActivity`) shared between `kindle3-hal/` and `kindle-voyage-hal/`.
