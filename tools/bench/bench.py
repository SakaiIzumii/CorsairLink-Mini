#!/usr/bin/env python3
"""An iPhone ↔ Wi-Fi ↔ PC HTTP latency test. No cloud, no folder serving."""
import argparse, datetime as dt, ipaddress, json, math, os, re, secrets
import subprocess, sys, tempfile, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT=Path(__file__).resolve().parent
PRIVATE=[ipaddress.IPv4Network(n) for n in ('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16')]
# Schema 1 did not record bandwidth. Never infer it from an old mode.
C5_WIDTHS={'mixed':20,'ac':20,'legacy':20,'ht40':40}
EXTERNAL_WIDTHS=(0,20,40,80,160)
BASE_KEYS=('kind','schema','method','simulation','id','profile','channel','mode','rate')
SIZES={0,32000}|{m*k for k in (10000,12500,35000) for m in (3,4,8)}
class NoWifi(ValueError):pass

def command(*argv):
    return subprocess.check_output(argv,text=True,stderr=subprocess.DEVNULL,timeout=6).strip()

def windows_wifi():
    # Read local adapter metadata only. Output contains IP/prefix pairs,
    # never profiles, Wi-Fi keys, adapter names or hardware identifiers.
    ps=Path(os.environ.get('SystemRoot',r'C:\Windows'))/'System32/WindowsPowerShell/v1.0/powershell.exe'
    script="""$ErrorActionPreference='Stop'
    Get-NetAdapter -Physical | Where-Object {
        $_.Status -eq 'Up' -and ($_.ifType -eq 71 -or $_.InterfaceType -eq 71 -or
         $_.NdisPhysicalMedium -in @(1,9,'Native802_11','WirelessLan','Native 802.11','802.11'))
    } | ForEach-Object {
        Get-NetIPAddress -AddressFamily IPv4 -InterfaceIndex $_.ifIndex -ErrorAction SilentlyContinue |
        Where-Object { $_.AddressState -eq 'Preferred' } |
        ForEach-Object { '{0}/{1}' -f $_.IPAddress,$_.PrefixLength }
    }"""
    rows=subprocess.check_output([str(ps),'-NoLogo','-NoProfile','-NonInteractive','-Command',script],
                                 timeout=20,stderr=subprocess.DEVNULL).decode('ascii',errors='ignore')
    options={}
    for row in rows.splitlines():
        try:
            a=ipaddress.IPv4Interface(row.strip())
        except ValueError:
            continue
        if (any(a.network.subnet_of(n) for n in PRIVATE) and a.network.num_addresses>=4 and
                a.ip not in (a.network.network_address,a.network.broadcast_address)):
            options[str(a.ip)]=a.network
    if len(options)==1:
        return next(iter(options.items()))
    if not options:
        raise NoWifi('未找到使用私有 IPv4 的无线网卡。请让 Windows 连上待测热点，等几秒后再试。')
    raise NoWifi('检测到多个无线地址。请暂时断开其他无线网卡，只保留待测连接。')

def qr_png(url):
    # Offline QR using the bundled pure-Python encoder. No online generator.
    import qrcode, zlib, struct
    enc=qrcode.QRCode(box_size=1,border=4)
    enc.add_data(url)
    enc.make(fit=True)
    mat=enc.get_matrix()
    side=len(mat)*9
    def chunk(k,b):
        return struct.pack('>I',len(b))+k+b+struct.pack('>I',zlib.crc32(k+b))
    raw=b''.join((b'\0'+b''.join((b'\0' if x else b'\xff')*9 for x in row))*9 for row in mat)
    return (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',side,side,8,0,0,0,0))+
            chunk(b'IDAT',zlib.compress(raw))+chunk(b'IEND',b''))

