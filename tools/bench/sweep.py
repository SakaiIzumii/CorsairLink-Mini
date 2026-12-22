#!/usr/bin/env python3
"""CorsairLink HomeLab 1.0 — one approved, local-only automatic Wi-Fi experiment."""
import argparse
import getpass
import http.client
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http.server import ThreadingHTTPServer

ROOT=Path(__file__).resolve().parent
sys.path.insert(0,str(ROOT))
from bench import Handler, Hub, SIZES, command, qr, wifi
from sweep_core import Sweep, Refused, check_board, ENDED, PROFILES, AC_VERSIONS
from sweep_report import BOOT_VERSIONS, BOARD_VERSIONS

GW='192.168.50.1'
LAN=ipaddress.ip_network(GW+'/24',strict=False)

def adapter():
    addr,net=wifi()
    if net!=LAN or addr==GW:
        raise ValueError('请让 Mac 连接 CorsairLink 的 Wi-Fi，并关闭其他网络连接后重试。')
    return addr


class Board:
    simulation=False
    def __init__(self,addr):
        self.addr=addr
        self.code=None

    def exchange(self,path,headers=None):
        # HTTPConnection: fixed AP and source Wi-Fi address, no redirect, no system HTTP proxy.
        conn=http.client.HTTPConnection(GW,80,timeout=2,source_address=(self.addr,0))
        try:
            conn.request('POST' if headers else 'GET',path,body=b'' if headers else None,headers=headers or {})
            r=conn.getresponse()
            raw=r.read(262145)
            if r.status!=200:
                if r.status==403:
                    if headers and 'X-CL-Code' in headers and raw==b'owner':
                        raise Refused('旧版管理码未通过，请核对后重启 Mac 工具。')
                    raise Refused('板端拒绝请求，请核对本地连接和固件版本。')
                if raw==b'clients':raise Refused('切档需要 Mac 与 iPhone 两台设备同时在线。')
                raise Refused('板端拒绝本次操作，请先检查固件版本、网络和接入设备。')
            if len(raw)>262144:raise Refused('板端报告异常。')
            return json.loads(raw)
        except (http.client.HTTPException,ValueError,RecursionError) as exc:
            raise OSError('无法读取热点回应。') from exc
        finally:
            conn.close()

    def read(self):
        return self.exchange('/report.json')

    def change(self, a, mode, profile, step):
        try:
            actual=adapter()
        except (ValueError,subprocess.SubprocessError) as err:
            raise Refused('未确认无线接口，暂停切档。') from err
        if actual!=self.addr:
            raise Refused('无法核对 Mac 无线接口，停止切档。')
        headers={'Origin':'http://'+GW, 'X-CL-Action':'local','X-CL-Boot':str(a['boot']),
                 'X-CL-Mode':mode,'X-CL-Profile':profile or 'balanced','X-CL-Step':step}
        # Only a 0.5.0 board gets the legacy credential. No retry or fallback on 403.
        if a['version']=='0.5.0':
            if not self.code:
                raise Refused('旧版需要先在 Mac 终端输入管理码。')
            headers['X-CL-Code']=self.code
        elif a['version'] not in BOOT_VERSIONS:
            raise Refused('不支持的固件版本，停止切档。')
        reply=self.exchange('/lab',headers)
        if reply!={'restart':True}:
            raise Refused('临时档未被确认。')


