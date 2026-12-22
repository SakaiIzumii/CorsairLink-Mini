#!/usr/bin/env python3
"""Build public, credential-free USB installers. Never package an existing USB directory."""
import argparse
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import zipfile

from flash import PUBLIC_MARKER, check_bundle, digest, provision, require, save_new
from release import ROOT, TOOLS, gather


def pack(folder, platform, version, output):
    name = f'CorsairLink-Mini-{version}-{platform}-USB-r1'
    target = output / (name + '.zip')
    with zipfile.ZipFile(target, 'x', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for src in sorted(folder.rglob('*')):
            require(not src.is_symlink(), 'No links in installer')
            if src.is_dir():
                continue
            path = src.relative_to(folder).as_posix()
            require(src.is_file() and not set(src.parts) & {'private', '__pycache__', '.git'},
                    'Unexpected input')
            data = src.read_bytes()
            require(not any(s in data for s in (b'/Users/', b'CL-CONFIG-', b'-----BEGIN RSA PRIVATE KEY-----\nMII',
                                                b'-----BEGIN PRIVATE KEY-----\nMII')), 'Private data: ' + path)
            item = zipfile.ZipInfo(name + '/' + path, (2026, 1, 1, 0, 0, 0))
            item.create_system = 3
            item.external_attr = (stat.S_IFREG | (0o755 if path.endswith('.command') else 0o644)) << 16
            z.writestr(item, data, compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
    with zipfile.ZipFile(target) as z:
        require(z.testzip() is None, 'ZIP CRC mismatch')
    return digest(target.read_bytes()) + '  ' + target.name + '\n'


def main():
    os.umask(0o077)
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('dest', type=Path)
    p.add_argument('--cache', required=True, type=Path, help='Verified Windows dependency cache')
    p.add_argument('--offline', action='store_true')
    args = p.parse_args()
    dst = args.dest.expanduser().absolute()
    require(not dst.exists() and not dst.is_symlink(), 'Choose a new destination')
    private = ROOT/'private'
    require(not private.is_symlink() and (private/'public-usb-v1').is_file()
            and not (private/'access.json').exists(), 'Need configure.py --public-usb in a clean checkout')
    header = ('#define CL_SSID ""\n#define CL_WIFI ""\n#define CL_CHANNEL 149\n'
              '#define CL_BUILD_STAMP "CL-USB-NVS-v1-saved10"\n')
    require((ROOT/'main/access.h').read_text('ascii') == header, 'Not a public build header')
    dst.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dst.parent) as t:
        root = Path(t)
        out = root/'out'
        out.mkdir()
        common = root/'common'
        common.mkdir()
        version, app = gather(common)
        require(version == '1.0.0' and app.count(PUBLIC_MARKER) == 1 and b'CL-CONFIG-' not in app,
                'Expected signed 1.0.0 USB application with blank defaults')
        provision(check_bundle(common))  # exercise generator in RAM; no cards in ZIPs
        for path in (ROOT/'LICENSE', TOOLS/'flash.py', TOOLS/'launcher.py', ROOT/'docs/hardware-selection.jpg'):
            save_new(common/path.name, path.read_bytes())
        readme = (ROOT/'docs/USB安装.txt').read_text('utf-8')
        save_new(common/'README.txt', readme.replace('\n','\r\n').encode('utf-8-sig'))
        subprocess.run([sys.executable, '-B', str(TOOLS/'firmware_notices.py'),
                        str(common/'firmware-licenses')], check=True)
        mac, win = root/'mac', root/'win'
        mac.mkdir()
        save_new(mac/'START.command', (TOOLS/'START.command').read_bytes())
        subprocess.run([sys.executable, '-B', str(TOOLS/'windows/stage.py'), str(win),
                        '--cache', str(args.cache), *(['--offline'] if args.offline else [])], check=True)
        sums = ''
        for folder, label in [(win, 'Windows-x64'), (mac, 'macOS')]:
            for src in common.rglob('*'):
                require(not src.is_symlink(), 'No links in common assets')
                if src.is_file():
                    path = folder/src.relative_to(common)
                    path.parent.mkdir(exist_ok=True, parents=True)
                    save_new(path, src.read_bytes())
            subprocess.run([sys.executable, '-I', '-B', str(folder/'launcher.py'), '--check'], check=True)
            sums += pack(folder, label, version, out)
        save_new(out/'SHA256SUMS.txt', sums.encode('ascii'))
        out.rename(dst)
        print(sums, end='')


if __name__ == '__main__':
    main()
