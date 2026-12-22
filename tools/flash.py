#!/usr/bin/env python3
"""Install a CorsairLink USB bundle or restore that board's full local backup."""
from __future__ import annotations
import argparse
import contextlib
import hashlib
import io
import os
from pathlib import Path
import re
import secrets
import struct
import sys
import time

import espsecure
import esptool
from serial.tools import list_ports

BASE = Path(__file__).resolve().parent
SIZE = 16 * 1024 * 1024
BASE_ADDR = 0x2000
APP_ADDR = 0x10000
APP_SIZE = 0x400000
CHIP_ID = 23
LAYOUT = (
    (1, 2, 0x9000, 0x5000, b'nvs'),
    (1, 0, 0xe000, 0x2000, b'otadata'),
    (0, 16, APP_ADDR, APP_SIZE, b'app0'),
    (0, 17, 0x410000, APP_SIZE, b'app1'),
)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def require(ok, message):
    if not ok:
        raise ValueError(message)


def image(path, checksum, limit=SIZE):
    require(0 < path.stat().st_size <= limit and checksum.stat().st_size <= 512,
            '文件大小不符合要求。')
    data = path.read_bytes()
    require(checksum.read_text('utf-8').strip() == digest(data) + '  ' + path.name,
            'SHA-256 或文件名不符，拒绝写入。请保留原始文件名和配套校验文件。')
    return data


def check_header(d):
    require(len(d) > 32 and d[0] == 0xe9 and 1 <= d[1] <= 16 and
            d[2:4] == b'\x02\x4f' and struct.unpack_from('<H', d, 12)[0] == CHIP_ID and
            struct.unpack_from('<HH', d, 15) == (100, 199) and d[23] == 1,
            '镜像头与 ESP32-C5 rev 1.x / DIO 80 MHz / 16 MB 不匹配。')
    # The checksum byte is the last byte before the SHA-256, after 16-byte alignment.
    pos = 24
    for _ in range(d[1]):
        require(pos + 8 <= len(d), '镜像段不完整。')
        pos += 8 + struct.unpack_from('<I', d, pos+4)[0]
    end = (pos + 16) & ~15
    require(end + 32 <= len(d) and hashlib.sha256(d[:end]).digest() == d[end:end+32],
            '内嵌镜像摘要不符。')
    return end + 32


def check_bundle(folder):
    sums = folder/'image.sha256'
    require(sums.stat().st_size <= 512, '校验文件过长。')
    m = re.fullmatch(r'[a-f0-9]{64}  (CorsairLink-([0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3})-at-0x2000\.bin)',
                     sums.read_text('utf-8').strip())
    require(m, 'USB 发布包标识不正确。')
    d = image(folder/m[1], sums, APP_ADDR-BASE_ADDR+APP_SIZE)
    part = 0x8000-BASE_ADDR
    app = d[APP_ADDR-BASE_ADDR:]
    require(0x11000 <= len(app) <= APP_SIZE and len(app) % 0x10000 == 0x1000,
            'USB 镜像长度错误，不能将 OTA 文件当作完整安装包。')
    end = check_header(d[:part])
    require(d[end:part] == b'\xff'*(part-end), '引导段填充异常。')
    for i, (kind, subtype, off, size, label) in enumerate(LAYOUT):
        entry = struct.pack('<HBBII16sI', 0x50aa, kind, subtype, off, size, label, 0)
        require(d[part+32*i:part+32*(i+1)] == entry, '分区表异常。')
    mark = part + len(LAYOUT)*32
    # ESP-IDF uses this MD5 purely as a partition-table integrity checksum.
    md = hashlib.md5(d[part:mark], usedforsecurity=False).digest()
    require(d[mark:mark+32] == b'\xeb\xeb'+b'\xff'*14+md and
            not d[mark+32:APP_ADDR-BASE_ADDR].strip(b'\xff'), '分区表或初始设置异常。')
    require(check_header(app) == len(app)-4096 and app[32:36] == b'\x32\x54\xcd\xab' and
            app[48:80].split(b'\0')[0] == m[2].encode() and
            app[80:112].split(b'\0')[0] == b'corsairlink' and app[-4096:-4094] == b'\xe7\x02',
            '应用版本、项目或签名格式不符。')
    public = (folder/'ota-public.pem').read_bytes()
    require(public.startswith(b'-----BEGIN PUBLIC KEY-----') and len(public) < 2048,
            '需要此发布包的 OTA 验证公钥。')
    # esptool 5.7.0 accepts the STRING "2". Empty optional signature blocks are normal.
    with contextlib.redirect_stdout(io.StringIO()):
        espsecure.verify_signature(version='2', hsm=False, hsm_config=None,
                                   keyfile=io.BytesIO(public), datafile=io.BytesIO(app))
    print(f'✓ CorsairLink {m[2]} · 文件、布局及应用 RSA 签名与随包公钥一致。')
    print(f'  USB 合并镜像 {len(d):,} 字节 · 起始地址 0x2000')
    return d


