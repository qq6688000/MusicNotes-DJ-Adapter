#!/usr/bin/env bash
# MusicNotes tweak 2.2.0 post-processing: merge the AudioSnapshotServer2
# dylib (mediaserverd FFT service, built from source) into the MusicNotes
# deb so ONE deb installs both dylibs (SpringBoard UI + mediaserverd
# server) + the prefs bundle; allemande-convert the binaries, re-sign
# with ldid, normalize permissions (umask 0007 lesson from the IPA
# stage), repack both variants (RootHide arm64e + rootless arm64).
# Usage: ./package-musicnotes-2.2.0.sh   (run from ~/workspace/ios-tweak)
# Input:  src/MusicNotes/packages/com.ziggy.musicnotes_2.2.0_iphoneos-arm64[e].deb
#         + src/AudioSnapshotServer2/packages/com.ryannair05.audiosnapshotserver2_2.1_iphoneos-arm64e.deb
# Output: artifacts/musicnotes_2.2.0_iphoneos-arm64[e].deb
set -euo pipefail
ROOT="$HOME/workspace/ios-tweak"
TWEAK="$ROOT/src/MusicNotes"
ART="$ROOT/artifacts"
LDID="$HOME/.local/bin/ldid"
ALLEMANDE="$ROOT/tools/allemande"
WORK="$ROOT/tweak-stage"
mkdir -p "$ART"

check_macho() {
  # $1 = Mach-O file. Prints per-slice dyld commands.
  python3 - "$1" <<'PY'
import struct, sys
path = sys.argv[1]
with open(path, 'rb') as f: data = f.read()
LC_DYLD_INFO_ONLY = 0x22
LC_DYLD_CHAINED_FIXUPS = 0x34
LC_DYLD_EXPORTS_TRIE = 0x33
LC_CODE_SIGNATURE = 0x1d
def cmds(buf, off, ncmds):
    out = []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', buf, off)
        # Strip LC_REQ_DYLD (0x80000000): dyld commands carry it, e.g.
        # LC_DYLD_CHAINED_FIXUPS appears as 0x80000034, not 0x34.
        out.append(cmd & 0x7fffffff)
        off += size
    return out
def check(buf, off, label):
    magic, cputype, cpusubtype, ftype, ncmds, sizeofcmds, flags, reserved = struct.unpack_from('<IIIIIIII', buf, off)
    cs = cmds(buf, off + 32, ncmds)
    names = {LC_DYLD_INFO_ONLY: 'DYLD_INFO_ONLY', LC_DYLD_CHAINED_FIXUPS: 'CHAINED_FIXUPS',
             LC_DYLD_EXPORTS_TRIE: 'EXPORTS_TRIE', LC_CODE_SIGNATURE: 'CODE_SIGNATURE'}
    found = [names[c] for c in cs if c in names]
    print(f"  {label}: cputype={cputype:#x} cmds={found}")
    return LC_DYLD_INFO_ONLY not in cs and LC_DYLD_CHAINED_FIXUPS in cs and LC_DYLD_EXPORTS_TRIE in cs
magic = struct.unpack_from('>I', data, 0)[0]
ok = True
if magic == 0xcafebabe:
    nfat = struct.unpack_from('>I', data, 4)[0]
    for i in range(nfat):
        cputype, cpusub, off, size, align = struct.unpack_from('>IIIII', data, 8 + i * 20)
        label = 'arm64' if cputype == 0x0100000c and cpusub == 0 else ('arm64e' if cputype == 0x0100000c else f'cpu={cputype:#x}/{cpusub}')
        if label == 'arm64e':
            ok = check(data, off, label) and ok
        else:
            check(data, off, label)
else:
    ok = check(data, 0, 'thin')
print('  MODERN-DYLD(arm64e):', 'OK' if ok else 'FAIL')
sys.exit(0 if ok else 1)
PY
}

SERVER_DEB="$ROOT/src/AudioSnapshotServer2/packages/com.ryannair05.audiosnapshotserver2_2.1_iphoneos-arm64e.deb"