def wifi():
    if sys.platform=="win32":return windows_wifi()
    listing=command('/usr/sbin/networksetup','-listallhardwareports')
    for match in re.finditer(r'(?im)^[^\n]*(?:Wi[-‐‑– ]?Fi|AirPort|无线局域网)[^\n]*\n[^\n]*?[:：]\s*(en\d+)\s*$',listing):
        iface=match[1]
        try:
            ip=ipaddress.IPv4Address(command('/usr/sbin/ipconfig','getifaddr',iface))
            lines=command('/sbin/ifconfig',iface)
            m=re.search(r'\binet\s+'+re.escape(str(ip))+r'\s+netmask\s+(0x[0-9a-fA-F]+|\d+\.\d+\.\d+\.\d+)',lines)
            if not m:continue
            mask=ipaddress.IPv4Address(int(m[1],16) if m[1].startswith('0x') else m[1])
            net=ipaddress.IPv4Network((str(ip),str(mask)),strict=False)
            if (any(net.subnet_of(n) for n in PRIVATE) and net.num_addresses>=4 and
                    ip not in (net.network_address,net.broadcast_address)):return str(ip),net
        except (ValueError,subprocess.SubprocessError):continue
    raise NoWifi('未找到具有私有 IPv4 地址的 Mac Wi-Fi。请先接入测试热点，关闭有线连接后再试。')

