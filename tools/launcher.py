#!/usr/bin/env python3
"""Cross-platform public installer menu. No automatic selection of a serial port."""
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from flash import BASE, SIZE, check_bundle, esptool, provision, public_template, require, run


def select_backup():
    root = Path.home() / 'CorsairLink-Backups'
    if not root.is_dir() or root.is_symlink() or getattr(root, 'is_junction', lambda: False)():
        print('未找到正常备份目录：', root)
        return None
    candidates = sorted(
        f for f in root.glob('C5-*.bin')
        if re.fullmatch(r'C5-[0-9a-f]{12}-[0-9]{8}-[0-9]{6}-[0-9a-f]{6}\.bin', f.name)
        and f.is_file() and not f.is_symlink() and f.stat().st_size == SIZE
        and f.with_suffix('.sha256').is_file() and not f.with_suffix('.sha256').is_symlink())
    if not candidates:
        print('没有完整的备份文件对，请检查：', root)
        return None
    print('此操作会恢复整块 Flash，并不是安装新版。首次原厂备份通常是该板最早的一份。')
    for i, f in enumerate(candidates, 1):
        print('  %d. %s' % (i, f.name))
    v = input('输入备份序号（回车取消）：').strip()
    if not re.fullmatch('[1-9][0-9]{0,5}', v) or int(v) > len(candidates):
        print('未选择备份。')
        return None
    return candidates[int(v)-1]


def menu():
    os.umask(0o077)
    print('\n  CorsairLink Mini  1.0.0  |  USB 公开版  |  ESP32-C5')
    print('  只操作独立开发板。不要把电脑连接车机的 USB 口。\n')
    require(esptool.__version__ == '5.7.0', '烧录工具版本不符，请完整解压原包。')
    data = check_bundle(BASE)
    require(public_template(data), '不是公开 USB 模板。')
    provision(data)
    print('  离线校验通过。此时未打开串口。')
    while True:
        print('\n  1   识别开发板     不写入 Flash，第一次请先选这个')
        print('  2   安装固件       自动备份 → 校验 → 写入 → 复验  460800')
        print('  3   低速安装       步骤相同，串口不稳定时用          115200')
        print('  4   USB 启动诊断   只读启动摘要，连接后短按 EN')
        print('  5   恢复备份       仅限同一块板，仍先备份现状')
        print('  6   打开连接卡目录  只在成功安装后使用相应的本机连接卡')
        print('  0   退出')
        choice = input('\n请选择：').strip()
        if choice in ('', '0'):
            return 0
        if choice == '6':
            cards = Path.home()/'CorsairLink-Cards'
            if not cards.is_dir() or cards.is_symlink():
                print('尚无本地连接卡目录，请先安装。')
            elif sys.platform == 'win32':
                os.startfile(str(cards))
            elif sys.platform == 'darwin':
                subprocess.run(['/usr/bin/open', str(cards)], check=False)
            else:
                print(cards)
            continue
        if choice not in ('1', '2', '3', '4', '5'):
            print('请输入 0 至 6 的数字。')
            continue
        try:
            if choice == '5':
                source = select_backup()
                if not source:
                    continue
                args = ['--restore', str(source)]
            else:
                args = {'1':['--probe'], '2':[], '3':['--baud', '115200'], '4':['--listen']}[choice]
            print()
            code = run(args)
            if code == 0 and choice == '1':
                print('板型和容量符合。请先核对实物天线通路，再选 2，重新选择同一块板。')
            if code == 0 and choice in ('2','3'):
                print('选 6 打开连接卡目录。请妥善保留备份和连接卡。')
        except (KeyboardInterrupt, EOFError):
            print('\n已中止。若写入未完成，请保留原件备份，重新进入下载模式后再操作。')
            return 2
        except Exception as exc:
            print('\n本次操作中止：', exc)
            print('不要删除已生成的备份。端口占用请关闭串口助手；通讯不稳可用菜单 3。')
            print('若已开始写入但未完成，请稳定供电后重进下载模式，再安装或用最早的完好备份恢复。')


if __name__ == '__main__':
    try:
        if sys.argv[1:] not in ([], ['--check']):
            sys.exit('请使用菜单，或传入 --check 进行离线校验。')
        sys.exit(run(['--check']) if len(sys.argv) > 1 else menu())
    except (Exception, KeyboardInterrupt) as exc:
        print('\n已中止：', exc)
        print('请完整解压原包，并保留终端信息和已生成的备份。')
        sys.exit(1)