process_deb() {
  local in_deb="$1" out_deb="$2"
  local stage="$WORK/stage"
  rm -rf "$stage"
  mkdir -p "$stage"
  dpkg-deb -x "$in_deb" "$stage"
  dpkg-deb -e "$in_deb" "$stage/DEBIAN"

  # 2.2.0: merge the mediaserverd FFT server dylib + filter into the
  # same deb. RootHide variant stages at Library/...; the rootless
  # variant at var/jb/Library/... — detect the prefix from the stage.
  local prefix="$stage"
  if [ -d "$stage/var/jb" ]; then prefix="$stage/var/jb"; fi
  local srv="$prefix/Library/MobileSubstrate/DynamicLibraries"
  mkdir -p "$srv"
  rm -rf "$WORK/server"
  mkdir -p "$WORK/server"
  dpkg-deb -x "$SERVER_DEB" "$WORK/server"
  cp "$WORK/server/Library/MobileSubstrate/DynamicLibraries/AudioSnapshotServer.dylib" "$srv/"
  cp "$WORK/server/Library/MobileSubstrate/DynamicLibraries/AudioSnapshotServer.plist" "$srv/"
  echo "  merged server dylib into: $srv"

  echo "--- $in_deb ---"
  echo "Mach-O binaries before allemande:"
  for bin in $(find "$stage" -type f \( -name '*.dylib' -o -name 'MusicNotesPrefs' \)); do
    echo "  $bin"
    check_macho "$bin" || true
  done

  for bin in $(find "$stage" -type f \( -name '*.dylib' -o -name 'MusicNotesPrefs' \)); do
    "$ALLEMANDE" "$bin" "$bin.allemande"
    mv "$bin.allemande" "$bin"
    chmod 0755 "$bin"
    "$LDID" -s "$bin"
    echo "  converted + re-signed: $bin"
  done

  echo "Mach-O binaries after allemande:"
  for bin in $(find "$stage" -type f \( -name '*.dylib' -o -name 'MusicNotesPrefs' \)); do
    echo "  $bin"
    check_macho "$bin"
  done

  # Permissions: umask 0007 strikes again (Theos staging kept 0770/0660).
  find "$stage" -exec chmod g-s {} + 2>/dev/null || true
  find "$stage" -type d -exec chmod 0755 {} +
  find "$stage" -type f -exec chmod 0644 {} +
  find "$stage" -type f \( -name '*.dylib' -o -name 'MusicNotesPrefs' \) -exec chmod 0755 {} +
  chmod 0755 "$stage/DEBIAN/postinst" "$stage/DEBIAN/prerm"

  # Installed-Size must match the staged tree (dpkg-deb does not recompute it).
  local sz
  sz=$(du -ks --exclude=DEBIAN "$stage" | cut -f1)
  sed -i "s/^Installed-Size: .*/Installed-Size: $sz/" "$stage/DEBIAN/control"

  dpkg-deb --build --root-owner-group "$stage" "$out_deb"
  echo "built: $out_deb"
}

process_deb "$TWEAK/packages/com.ziggy.musicnotes_2.2.0_iphoneos-arm64e.deb" \
            "$ART/musicnotes_2.2.0_iphoneos-arm64e.deb"
process_deb "$TWEAK/packages/com.ziggy.musicnotes_2.2.0_iphoneos-arm64.deb" \
            "$ART/musicnotes_2.2.0_iphoneos-arm64.deb"

echo "=== artifacts ==="
ls -lh "$ART/musicnotes_2.2.0_iphoneos-arm64e.deb" "$ART/musicnotes_2.2.0_iphoneos-arm64.deb"
sha256sum "$ART/musicnotes_2.2.0_iphoneos-arm64e.deb" "$ART/musicnotes_2.2.0_iphoneos-arm64.deb"
echo "=== arm64e deb ==="
dpkg-deb --info "$ART/musicnotes_2.2.0_iphoneos-arm64e.deb"
dpkg-deb --contents "$ART/musicnotes_2.2.0_iphoneos-arm64e.deb"
echo "=== arm64 deb ==="
dpkg-deb --info "$ART/musicnotes_2.2.0_iphoneos-arm64.deb"
dpkg-deb --contents "$ART/musicnotes_2.2.0_iphoneos-arm64.deb"
