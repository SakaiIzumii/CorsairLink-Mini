#!/usr/bin/env python3
"""Host tests for the local bench tool. Only in-memory fixtures and loopback sockets."""
import copy
import http.client
import ipaddress
import json
from pathlib import Path
import sys
import tempfile
import threading
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools/bench'))
import bench


def connection(ip,mask,heading='Wi-Fi'):
    answers = [
        f'Hardware Port: USB LAN\nDevice: en4\n\nHardware Port: {heading}\nDevice: en7\n',
        ip, f'en7: flags\n\tinet {ip} netmask {mask} broadcast 192.168.50.255\n'
    ]
    with patch.object(bench,'command',side_effect=answers) as mock:
        result=bench.wifi()
        assert mock.call_args_list[-1][0][1]=='en7'
        return result


assert str(connection('192.168.50.7','0xffffff00')[1])=='192.168.50.0/24'
assert str(connection('192.168.50.7','0xffffff00','Wi‑Fi')[1])=='192.168.50.0/24'
assert str(connection('172.16.9.1','255.255.0.0','AirPort')[1])=='172.16.0.0/16'
assert str(connection('10.11.12.13','0xfffffc00','无线局域网')[1])=='10.11.12.0/22'
for address,mask in [('127.0.0.1','0xff000000'),('169.254.1.5','0xffff0000'),('192.0.2.1','0xffffff00'),
                     ('192.168.50.0','0xffffff00'),('192.168.50.3','0xff000000'),('10.0.1.1','0xffffffff')]:
    try: connection(address,mask)
    except bench.NoWifi:pass
    else:raise AssertionError
client=SimpleNamespace(server=SimpleNamespace(simulated=False,server_address=('192.168.50.3',1)),
                       client_address=('192.168.50.3',7))
assert bench.Handler.local_client(client)
client.client_address=('192.168.50.2',7)
assert not bench.Handler.local_client(client)
for description,expected in [('192.168.50.7/24','192.168.50.7'),('10.1.2.3/24','10.1.2.3'),
                              ('169.254.1.2/16',None),('192.168.50.7/24\n172.21.1.3/16',None),
                              ('127.0.0.1/8',None),('192.168.50.0/24',None),('::1/128',None)]:
    with patch.object(bench.subprocess,'check_output',return_value=description.encode()):
        try: assert bench.windows_wifi()[0]==expected
        except bench.NoWifi: assert expected is None
print('PASS Wi-Fi interface selection, masks, local-only and receiver self-test rules')
doc=dict(kind='corsairlink-lan',schema=1,method='http-pulse-1',simulation=True,
         id='fedcba9876543210',profile='balanced',channel=149,mode='mixed',rate=4,
         idle=dict(elapsed=6000,probes=[[1,8]]*120),
         load=dict(elapsed=20110,probes=[[2.1,11.5]]*399+[[2,-3]],uploads=[[1,28]]*200))
assert bench.safe_data(doc,True)==doc
for k,v in [('simulation',False),('schema',True),('profile','?'),('mode','n'),('rate',4.1),
            ('channel',36),('profile','ax3000'),('id','invalid')]:
    try:bench.safe_data({**doc,k:v},True)
    except ValueError:pass
    else:raise AssertionError(k)
for value in [None,True,float('nan'),float('inf'),-5,120001,'12']:
    item=copy.deepcopy(doc)
    item['load']['probes'][0]=[1,value]
    try:bench.safe_data(item,True)
    except ValueError:pass
    else:raise AssertionError(value)
assert bench.safe_data({**doc,'extra':'not-saved','summary':{}},True)==doc
def mode_ok(**params):
    item={**doc,'schema':2,**params}
    try:
        return bench.safe_data(item,True)==item
    except ValueError:
        return False
for mode,width in [('mixed',20),('ac',20),('legacy',20),('ht40',40)]:
    assert mode_ok(mode=mode,width=width)
    assert mode_ok(profile="pace",mode=mode,width=width)
    assert mode_ok(profile="sprint",mode=mode,width=width)
    for wrong in [None,False,'40',20 if width==40 else 40,0,80]:
        assert not mode_ok(mode=mode,width=wrong)
for width in [0,20,40,80,160]:
    assert mode_ok(profile='ax3000',mode='external',width=width)
assert not mode_ok(channel=165,profile='ax3000',mode='external',width=80)
assert not mode_ok(profile='ax3000',mode='external',width=123)
assert not mode_ok(mode='mixed')
assert not mode_ok(schema=1,width=40)
assert not mode_ok(schema=1,mode='ht40')
assert not mode_ok(schema=1,mode='ac')
print('PASS v2 widths + modes, C5, external channels, old reports without width')
print('PASS bench schema, non-finite numbers, unknown fields, endpoint labels')
network=ipaddress.IPv4Network('127.0.0.0/8')
with tempfile.TemporaryDirectory() as d,bench.Hub('127.0.0.1',network,d,simulated=True) as srv:
    thread=threading.Thread(target=srv.serve_forever,daemon=True);thread.start()
    try:
        def post(op,body):
            c=http.client.HTTPConnection(*srv.server_address,timeout=3)
            try:
                c.request('POST',srv.path+op,body,{'X-CL-Lab':'pulse','Origin':srv.origin})
                resp=c.getresponse()
                return resp.status,resp.read()
            finally:c.close()
        assert post('pulse',b'\0')==(200,b'1')
        assert post('tap',b'1')==(200,b'T'*64)
        assert post('tap',b'11')[0]==413
        for mode in ['http-pair-1','http-steady-1']:
            assert bench.safe_data(dict(doc,method=mode),True)['method']==mode
        for n in bench.SIZES-{0}:
            assert post('load',bytes(n))==(200,str(n).encode())
        data=json.dumps({**doc,'extra':'for removal'}).encode()
        status,name=post('save',data)
        assert status==200 and json.loads((Path(d)/name.decode()).read_text())==doc
        assert post('save',data)[0]==400
        assert len(list(Path(d).glob('*.json')))==1
        v2=dict(doc,schema=2,width=40,mode='ht40',id='feedbeef98765432')
        with patch.object(bench.os,'fsync',side_effect=OSError('no space')):
            assert post('save',json.dumps(v2).encode())[0]==500
            assert len(list(Path(d).iterdir()))==1
        status,name=post('save',json.dumps(v2).encode())
        assert status==200 and b'ht40-40MHz' in name
        assert json.loads((Path(d)/name.decode()).read_text())==v2
        assert len(list(Path(d).iterdir()))==2
    finally:
        srv.shutdown()
        thread.join(timeout=3)
print('PASS loopback: preflight, all 3/4/8 Mbps block sizes, explicit save and duplicate prevention')
