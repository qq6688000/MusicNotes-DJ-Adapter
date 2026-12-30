#!/usr/bin/env python3
"""Build and package both install layouts on macOS with Xcode and Theos.

Usage: python3 scripts/build-2.3.6.py --output /path/to/packages
The packages contain identical signed arm64+arm64e binaries, with different
installation prefixes and Debian architectures. No device is contacted.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--output', type=Path, default=ROOT / 'packages')
args = parser.parse_args()
output = args.output.resolve()
output.mkdir(parents=True, exist_ok=True)


def run(*command):
    subprocess.run([str(part) for part in command], check=True)


run('make', '-C', ROOT / 'MusicNotes', 'all', '-j1', 'THEOS_PACKAGE_SCHEME=rootless')
# This server uses runtime-resolved hooks and system libraries only.
run('make', '-C', ROOT / 'AudioSnapshotServer2', 'all', '-j1',
    'THEOS_PACKAGE_SCHEME=', 'TARGET=iphone:clang:16.5:15.0')

run('make', '-C', ROOT / 'MusicNotesCapture', 'all', '-j1',
    'THEOS_PACKAGE_SCHEME=')

ui = ROOT / 'MusicNotes/.theos/obj/MusicNotes.dylib'
prefs = ROOT / 'MusicNotes/.theos/obj/MusicNotesPrefs.bundle'
server = ROOT / 'AudioSnapshotServer2/.theos/obj/AudioSnapshotServer.dylib'
capture = ROOT / 'MusicNotesCapture/.theos/obj/MusicNotesCapture.dylib'
run('python3', ROOT / 'tools/macho-check.py', ui, prefs / 'MusicNotesPrefs', server, capture)
for binary in [ui, prefs / 'MusicNotesPrefs', server, capture]:
    run('xcrun', 'lipo', binary, '-verify_arch', 'arm64', 'arm64e')

for variant, architecture, prefix in [('roothide', 'iphoneos-arm64e', ''),
                                      ('rootless', 'iphoneos-arm64', 'var/jb')]:
    with tempfile.TemporaryDirectory(prefix='musicnotes-package-') as tmp:
        stage = Path(tmp)
        library = stage / prefix / 'Library'
        dylibs = library / 'MobileSubstrate/DynamicLibraries'
        dylibs.mkdir(parents=True)
        shutil.copy2(ui, dylibs / ui.name)
        shutil.copy2(server, dylibs / server.name)
        shutil.copy2(capture, dylibs / capture.name)
        shutil.copy2(ROOT / 'MusicNotesCapture/MusicNotesCapture.plist', dylibs)
        shutil.copy2(ROOT / 'MusicNotes/MusicNotes.plist', dylibs)
        shutil.copy2(ROOT / 'AudioSnapshotServer2/AudioSnapshotServer.plist', dylibs)
        shutil.copytree(prefs, library / 'PreferenceBundles/MusicNotesPrefs.bundle')
        loader = library / 'PreferenceLoader/Preferences'
        loader.mkdir(parents=True)
        shutil.copy2(ROOT / 'MusicNotes/layout/Library/PreferenceLoader/Preferences/MusicNotesPrefs.plist', loader)
        control_dir = stage / 'DEBIAN'
        control_dir.mkdir()
        control = (ROOT / 'MusicNotes/control').read_text().replace(
            'Architecture: iphoneos-arm\n', f'Architecture: {architecture}\n')
        installed_size = sum(p.stat().st_size for p in library.rglob('*') if p.is_file())
        control += f'Installed-Size: {(installed_size + 1023) // 1024}\n'
        (control_dir / 'control').write_text(control)
        for name in ['postinst', 'prerm']:
            shutil.copy2(ROOT / 'MusicNotes/layout/DEBIAN' / name, control_dir / name)
        for path in stage.rglob('*'):
            path.chmod(0o755 if path.is_dir() else 0o644)
        for path in [dylibs / ui.name, dylibs / server.name, dylibs / capture.name,
                     library / 'PreferenceBundles/MusicNotesPrefs.bundle/MusicNotesPrefs',
                     control_dir / 'postinst', control_dir / 'prerm']:
            path.chmod(0o755)
        package = output / f'MusicNotes_2.3.6_{variant}_{architecture}.deb'
        run('dpkg-deb', '--build', '--root-owner-group', '-Zgzip', stage, package)
        run('dpkg-deb', '--info', package)

print(f'Packages saved to {output}')