def safe_data(r,simulated):
    # Positive allow-list: only timestamps/durations, known labels and numeric arrays.
    # Saving a file never allows the browser to specify a path or arbitrary text.
    if not isinstance(r,dict):raise ValueError
    d={k:r[k] for k in BASE_KEYS}
    if (d['kind']!='corsairlink-lan' or type(d['schema']) is not int or d['schema'] not in (1,2) or
        d['method'] not in ('http-pulse-1','http-pair-1','http-pair-2','http-steady-1') or d['simulation'] is not simulated or
        not isinstance(d['id'],str) or not re.fullmatch('[0-9a-f]{16}',d['id']) or
        d['profile'] not in ('balanced','stock','burst','turbo','realtime','sprint','pace','ax3000','other') or
        type(d['channel']) is not int or d['channel'] not in (0,36,40,44,48,149,153,157,161,165) or
        d['mode'] not in ('mixed','ac','legacy','ht40','external') or
        (d['mode']=='external') != (d['profile'] in ('ax3000','other')) or
        (d['mode']!='external' and d['channel'] not in (149,153,157,161)) or
        type(d['rate']) is not int or d['rate'] not in (3,4,8)):raise ValueError
    if d['schema']==1:
        if 'width' in r or d['mode'] in ('ht40','ac'):raise ValueError
    else:
        width=r.get('width')
        if type(width) is not int:raise ValueError
        if d['mode']=='external':
            if width not in EXTERNAL_WIDTHS or (d['channel']==165 and width>20):raise ValueError
        elif width!=C5_WIDTHS[d['mode']]:raise ValueError
        d['width']=width
    def num(x):
        return type(x) in (float,int) and 0<=x<=120000 and math.isfinite(x)
    def rows(a,expected):
        if not isinstance(a,list) or len(a)!=expected:raise ValueError
        for row in a:
            if not isinstance(row,list) or len(row)!=2 or not num(row[0]):raise ValueError
            if not num(row[1]) and not (type(row[1]) is int and row[1] in (-1,-2,-3,-4)):raise ValueError
        return a
    for k,ms in [('idle',6000),('load',20000)]:
        a=r[k]
        if not num(a['elapsed']) or a['elapsed']<ms:raise ValueError
        d[k]={'elapsed':a['elapsed'],'probes':rows(a['probes'],ms//50)}
    d['load']['uploads']=rows(r['load']['uploads'],200)
    return d

class Hub(ThreadingHTTPServer):
    daemon_threads=True
    request_queue_size=12
    def __init__(self,addr,network,out,*,simulated=False):
        if simulated:
            if addr!='127.0.0.1':raise ValueError('loopback only')
        elif not any(network.subnet_of(n) for n in PRIVATE) or ipaddress.IPv4Address(addr) not in network:
            raise NoWifi('测试服务只能绑定可信私有 Wi-Fi。')
        self.network=network
        self.out=Path(out)
        self.simulated=simulated
        self.saved=set()
        self.lock=threading.Lock()
        self.gate=threading.BoundedSemaphore(12)
        self.path='/'+secrets.token_urlsafe(12)+'/'
        self.page=(ROOT/'ui.html').read_text(encoding='utf-8').replace('/*@STATS*/',(ROOT/'stats.js').read_text(encoding='utf-8')).replace(
            '/*@LOCAL*/false','true' if simulated else 'false').encode()
        super().__init__((addr,0),Handler)
        self.authority='%s:%s'%self.server_address
        self.origin='http://'+self.authority
    def verify_request(self,request,source):
        return ipaddress.IPv4Address(source[0]) in self.network
    def process_request(self,request,addr):
        if not self.gate.acquire(blocking=False):
            self.shutdown_request(request);return
        try:super().process_request(request,addr)
        except BaseException:
            self.gate.release();raise
    def process_request_thread(self,request,addr):
        try:super().process_request_thread(request,addr)
        finally:self.gate.release()
    def handle_error(self,*args):
        # Browser aborts are normal on visibility changes; no peer addresses in logs.
        exc=sys.exception() if sys.version_info>=(3,11) else sys.exc_info()[1]
        if not isinstance(exc,(ConnectionError,TimeoutError)):print('请求未完成：',type(exc).__name__)
    def save(self,body):
        d=safe_data(json.loads(body),self.simulated)
        with self.lock:
            if len(self.saved)>=24 or d['id'] in self.saved:raise ValueError
            self.out.mkdir(parents=True,exist_ok=True,mode=0o700)
            when=dt.datetime.now().strftime('%Y%m%d-%H%M%S')
            tag='LOOPBACK-' if self.simulated else ''
            width=str(d['width'])+'MHz' if d.get('width') else 'unknown'
            name='-'.join(['CL',tag+when,d['profile'],d['mode'],width,'CH'+str(d['channel']),
                           d['method'].split('-')[1],str(d['rate'])+'Mbps',secrets.token_hex(6)])+'.json'
            target=self.out/name
            # Only publish a complete report. A failed write can safely be retried.
            buf=json.dumps(d,separators=(',',':'),allow_nan=False).encode()
            temp=None
            try:
                with tempfile.NamedTemporaryFile(dir=self.out,delete=False) as f:
                    temp=Path(f.name)
                    f.write(buf)
                    f.flush()
                    os.fsync(f.fileno())
                if temp.read_bytes()!=buf or target.exists():raise OSError('report not saved')
                temp.replace(target)
            finally:
                if temp is not None:temp.unlink(missing_ok=True)
            self.saved.add(d['id'])
            print('已保存数字报告：',target,flush=True)
            return name.encode()

class Handler(BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    disable_nagle_algorithm=True
    def log_message(self,*args):pass
    def setup(self):
        super().setup()
        self.connection.settimeout(8)
    def answer(self,data,kind='text/plain; charset=utf-8',status=200):
        self.send_response(status)
        self.send_header('Content-Length',str(len(data)))
        self.send_header('Content-Type',kind)
        self.send_header('Cache-Control','no-store')
        self.send_header('X-Content-Type-Options','nosniff')
        self.send_header('Referrer-Policy','no-referrer')
        if kind.startswith('text/html'):
            self.send_header('Content-Security-Policy',"default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'")
        if status!=200:self.close_connection=True;self.send_header('Connection','close')
        self.end_headers()
        self.wfile.write(data)
    def local_client(self):
        # A Mac opening its own LAN address is not a phone-to-Mac benchmark.
        return not self.server.simulated and self.client_address[0]==self.server.server_address[0]
    def do_GET(self):
        if self.path!=self.server.path or self.headers.get('Host')!=self.server.authority:
            return self.answer(b'Not found',status=404)
        if self.local_client():
            return self.answer('这台电脑是接收端，请用同一热点下的 iPhone 打开链接。要做本机自检，请使用 --loopback。'.encode())
        self.answer(self.server.page,'text/html; charset=utf-8')
    def do_POST(self):
        s=self.server
        if (self.local_client() or self.headers.get('Host')!=s.authority or self.headers.get('Origin')!=s.origin or
            self.headers.get('X-CL-Lab')!='pulse' or 'Transfer-Encoding' in self.headers):
            return self.answer(b'local only',status=403)
        if self.path not in [s.path+'pulse',s.path+'load',s.path+'tap',s.path+'save']:return self.answer(b'',status=404)
        length=self.headers.get_all('Content-Length',[])
        if len(length)!=1 or not re.fullmatch('[0-9]{1,6}',length[0]):return self.answer(b'',status=400)
        n=int(length[0]);op=self.path[len(s.path):]
        if (op in ('pulse','tap') and n!=1) or (op=='load' and (not n or n not in SIZES)) or (op=='save' and not 100<=n<=50000):
            return self.answer(b'',status=413)
        if op=='save':
            try:stored=s.save(self.rfile.read(n))
            except (KeyError,ValueError,TypeError,OverflowError,RecursionError):return self.answer(b'not saved',status=400)
            except OSError:return self.answer(b'not saved',status=500)
            return self.answer(stored)
        left=n
        while left>0:
            buf=self.rfile.read(min(65536,left))
            if not buf:return self.answer(b'',status=400)
            left-=len(buf)
        return self.answer(b'T'*64 if op=='tap' else str(n).encode())

def qr(url,d):
    try:
        dst=Path(d)/'CorsairLink-LAN.png'
        if sys.platform=='win32':
            dst.write_bytes(qr_png(url))
            os.startfile(str(dst))
            return
        subprocess.run(['/usr/bin/swift',str(ROOT/'qr.swift'),str(dst)],input=url.encode(),
                       check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=40)
        subprocess.run(['/usr/bin/open',str(dst)],check=True,timeout=6)
    except (ImportError,ValueError,OSError,subprocess.SubprocessError):
        print('无法生成本地二维码，请在手机 Safari 手工输入上方完整地址。')

def main():
    os.umask(0o077)
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--loopback',action='store_true',help='仅本机回环验证，不测 Wi-Fi')
    p.add_argument('--no-qr',action='store_true',help='不显示二维码')
    args=p.parse_args()
    if args.loopback:
        addr,network='127.0.0.1',ipaddress.ip_network('127.0.0.0/8')
    else:addr,network=wifi()
    with tempfile.TemporaryDirectory() as d:
        out=d if args.loopback else Path.home()/'CorsairLink-Reports'
        with Hub(addr,network,out,simulated=args.loopback) as server:
            url=server.origin+server.path
            print('仅本机回环验证，不测 Wi-Fi。' if args.loopback else
                  '请将 iPhone 和电脑接入同一可信 5 GHz Wi-Fi。电脑关闭有线网络，先断开车机。')
            print('手机 Safari 打开完整地址：\n\n  '+url+'\n',flush=True)
            if not args.loopback:print('保存文件夹：',out)
            print('仅接收合成数据。报告需点击保存，测试结束按 Control+C 退出；20 分钟自动关闭。')
            if not args.loopback and not args.no_qr:
                threading.Thread(target=qr,args=(url,d),daemon=True).start()
            server.timeout=1
            end=time.monotonic()+1200
            try:
                while time.monotonic()<end:server.handle_request()
            except KeyboardInterrupt:pass
if __name__=='__main__':
    try:main()
    except (ValueError,OSError,subprocess.SubprocessError) as e:sys.exit('无法启动：'+str(e))
