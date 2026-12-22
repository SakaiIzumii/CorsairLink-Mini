#!/usr/bin/env python3
"""Real pyserial with a local PTY, not a board. Uses synthetic data only."""
import os, pty, signal, subprocess, sys, tempfile, time, tty
from pathlib import Path

src = Path(__file__).resolve().parents[1]/'tools/flash.py'
def exercise(profile,title):
    master, slave = pty.openpty()
    try:
        tty.setraw(slave)
        path = os.ttyname(slave)
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.Popen([sys.executable, '-I', '-u', str(src), '--listen','--port', path],
                                    env={**os.environ, 'HOME':tmp},
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            try:
                time.sleep(0.7)
                if proc.poll() is not None:
                    sys.exit('Host does not support test PTY: '+proc.stderr.read().decode()[:230])
                fixture = (b'other-device:never-copy-this-string\n'+
                           b'CL3 READY 100 120 30 149 0 0\n'+
                           b'CL3 READY 102 100 120 149 0 0\n'+
                           b'CL3 FAIL 5 5 2 extra-field\n'+
                           b'CL3 READY 3000 1000 1100 149 7 0\n'+
                           b'CL3 READY 1200 900 1000 149 3 0\r\n'+
                           b'CL3 READY 1400 1100 1200 149 3 0\r\n'+
                           b'CL3 READY 1300 1000 1100 149 3 0\r\n'+
                           b'CL3 READY 1550 1300 1400 149 1 1\r\n'+
                           b'CL3 FAIL 750 8 12\n'*8)
                fixture=fixture.replace(b'149 3 0',f'149 {profile} 0'.encode('ascii'))
                os.write(master,fixture)
                out, err = proc.communicate(timeout=6)
                assert proc.returncode == 0, err[:200]
                dest = list(Path(tmp).rglob('CL-USB-*.txt'))
                assert len(dest)==1
                doc=dest[0].read_text()
                assert f'{title} · 3 次正常启动中位数' in doc and '热点 1000，DHCP 1100，后台 1300' in doc
                assert title in doc and '临时恢复' in doc and doc.count('DHCP 启动')==8
                assert b'never-copy-this-string' not in out+err+doc.encode() and 'extra-field' not in doc
                assert not (dest[0].stat().st_mode & 0o077)
                print('PASS pyserial via pseudo-terminal: summary allowlist, stage errors, recovery, grouped median, file permissions')
            finally:
                if proc.poll() is None:
                    proc.send_signal(signal.SIGINT)
                    proc.wait(timeout=5)
    finally:
        os.close(master)
        os.close(slave)

for code,name in ((3,'极速'),(4,'实时'),(5,'冲刺'),(6,'低延迟')):
    exercise(code,name)