def probe(chip):
    require(chip.CHIP_NAME == 'ESP32-C5', '不是 ESP32-C5，停止。')
    require(not (chip.secure_download_mode or chip.get_secure_boot_enabled() or
                 chip.get_flash_encryption_enabled()), '该板安全配置不适用于此安装器，停止。')
    rev = chip.get_chip_revision()
    require(100 <= rev <= 199, '本版仅适用 ESP32-C5 rev 1.x。')
    mac = bytes(chip.read_mac())
    require(len(mac) == 6 and mac not in (bytes(6), b'\xff'*6), '无法确认开发板编号。')
    ident = digest(mac)[:12]
    print('ESP32-C5 rev %d.%d · 本地备份编号 %s' % (rev//100, rev%100, ident))
    print(' / '.join(chip.get_chip_features()))
    return ident


def windows_usb_ports():
    # Only USB serial adapters, never present the motherboard COM or Bluetooth ports.
    found = {}
    for p in list_ports.comports():
        device = str(p.device or '').strip().upper()
        if not re.fullmatch(r'COM[1-9][0-9]{0,3}', device):
            continue
        info = ' '.join(str(getattr(p, field, '') or '') for field in ('description', 'hwid', 'manufacturer'))
        if re.search(r'BTHENUM|Bluetooth|蓝牙', info, re.I):
            continue
        vid = getattr(p, 'vid', None)
        if not (vid is not None or re.search(r'USB|CH34[0-9]|CH91[0-9]|CP210|FTDI', info, re.I)):
            continue
        if vid == 0x1a86 or re.search(r'CH34[0-9]|CH91[0-9]', info, re.I):
            label = 'WCH / CH34x 系列'
        elif vid == 0x303a:
            label = 'Espressif USB'
        else:
            label = 'USB 串口'
        found[device] = label
    return dict(sorted(found.items(), key=lambda it: int(it[0][3:])))


def choose_windows_port():
    ports = windows_usb_ports()
    if not ports:
        print('没找到 USB 串口。先按 Win+X → 设备管理器 → 端口 (COM 和 LPT)。')
        print('换一根能传数据的 USB 线；若 CH340 有黄色叹号，先用 Windows 更新或 WCH 官方驱动。')
        print('接好后返回菜单重新选择即可。')
        return None
    for port, label in ports.items():
        print('  %-8s %s' % (port, label))
    v = input('输入开发板端口（例如 COM5 或 5，回车取消）：').strip().upper()
    if re.fullmatch('[1-9][0-9]{0,3}', v):
        v = 'COM'+v
    if v not in ports:
        print('没有选择列表中的端口，本次取消。')
        return None
    print('已选择 '+v+'。如果一直显示 Connecting，请按住 IO28，短按 EN，松开 IO28。')
    return v


def choose_port():
    if os.name == 'nt':
        return choose_windows_port()
    ports = sorted(set(p.device for p in list_ports.comports()
                       if p.device.startswith('/dev/cu.') and
                       (p.vid in (0x1a86, 0x303a, 0x10c4, 0x0403) or
                        'wchusbserial' in p.device or 'usbserial' in p.device)))
    if not ports:
        print('没发现 USB 串口。请使用能传数据的 USB 线连接开发板和 Mac，再重试。')
        return None
    for i, port in enumerate(ports, 1):
        print(i, port)
    sel = input('确认是开发板的串口，再输入编号（回车退出）：').strip()
    if re.fullmatch(r'[1-9][0-9]{0,3}', sel) and int(sel) <= len(ports):
        return ports[int(sel)-1]
    return None


def save_new(path, blob):
    with path.open('xb') as f:
        f.write(blob)
        f.flush()
        os.fsync(f.fileno())


PUBLIC_MARKER = b'CL-USB-NVS-v1-saved10'
NVS_START = 0x9000 - BASE_ADDR
NVS_SIZE = 0x5000


def public_template(data):
    return PUBLIC_MARKER in data[APP_ADDR-BASE_ADDR:]


def provision(data):
    """Populate only the blank NVS region, never the signed application."""
    from esp_idf_nvs_partition_gen.nvs_partition_gen import NVS, Page
    end = NVS_START + NVS_SIZE
    require(public_template(data) and data[NVS_START:end] == b'\xff' * NVS_SIZE,
            '需要空白 NVS 的公开版 USB 模板。')
    ssid = 'CorsairLink-' + secrets.token_hex(3).upper()
    alphabet = 'ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789'
    password = ''.join(secrets.choice(alphabet) for _ in range(16))
    # network_t (main/model.h), format 5. CH149, realtime, legacy, !local_only, !ht40, !ac.
    config = struct.pack('<32s41s7B', ssid.encode(), password.encode(), 149, 4, 1, 0, 5, 0, 0)
    buf = io.BytesIO()
    # Espressif's generator automatically appends the final reserved page.
    with NVS(buf, NVS_SIZE - 4096, Page.VERSION2) as nvs:
        nvs.write_namespace('corsair')
        nvs.write_entry('saved10', config, 'binary')
    region = buf.getvalue()
    require(len(region) == NVS_SIZE and region.count(config) == 1 and
            region[-4096:] == b'\xff'*4096, 'NVS 配置生成失败，未写入。')
    card = ('CorsairLink Mini · 私人连接卡（不要分享）\n\n'
            f'热点名称：{ssid}\n初始密码：{password}\n'
            '管理页面：http://192.168.50.1/\n'
            '5 GHz · CH149 · 仅提供局域网，提示无互联网时保留连接。\n'
            '仅在本次安装校验成功后有效；如已自行改密，请使用新密码。\n'
            '已连入的设备可以更改设置，请只让可信设备接入。\n')
    return data[:NVS_START] + region + data[end:], card.encode('utf-8-sig')


def save_card(backup_path, content):
    directory = Path.home()/'CorsairLink-Cards'
    directory.mkdir(mode=0o700, exist_ok=True)
    require(directory.is_dir() and not directory.is_symlink() and
            not getattr(directory, 'is_junction', lambda: False)(), '连接卡目录异常。')
    if os.name == 'posix':
        directory.chmod(0o700)
    dest = directory / (backup_path.stem + '.txt')
    save_new(dest, content)
    require(dest.read_bytes() == content, '本机连接卡无法复验，未写入。')
    return dest


def backup(stub, ident):
    out = Path.home()/'CorsairLink-Backups'
    out.mkdir(mode=0o700, exist_ok=True)
    require(out.is_dir() and not out.is_symlink() and
            not getattr(out, 'is_junction', lambda: False)(), '备份目录异常，请检查。')
    stamp = time.strftime('%Y%m%d-%H%M%S')
    dst = out/f'C5-{ident}-{stamp}-{secrets.token_hex(3)}.bin'
    print('1 / 3  备份现有 16 MiB Flash，可能需要数分钟：', dst, flush=True)
    original = esptool.read_flash(stub, 0, SIZE)
    require(original is not None and len(original) == SIZE, '备份不完整，未写入。')
    save_new(dst, original)
    sums = dst.with_suffix('.sha256')
    save_new(sums, (digest(original)+'  '+dst.name+'\n').encode())
    saved = image(dst, sums)
    require(saved == original, '磁盘备份与读回内容不一致，未写入。')
    esptool.verify_flash(stub, [(0, saved)])
    print('✓ 已核对磁盘备份和板上原件，请保留 .bin 与 .sha256。', flush=True)
    return dst


STAGES = {
    1: 'NVS / 配置', 2: '网络接口与事件循环', 3: '静态地址 / DHCP 选项',
    4: 'Wi-Fi 初始化 / 缓冲', 5: '地区、频段或信道设置', 6: 'Wi-Fi 启动',
    7: '实际频段、信道与带宽核对', 8: 'DHCP 启动', 9: '管理页启动'
}
PROFILES = ('均衡', '基准', '大缓冲', '极速', '实时', '冲刺', '低延迟')


def serial_record(raw):
    # Never copy a raw console line into a report. Only accept our numeric schema.
    if not isinstance(raw, bytes) or len(raw) > 96:
        return None
    parts = raw.strip().split()
    if not (len(parts) in (5,8) and parts[0] == b'CL3' and
            all(re.fullmatch(rb'-?[0-9]{1,10}', x) for x in parts[2:])):
        return None
    fields = list(map(int, parts[2:]))
    if parts[1] == b'READY' and len(fields) == 6:
        elapsed, ap, dhcp, ch, profile, safe = fields
        if (0 <= ap <= elapsed < 600000 and 0 < dhcp <= elapsed and
                ch in (149,153,157,161) and profile in range(len(PROFILES)) and safe in (0,1)):
            return dict(status='ready', ms=elapsed, ap=ap, dhcp=dhcp, channel=ch,
                        profile=PROFILES[profile], recovery=bool(safe))
    if parts[1] == b'FAIL' and len(fields) == 3:
        ms, stage, code = fields
        if 0 <= ms < 600000 and stage in STAGES and -2147483648 <= code < 2147483648:
            return dict(status='error', ms=ms, stage=stage, code=code)
    return None


def listen(port):
    import serial
    from statistics import median
    print('启动诊断 · 不刷写，不发送串口指令。串口打开可能触发板上复位。')
    print('连好天线后短按 EN（不要按 IO28），可重复 3 次。不要在 OTA 或试用时操作。')
    print('只保留本固件的数值摘要。75 秒或 12 条结束，按 Control+C 可提前结束。')
    lines, ready = [], []
    notes = ['CorsairLink · USB 启动诊断（应用计时器，非完整上电耗时）']
    serial_port = serial.Serial(port=None, baudrate=115200, timeout=0.5)
    serial_port.dtr = False
    serial_port.rts = False
    serial_port.port = port
    with serial_port:
        end = time.monotonic()+75
        try:
            while len(lines) < 12 and time.monotonic() < end:
                record = serial_record(serial_port.read_until(b'\n', size=100))
                if not record:
                    continue
                lines.append(record)
                if record['status'] == 'ready':
                    message = ('✓ CH {channel} · {profile} · 热点 {ap} ms · DHCP {dhcp} ms · 后台 {ms} ms').format(**record)
                    if record['recovery']:
                        message += '（临时恢复）'
                    if not record['ap']:
                        message += '（未收到热点启动事件）'
                    if not record['recovery'] and record['ap']:
                        ready.append(record)
                else:
                    message = ('启动异常 · {ms} ms · 阶段 {stage} · 错误 {code} · ').format(**record) + STAGES[record['stage']]
                notes.append(message)
                print(message, flush=True)
        except KeyboardInterrupt:
            pass
    if not lines:
        print('未读到本版摘要。请核对串口，松开 IO28，重开工具后按 EN；无 EN 则检查供电和板型。')
        return 2
    for ch, profile in sorted(set((v['channel'],v['profile']) for v in ready)):
        group=[r for r in ready if r['channel']==ch and r['profile']==profile]
        if len(group)>=3:
            values=[median(x[k] for x in group) for k in ('ap','dhcp','ms')]
            note=(f'CH {ch} · {profile} · {len(group)} 次正常启动中位数 / ms：'
                  f'热点 {values[0]}，DHCP {values[1]}，后台 {values[2]}。')
            notes.append(note)
            print(note)
    directory = Path.home()/'CorsairLink-Reports'
    directory.mkdir(mode=0o700,exist_ok=True)
    dest = directory/('CL-USB-'+time.strftime('%Y%m%d-%H%M%S')+'-'+secrets.token_hex(2)+'.txt')
    save_new(dest, ('\n'.join(notes)+'\n').encode())
    print('已保存启动摘要：', dest)
    return 0


def run(argv=None):
    os.umask(0o077)
    p = argparse.ArgumentParser(description='CorsairLink Mini · 仅用于独立开发板')
    p.add_argument('--port', help='指定开发板串口；留空时手选')
    p.add_argument('--baud', type=int, default=460800, choices=[115200, 230400, 460800])
    group = p.add_mutually_exclusive_group()
    group.add_argument('--listen',action='store_true',help='被动读取启动摘要，不刷写')
    group.add_argument('--check', action='store_true', help='只验证安装包，不访问串口')
    group.add_argument('--probe', action='store_true', help='识别芯片和容量，会复位开发板，不写 Flash')
    group.add_argument('--restore', type=Path, help='恢复此开发板的 .bin 备份，文件名不能改')
    args = p.parse_args(argv)
    if args.listen:
        port = args.port or choose_port()
        return listen(port) if port else 2
    offset = BASE_ADDR
    if args.restore:
        f = args.restore.expanduser().resolve(strict=True)
        data = image(f, f.with_suffix('.sha256'))
        require(len(data) == SIZE, '备份不是完整 16 MiB。')
        offset = 0
    elif not args.probe:
        data = check_bundle(BASE)
        if args.check:
            if public_template(data):
                provision(data)  # in-memory self-test; do not save any credentials
                print('✓ NVS 生成自检通过。未生成连接卡。')
            print('离线检查结束。未访问串口。')
            return 0
    print('仅连接目标开发板，不要连接车机。识别时会复位，操作期间不要拔线。')
    port = args.port or choose_port()
    if not port:
        return 2
    with esptool.detect_chip(port=port) as chip:
        ident = probe(chip)
        if args.restore:
            require(f.name.startswith('C5-'+ident+'-') and f.suffix == '.bin',
                    '备份编号与当前开发板不符。')
        stub = esptool.run_stub(chip)
        esptool.attach_flash(stub)
        capacity = esptool.detect_flash_size(stub)
        print('Flash:', capacity)
        require(capacity == '16MB', '不是 16MB Flash 或读取失败，未写入。')
        if args.probe:
            print('✓ 识别完成，未写入 Flash。天线类型和选择线路请核对实物。')
            esptool.reset_chip(stub)
            return 0
        what = '恢复本板 16 MiB 备份' if args.restore else '安装固件，覆盖原程序和设置'
        if input(what+'。确认后会先备份现状，再写入。输入 YES 继续，其他输入取消：').strip() != 'YES':
            esptool.reset_chip(stub)
            print('已取消，未写入。')
            return 2
        if args.baud != 115200:
            stub.change_baud(args.baud)
        saved = backup(stub, ident)
        card_path = None
        if not args.restore and public_template(data):
            data, card = provision(data)
            card_path = save_card(saved, card)
        print('2 / 3  正在写入，请保持供电。', flush=True)
        esptool.write_flash(stub, [(offset, data)])
        print('3 / 3  正在比对写入内容。', flush=True)
        esptool.verify_flash(stub, [(offset, data)])
        print('✓ 写入校验成功。')
        if card_path:
            print('本次私人连接卡（不要分享）：', card_path)
            print('请用连接卡里的热点名和密码连接，再打开 http://192.168.50.1/')
        esptool.reset_chip(stub)
    if not args.restore:
        print('若未自动重启，松开 IO28，短按 EN 或重新插电。')
        if not card_path:
            print('请查看安装包同目录的个人连接卡。')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(run())
    except (Exception, KeyboardInterrupt) as exc:
        print('操作中止：', exc)
        print('请保留终端信息和已生成的备份。若通讯不稳，可用 --baud 115200 重试。')
        print('无自动下载电路时：按住 IO28，短按 EN 后松开 IO28，再运行工具。')
        sys.exit(1)
