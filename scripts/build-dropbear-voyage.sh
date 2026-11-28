#!/usr/bin/env bash
# Reproducibly cross-compile a static ARMv7-A (no NEON) Dropbear SSH multi-call binary
# for Amazon Kindle Voyage (i.MX6SL Cortex-A9 without NEON, Linux 3.0.35).
# Output: build/dropbear-voyage/dropbearmulti (dropbear + dropbearkey)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

DROPBEAR_VER="2025.87"
TARBALL="$ROOT/deps/dropbear-${DROPBEAR_VER}.tar.bz2"
DROPBEAR_URL="https://matt.ucc.asn.au/dropbear/releases/dropbear-${DROPBEAR_VER}.tar.bz2"
HOST_ARCH="$(uname -m)"
if [ -x "$ROOT/toolchain/zig-linux-${HOST_ARCH}-0.14.0/zig" ]; then
  ZIG="$ROOT/toolchain/zig-linux-${HOST_ARCH}-0.14.0/zig"
else
  ZIG="$ROOT/toolchain/zig-linux-x86_64-0.14.0/zig"
fi
WORKDIR="$ROOT/build/dropbear-voyage"
OUTBIN="$WORKDIR/dropbearmulti"

if [ ! -x "$ZIG" ]; then
  echo "Error: Zig toolchain not found at $ZIG. Run ./scripts/setup.sh first." >&2
  exit 1
fi

mkdir -p "$ROOT/deps" "$WORKDIR"

if [ ! -f "$TARBALL" ]; then
  echo "==> Downloading Dropbear ${DROPBEAR_VER}..."
  curl -fL "$DROPBEAR_URL" -o "$TARBALL"
fi

rm -rf "$WORKDIR/src"
mkdir -p "$WORKDIR/src"
tar -xjf "$TARBALL" -C "$WORKDIR/src" --strip-components=1

# Minimal static wrappers so autotools can invoke Zig with ARMv7-A (no NEON)
cat > "$WORKDIR/cc.sh" <<EOF
#!/bin/sh
exec "$ZIG" cc -target arm-linux-musleabi -mcpu=cortex_a9-neon "\$@"
EOF
cat > "$WORKDIR/ar.sh" <<EOF
#!/bin/sh
exec "$ZIG" ar "\$@"
EOF
cat > "$WORKDIR/ranlib.sh" <<EOF
#!/bin/sh
exec "$ZIG" ranlib "\$@"
EOF
chmod +x "$WORKDIR/cc.sh" "$WORKDIR/ar.sh" "$WORKDIR/ranlib.sh"

# Lean ED25519-only configuration (~530 KB static binary)
cat > "$WORKDIR/src/localoptions.h" <<'EOF'
#define DROPBEAR_SVR_PASSWORD_AUTH 1
#define DROPBEAR_SVR_PUBKEY_AUTH 1
#define DROPBEAR_X11FWD 0
#define DROPBEAR_CLI_AGENTFWD 0
#define DROPBEAR_SVR_AGENTFWD 0
#define DROPBEAR_ENABLE_GCM_MODE 0
#define DROPBEAR_SHA1_HMAC 0
#define DROPBEAR_SHA1_96_HMAC 0
#define DROPBEAR_3DES 0
#define DROPBEAR_RSA 0
#define DROPBEAR_DSS 0
#define DROPBEAR_ECDSA 0
#define DROPBEAR_ED25519 1
#define DROPBEAR_SFTPSERVER 0
#define DO_MOTD 0
#define DROPBEAR_PATH_SSH_PROGRAM "/bin/false"
EOF

# Allow -B (allowblankpass) to accept blank passwords for valid local accounts (e.g. root)
# on Kindle even when /etc/passwd has a shadowed/hashed entry, matching Kindle SSH tooling.
python3 - "$WORKDIR/src/src/svr-authpasswd.c" <<'PY'
import sys
path = sys.argv[1]
with open(path, "r", encoding="utf-8") as f:
    src = f.read()

needle = "\tpassword = buf_getstring(ses.payload, &passwordlen);\n"
patch = (
    "\tpassword = buf_getstring(ses.payload, &passwordlen);\n"
    "\t/* Kindle Voyage standalone mode: when started with -B (allowblankpass),\n"
    "\t * allow blank-password login for valid local accounts (e.g. root) even\n"
    "\t * when /etc/passwd has a non-empty or shadowed hash, matching Kindle SSH tooling. */\n"
    "\tif (valid_user && svr_opts.allowblankpass && passwordlen == 0) {\n"
    "\t\tm_free(password);\n"
    "\t\tdropbear_log(LOG_NOTICE, \"Blank password auth succeeded for '%s' from %s\",\n"
    "\t\t\t\tses.authstate.pw_name, svr_ses.addrstring);\n"
    "\t\tsend_msg_userauth_success();\n"
    "\t\treturn;\n"
    "\t}\n"
)
if needle not in src:
    raise SystemExit("Failed to locate patch point in svr-authpasswd.c")
with open(path, "w", encoding="utf-8") as f:
    f.write(src.replace(needle, patch, 1))
PY

echo "==> Configuring and compiling static Dropbear ${DROPBEAR_VER} for Kindle Voyage..."
(
  cd "$WORKDIR/src"
  CC="$WORKDIR/cc.sh" \
  AR="$WORKDIR/ar.sh" \
  RANLIB="$WORKDIR/ranlib.sh" \
  CFLAGS="-Os" \
  LDFLAGS="-static" \
  ./configure \
    --host=arm-linux-musleabi \
    --disable-zlib \
    --disable-pam \
    --disable-lastlog \
    --disable-utmp \
    --disable-utmpx \
    --disable-wtmp \
    --disable-wtmpx \
    --disable-loginfunc \
    --disable-pututline \
    --disable-pututxline \
    --disable-shadow \
    --enable-static

  make -j"$(nproc)" PROGRAMS="dropbear dropbearkey" MULTI=1 STATIC=1
)

"$ZIG" objcopy --strip-all "$WORKDIR/src/dropbearmulti" "$OUTBIN"
chmod 755 "$OUTBIN"
echo "==> Built standalone Kindle Voyage Dropbear SSH binary:"
ls -lh "$OUTBIN"
