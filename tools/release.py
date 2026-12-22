#!/usr/bin/env python3
"""Build a private USB bundle (or a single signed OTA file) from a finished IDF build.
Run with the IDF Python environment containing esptool 5.7.0 and cryptography.
Refuses to overwrite a destination. Never copies a private signing key.
"""
from __future__ import annotations
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa

from flash import BASE_ADDR, APP_ADDR, check_bundle, digest, require, save_new

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT/'tools'
BUILD = ROOT/'build'


def gather(path):
    cfg = json.loads((BUILD/'flasher_args.json').read_text('utf-8'))
    require(cfg['extra_esptool_args']['chip'] == 'esp32c5' and
            cfg['flash_settings'] == {'flash_mode':'dio', 'flash_size':'keep', 'flash_freq':'80m'},
            'Unexpected target or flash settings.')
    segments = {int(addr, 0): (BUILD/name).read_bytes() for addr, name in cfg['flash_files'].items()}
    require(sorted(segments) == [BASE_ADDR, 0x8000, 0xe000, APP_ADDR], 'Wrong partition layout.')
    app = segments[APP_ADDR]
    version = app[48:80].split(b'\x00')[0].decode('ascii')
    require(re.fullmatch(r'(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}', version),
            'Expected a strict numeric release version.')
    img = path/f'CorsairLink-{version}-at-0x2000.bin'
    subprocess.run([sys.executable, '-I', '-m', 'esptool', '--chip', 'esp32c5', 'merge-bin',
                    '--target-offset', '0x2000', '-o', str(img), '@flash_args'],
                   cwd=BUILD, check=True)
    img.chmod(0o600)
    merged = img.read_bytes()
    cursor = 0
    for addr, segment in sorted(segments.items()):
        start = addr - BASE_ADDR
        require(start >= cursor and not merged[cursor:start].strip(b'\xff'), 'Non-FF gap or overlap.')
        require(merged[start:start+len(segment)] == segment, f'Bad data at {addr:#x}')
        cursor = start + len(segment)
    require(len(merged) == cursor, 'Bad merged length.')
    save_new(path/'image.sha256', (digest(merged)+'  '+img.name+'\n').encode())
    key = serialization.load_pem_private_key((ROOT/'private/ota-owner.pem').read_bytes(), None)
    require(isinstance(key, rsa.RSAPrivateKey) and key.key_size == 3072, 'Wrong owner key type.')
    save_new(path/'ota-public.pem', key.public_key().public_bytes(
        serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
    check_bundle(path)
    return version, app


def screens(dst):
    subprocess.run([sys.executable, '-I', str(ROOT/'demo/render.py'), str(dst/'后台模拟器.html')], check=True)
    compare = (TOOLS/'bench/compare.html').read_text('utf-8')
    require(compare.count('/*@STATS*/') == 1, 'Template or stats missing.')
    compare = compare.replace('/*@STATS*/', (TOOLS/'bench/stats.js').read_text('utf-8'))
    save_new(dst/'路测复盘.html', compare.encode())


def tools(dst):
    for name in ['flash.py','安装到开发板.command','仅识别开发板.command','一键实测.command','双端路测.command','USB启动诊断.command']:
        save_new(dst/name, (TOOLS/name).read_bytes())
        if name.endswith('.command'):
            (dst/name).chmod(0o700)
    (dst/'bench').mkdir(mode=0o700)
    for name in ['bench.py','stats.js','qr.swift','ui.html','sweep.py','sweep_core.py','sweep_report.py','sweep.html']:
        save_new(dst/'bench'/name, (TOOLS/'bench'/name).read_bytes())
    for name in ['先读我.txt','实车对照测试.md','升级与家庭测试.txt','一键实测说明.txt']:
        if (ROOT/'docs'/name).is_file():
            save_new(dst/name, (ROOT/'docs'/name).read_bytes())
    screens(dst)


def card(dst, qr=False):
    v = json.loads((ROOT/'private/access.json').read_text('utf-8'))
    header = (ROOT/'main/access.h').read_text('utf-8')
    expected = ''.join('#define CL_'+k.upper()+' '+json.dumps(v[k])+'\n'
                       for k in ('ssid','channel','wifi'))
    stamp = re.fullmatch(re.escape(expected)+r'#define CL_BUILD_STAMP "(CL-CONFIG-[a-f0-9]{32})"\n', header)
    require(stamp, 'Re-run configure.py and rebuild before packaging.')
    app = (BUILD/'corsairlink.bin').read_bytes()
    require(stamp[1].encode() in app, 'Rebuild with this configuration.')
    content = ('CorsairLink Mini  /  私人连接卡\n'
               '请放在安全位置。不要发群、不要把安装包交给别人。\n\n'
               '初始 Wi-Fi 名称：'+v['ssid']+'\n'
               '初始 Wi-Fi 密码：'+v['wifi']+'\n'
               '管理页：http://192.168.50.1/\n'
               '初始信道：'+str(v['channel'])+'　·　5 GHz　·　20 MHz\n'
               '1.0.0 免管理码，已接入的终端可变更网络配置。请只连接可信设备。\n'
               '只让可信设备接入；修改 Wi-Fi 后初始密码和入网码不再适用。请另存新密码。\n'
               '这张卡不含升级签名私钥。请单独将工程 private/ 目录离线备份。\n')
    save_new(dst/'连接卡-仅自己保留.txt',content.encode())
    if qr:
        # Wi-Fi alphabet is strictly restricted by configure.py. No admin code in the QR.
        secret = ('WIFI:T:WPA;S:'+v['ssid']+';P:'+v['wifi']+';;').encode()
        qrfile = dst/'WiFi入网码-仅自己保留.png'
        subprocess.run(['/usr/bin/swift', str(TOOLS/'bench/qr.swift'), str(qrfile)],
                       input=secret, check=True, timeout=60)
        qrfile.chmod(0o600)


def main():
    os.umask(0o077)
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('kind', choices=['usb','ota','preview'])
    p.add_argument('dest', type=Path, help='A NEW directory, not an existing directory or file')
    p.add_argument('--qr', action='store_true', help='Also generate personal Wi-Fi QR using macOS Swift')
    args = p.parse_args()
    dst = args.dest.expanduser().resolve()
    if dst.exists() or dst.is_symlink():
        sys.exit('Destination already exists. Choose a new directory.')
    dst.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dst.parent) as t:
        root = Path(t)
        out = root/'out'
        out.mkdir(mode=0o700)
        if args.kind == 'preview':
            screens(out)
        elif args.kind == 'usb':
            gather(out)
            tools(out)
            card(out, args.qr)
        else:
            version, app = gather(root)
            name = f'CorsairLink-{version}-OTA.bin'
            save_new(out/name, app)
            save_new(out/(name+'.sha256'), (digest(app)+'  '+name+'\n').encode())
        out.rename(dst)
    print('Created', dst, '· keep all images and personal files private.')


if __name__ == '__main__':
    main()