class MockBoard:
    """Opt-in local development only; no real AP, no RF or credentials."""
    simulation=True
    def __init__(self, clock=time.monotonic, *, version='1.0.0'):
        if version not in BOARD_VERSIONS:raise ValueError('unsupported mock board')
        self.clock=clock
        self.saved_ac=version in ('0.9.0','1.0.0')   # Demo baseline, not the real board's boot settings.
        self.epoch=clock()
        self.state=dict(schema=3,kind='corsairlink-ap',simulation=True,shared=True,version=version,
                        channel=149,boot=100,up=0,serving=True,five=True,safe=False,trial=0,update=0,
                        gateway=True,drops=0,syncs=0,stations=[{'id':1},{'id':2}])
        self.change(None,'restore','','')

    def read(self):
        up=int((self.clock()-self.epoch)*1000)
        if self.state['labId'] and up>=240000:
            self.change(None,'restore','','')
            up=0
        return dict(self.state,up=up,lab=max(0,240-up//1000) if self.state['labId'] else 0)

    def change(self,a,mode,profile,step):
        if mode=='restore':
            profile={'0.6.0':'turbo','0.7.0':'realtime','0.8.0':'realtime','0.9.0':'sprint','1.0.0':'pace'}.get(self.state['version'],'balanced')
            mode,step=('mixed' if profile=='balanced' else 'legacy'),''
            if self.saved_ac and self.state['version'] in AC_VERSIONS:mode='ac'
        if self.state['version'] in AC_VERSIONS:self.state['ac']=mode=='ac'
        ht=mode=='ht40'
        self.epoch=self.clock()
        self.state.update(boot=self.state['boot']+1,labId=step,canUpdate=not step,
                          profile=profile,ht40=ht,legacy=mode in ('ht40','legacy'),
                          protocols={'mixed':116,'ac':52}.get(mode,20),
                          buffers=dict(zip(('staticRx','dynamicRx','dynamicTx','rxBA'),PROFILES[profile])),
                          secondary=153 if ht else 0,width=40 if ht else 20,
                          rawSide=1 if ht else 0,radioReason='ok')


class AutoHandler(Handler):
    def valid_origin(self, post=False):
        hosts=self.headers.get_all('Host',[])
        if len(hosts)!=1 or hosts[0].lower() not in self.server.hosts or self.local_client():return False
        return not post or (self.headers.get_all('Origin',[])==['http://'+hosts[0].lower()] and
                  self.headers.get_all('X-CL-Lab',[])==['pulse'] and 'Transfer-Encoding' not in self.headers)

    def do_GET(self):
        if self.path!=self.server.path or not self.valid_origin():
            return self.answer(b'Use the QR on the phone.',status=404)
        return self.answer(self.server.page,'text/html; charset=utf-8')

    def do_POST(self):
        s=self.server
        path=self.path[len(s.path):]
        if not self.path.startswith(s.path) or not self.valid_origin(True):
            return self.answer(b'local only',status=403)
        lens=self.headers.get_all('Content-Length',[])
        if len(lens)!=1 or not re.fullmatch(r'[0-9]{1,6}',lens[0]):
            return self.answer(b'',status=400)
        n=int(lens[0])
        if not ((path=='pulse' and n==1) or (path=='load' and n in SIZES and n>0) or
                (path=='control' and 1<=n<=512) or (path=='result' and 100<=n<=50000)):
            return self.answer(b'',status=400)
        # Consume the entire body before replying. No upload content is persisted.
        body=self.rfile.read(n)
        if len(body)!=n:return self.answer(b'',status=400)
        if path in ('pulse','load'):
            return self.answer(str(n).encode())
        try:
            obj=json.loads(body)
            if not isinstance(obj,dict) or not isinstance(obj.get('client'),str) or \
               not re.fullmatch('[0-9a-f]{16}',obj['client']):
                raise ValueError
            result=s.sweep.control(obj) if path=='control' else s.sweep.result(obj)
            return self.answer(json.dumps(result,ensure_ascii=False,allow_nan=False).encode(),'application/json')
        except (KeyError, TypeError, ValueError, OverflowError, RecursionError):
            return self.answer(b'invalid command or stale round',status=400)
        except OSError:
            print('未确认写入，请检查磁盘或热点连接。',flush=True)
            return self.answer(b'not saved',status=503)


class AutoHub(Hub):
    allow_reuse_address=True
    def __init__(self,sweep,addr,alias='',port=0,path=None):
        self.simulated=sweep.sim
        self.network=ipaddress.ip_network('127.0.0.0/8') if self.simulated else LAN
        if (self.simulated and addr!='127.0.0.1') or ipaddress.ip_address(addr) not in self.network or addr==GW:
            raise ValueError('网络地址错误。')
        self.sweep=sweep
        self.path=path or '/'+secrets.token_urlsafe(18)+'/'
        self.gate=threading.BoundedSemaphore(12)
        self.page=(ROOT/'sweep.html').read_text('utf-8').replace('/*@STATS*/',
                   (ROOT/'stats.js').read_text('utf-8')).replace('/*@LOCAL*/false',
                   'true' if self.simulated else 'false').encode()
        ThreadingHTTPServer.__init__(self,(addr,port),AutoHandler)
        self.authority='%s:%s'%self.server_address
        self.hosts={self.authority}
        self.direct='http://'+self.authority+self.path
        self.url=self.direct
        if alias:
            host='%s:%d'%(alias,self.server_port)
            self.hosts.add(host)
            self.url='http://'+host+self.path


def mac_alias():
    # Bonjour keeps the same Safari origin even if DHCP hands out a different address.
    if sys.platform=='darwin':
        try:
            h=command('/usr/sbin/scutil','--get','LocalHostName').lower()
            if re.fullmatch(r'[a-z0-9][a-z0-9-]{0,62}',h):return h+'.local'
        except (OSError,subprocess.SubprocessError):pass
    return ''


def print_address(s):
    print('\n手机用 Safari 扫码或打开：\n'+s.url,flush=True)
    if s.url!=s.direct:print('若 Bonjour 不可用，备用地址：\n'+s.direct,flush=True)


def run(board,initial,out,qrdir,no_qr):
    sweep=Sweep(board,initial,out)
    alias='' if sweep.sim else mac_alias()
    server=AutoHub(sweep,'127.0.0.1' if sweep.sim else board.addr,alias)
    servers=[]
    def start(h):
        servers.append(h)
        threading.Thread(target=h.serve_forever,kwargs={'poll_interval':.2},daemon=True).start()
        print_address(h)
        if not no_qr and not sweep.sim:
            threading.Thread(target=qr,args=(h.url,qrdir),daemon=True).start()
    start(server)
    print('手机点一次开始。保持 Safari 在前台并开启自动加入热点。测试时不要接车机。')
    print('每轮自动保存；完成或停止后取本次子目录的 可发报告.zip。Ctrl+C 退出，45 分钟后自动结束。',flush=True)
    if not sweep.sim:print('报告根目录：',out,flush=True)
    last_check=0
    revealed=None
    try:
        end=time.monotonic()+2700
        while True:
            try:
                if time.monotonic()>end:sweep.shutdown=True
                if sweep.shutdown and sweep.phase in ENDED:break
                if not sweep.sim and time.monotonic()-last_check>3 and sweep.phase!='measuring':
                    last_check=time.monotonic()
                    try:
                        addr=adapter()
                        if addr!=board.addr:
                            # Keep port and random path. Never listen on 0.0.0.0.
                            new=AutoHub(sweep,addr,alias,server.server_port,server.path)
                            with sweep.lock:board.addr=addr
                            start(new)
                            server.shutdown()
                            server.server_close()
                            servers.remove(server)
                            server=new
                    except (OSError,ValueError,subprocess.SubprocessError):pass
                sweep.tick()
                if not sweep.sim and sweep.phase in ENDED and sweep.folder and sweep.folder!=revealed:
                    revealed=sweep.folder
                    archive=revealed/'可发报告.zip'
                    if archive.is_file():
                        print('本组已打包：',archive,flush=True)
                        try:
                            subprocess.run(['/usr/bin/open','-R',str(archive)],timeout=5,check=True,
                                           stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
                        except (OSError,subprocess.SubprocessError):pass
                time.sleep(.25)
            except KeyboardInterrupt:
                if sweep.shutdown:break
                print('正在停止并尝试恢复原设置。若热点不可达，临时档到期会自动重启。',flush=True)
                sweep.shutdown=True
    finally:
        for h in servers:
            h.shutdown()
            h.server_close()
        if not sweep.sim:board.code=None


def main():
    os.umask(0o077)
    p=argparse.ArgumentParser()
    p.add_argument('--loopback',action='store_true',help='仅本机模拟，退出时删除模拟数据')
    p.add_argument('--no-qr',action='store_true')
    args=p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        if args.loopback:
            board=MockBoard()
            print('本机回环自检，不测试无线网络，模拟报告退出即删除。')
            run(board,board.read(),Path(tmp),tmp,True)
            return
        if sys.platform!='darwin':raise ValueError('自动换档工具当前为 Mac 版。')
        print('CorsairLink 1.0.0 · 一键实测  |  请确认 Mac 和 iPhone 连接自己的开发板。')
        board=Board(adapter())
        initial=check_board(board.read(),False)
        if initial['labId'] or not initial['canUpdate']:raise Refused('请先等待原临时档恢复或确认新版。')
        if initial['five'] and initial['channel'] in (149,153,157,161):
            print('已读取板端 5 GHz · CH %d · 仅自动测试临时换档，不改长期设置。'%initial['channel'])
        else:
            print('未核实热点频段或主信道，开始后仅记录异常，不会下发切档。')
        if initial['version']=='0.5.0':
            if not sys.stdin.isatty():raise ValueError('旧版需双击一键实测，在本机终端授权。')
            code=getpass.getpass('板端 0.5.0：输入原连接卡中的 10 位管理码后回车（输入不显示，不写入文件）：')
            if not re.fullmatch(r'[0-9]{10}',code):raise ValueError('管理码必须是 10 位数字。')
            board.code=code
            del code
        else:
            print('板端 %s · 本次测试无需管理码。'%initial['version'])
        run(board,initial,Path.home()/'CorsairLink-Reports',tmp,args.no_qr)


if __name__=='__main__':
    try:main()
    except (Refused,ValueError) as e:sys.exit('无法启动：'+str(e))
    except (OSError,subprocess.SubprocessError,socket.timeout):sys.exit('请检查本地网络权限、热点连接、固件版本及报告目录空间。')
