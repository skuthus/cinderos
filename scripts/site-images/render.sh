#!/usr/bin/env bash
# Renders the website's generated images with headless Chromium:
#   website/assets/social.png          1200x630 link preview (og:image)
#   website/assets/kindle-library.png  Kindle Keyboard showing the Library (README)
# Run from anywhere after changing the screenshots in website/assets/screens/.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
chrome="${CHROME:-$(command -v chromium || command -v google-chrome-stable || command -v google-chrome)}"

shot() { # <page> <width> <height> <scale> <out> [extra flags]
  local page="$1" w="$2" h="$3" scale="$4" out="$5"; shift 5
  "$chrome" --headless=new --disable-gpu --hide-scrollbars --allow-file-access-from-files \
    --force-device-scale-factor="$scale" --window-size="$w,$h" --virtual-time-budget=3000 \
    "$@" --screenshot="$out" "file://$here/$page" >/dev/null 2>&1
  echo "wrote ${out#"$root"/}"
}

shot social.html 1200 630 1 "$root/website/assets/social.png"
shot kindle-library.html 360 560 2 "$root/website/assets/kindle-library.png" --default-background-color=00000000
