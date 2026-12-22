#!/usr/bin/env python3
"""Host-only tests. Nothing here opens a serial or network connection."""
import argparse,json,pathlib,shutil,subprocess,tempfile,os,re
base=pathlib.Path(__file__).resolve().parent
p=argparse.ArgumentParser()
p.add_argument('--image',type=pathlib.Path,help='Optional signed app (not merged) for parsing on the host')
p.add_argument('--out',type=pathlib.Path,help='Optional directory for synthetic JSON examples')
p.add_argument('--no-sanitize',action='store_true')
args=p.parse_args()
with tempfile.TemporaryDirectory() as tmp:
 t=pathlib.Path(tmp)
 for name in ['ap.c','radio_stats.c','radio_stats.h','journal.c','journal.h','model.c','report.c','update.c','settings.c','console.c','model.h','cl.h']:
    shutil.copy2(base.parent/'main'/name,t/name)
 for name in ['core_test.c','mock_idf.h']:shutil.copy2(base/name,t/name)
 for f in list(t.iterdir()):
    for inc in re.findall(r'^\s*#include "([^"]+)"',f.read_text(),re.M):
        if not re.fullmatch('[a-zA-Z0-9_/]+[.]h|[a-z_]+[.]c',inc):raise ValueError(inc)
        a=t/inc
        if not a.exists():a.parent.mkdir(parents=True,exist_ok=True);a.touch()
 flags=['-std=gnu11','-g','-O1','-Wall','-Wextra','-Werror','-Wno-unused-parameter','-Wno-unused-function','-I.']
 if not args.no_sanitize:flags+=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-fno-sanitize-recover=all']
 subprocess.run([os.getenv('CC','cc'),*flags,'core_test.c','-o','core_test'],cwd=t,check=True)
 subprocess.run(['./core_test']+([str(args.image.resolve())] if args.image else []),cwd=t,check=True)
 def unique(pairs):
    assert len(dict(pairs))==len(pairs),'duplicate key'
    return dict(pairs)
 for scenario,tx,cs,ext,cap in [('sprint','applied','accepted',True,80),('limited','limited','accepted',True,72),('rejected','rejected','rejected',True,72),('internal','applied','accepted',False,80)]:
    s=json.loads((t/(scenario+'.json')).read_text(),object_pairs_hook=unique)
    assert s['profile']=='sprint' and s['ac'] and s['protocols']==52 and s['width']==20
    assert s['buffers']==dict(staticRx=30,dynamicRx=80,dynamicTx=48,rxBA=30)
    perf=s['performance']
    assert perf['psram']==ext and perf['bufferBytes']>10000 and perf['requestedQdbm']==80
    assert perf['txState']==tx and perf['dynamicCs']==cs and perf['deferred']==0
    assert s['txStats']['limitQdbm']==cap and s['shared'] and 'RoadTest' not in json.dumps(s)
    assert not re.search(r'(?i)"(password|code|admin|mac|hostname|ssid|ip)"',json.dumps(s))
 print('PASS sprint JSON 4 scenarios: actual driver response independent of request, PSRAM fallback, redaction (mock SDK)')
 pace=json.loads((t/'pace.json').read_text(),object_pairs_hook=unique)
 assert pace['profile']=='pace' and pace['version']=='1.0.0' and pace['ac'] and pace['protocols']==52
 assert pace['buffers']==dict(staticRx=30,dynamicRx=80,dynamicTx=40,rxBA=30)
 assert pace['performance']['liveQdbm']==80 and pace['txStats']['limitQdbm']==72
 assert [v['width'] for v in pace['stations']]==[20,20]
 l=pace['linkDiag']
 assert l['cpuHz']==240000000 and l['idlePermille']==600 and l['dualMinIdlePermille']==0
 assert l['rxValid'] and (l['full'],l['fifo'],l['fcs'],l['windows'],l['gaps'])==(4,2,97,91,4)
 assert len(l['markSamples'])==40 and len(l['samples'])==26 and l['markAt']==88000
 assert l['markSamples'][-1]==[96000,500,2,7,600,0,0,1,2,20]
 assert not re.search(r'(?i)"(password|code|admin|mac|hostname|ssid|ip|aid)"|RoadTest',json.dumps(pace))
 print('PASS 1.0.0 exported dual timeline, missing vs zero, TX/RX, mark retained beyond rolling ring; redacted')
 peak=json.loads((t/'peak.json').read_text(),object_pairs_hook=unique)
 assert peak['ac'] and peak['protocols']==52 and not peak['ht40'] and not peak['legacy']
 saved=peak['history'][0]
 assert saved['ac'] and len(saved['events'])==4 and len(saved['tail'])==2
 assert saved['radioPeak']==peak['radioPeak'] and saved['monitor']==peak['monitor']
 q=saved['radioPeak']
 assert q['at']==1000 and q['ms']==500 and q['mask']==6 and not q['clipped']
 assert q['be']==dict(retry=10,success=12,ack=7,ba=2,collision=5,waitAck=8,waitCts=3,seqMaxRaw=71000,meanUs=90)
 assert q['vi']['retry']==21 and q['vi']['meanUs'] is None
 assert saved['monitor']['lastDualPhy']==[[1,52],[2,20]] and saved['monitor']['lastProtocols']==52
 assert 'RoadTest' not in json.dumps(peak) and '192.168.' not in json.dumps(peak)
 print('PASS shared 080 JSON, live and cold BE/VI peak, null time when unknown, anonymous peer flags')
 live=json.loads((t/'evidence-live.json').read_text(),object_pairs_hook=unique)
 evidence=json.loads((t/'evidence.json').read_text(),object_pairs_hook=unique)
 assert live['boot']==77 and live['capture']==dict(pre=12000,post=8000,auto=8)
 assert not evidence['flash']['current'] and not evidence['clips']
 assert live['history']==evidence['history'] and len(evidence['history'])==2
 latest,old=evidence['history']
 assert latest['boot']==77 and latest['profile']=='realtime' and latest['markers']==4
 assert latest['actualChannel']==149 and latest['width']==20 and latest['secondary']==latest['rawSide']==0
 assert latest['peakRetry']==102 and latest['peakMs']==500
 assert len(latest['events'])==6 and len(latest['tail'])==5
 assert latest['txStats']==dict(at=164000,valid=True,mask=6,retry=956,done=1968,success=1640,
                                noMem=3,timeout=6,bootQdbm=80,limitQdbm=80)
 assert len(latest['clips'])==12 and latest['clips']==live['clips']
 for j,clip in enumerate(latest['clips']):
    i=j if j<4 else j-4
    assert clip['at']==16000+i*20000 and clip['complete']
    assert clip['why']==('mark' if j<4 else ('retry','txerr','heap')[i%3])
    x=clip['tx']
    assert x['peers']==([[1,-41],[2,-55]] if i else [[1,-52],[2,-63]])
    assert x['mask']==6 and not x['partial'] and x['minHeapKiB']==(19 if i%3==2 else 96)
    assert x['peakMs']==500 and x['peakRetry']==(2 if i%3 else 102)
    assert x['pre']==dict(ms=12000,retry=48 if i%3 else 148,done=144,success=120,
                          noMem=1 if i%3==1 else 0,timeout=2 if i%3==1 else 0)
    assert x['post']==dict(ms=8000,retry=32,done=96,success=80,noMem=0,timeout=0)
 assert old['boot']==76 and old['profile']=='turbo' and len(old['tail'])==13
 assert 'width' not in old and 'peakRetry' not in old and 'tx' not in old['clips'][0]
 assert old['clips'][0]['why']=='mark' and old['txStats']['retry']==84 and old['txStats']['limitQdbm']==76
 for sample in (live,evidence):
    blob=json.dumps(sample)
    assert not re.search(r'(?i)"(password|code|admin|mac|hostname|ssid|ip)"',blob) and '192.168.' not in blob
 if args.out:
    args.out.mkdir(exist_ok=True,parents=True)
    (args.out/'evidence.json').write_text(json.dumps(dict(evidence,simulation=True)))
 print('PASS live == restored evidence, exact increments, radio readback, peers, 0.6 snapshot compatibility, privacy')
 wide=json.loads((t/'wide.json').read_text(),object_pairs_hook=unique)
 assert wide['legacy'] and wide['ht40'] and wide['width']==40 and wide['secondary']==161 and wide['channel']==157
 assert not wide['gateway'] and wide['history'][0]['legacy'] and wide['history'][0]['ht40']
 assert len(wide['history'])==1 and not wide['flash']['current'] and 'ssid' not in wide
 cold=json.loads((t/'cold.json').read_text(),object_pairs_hook=unique)
 assert cold['flash']['current']==0 and len(cold['history'])==6
 for i,item in enumerate(cold['history']):
    assert item['boot']==24-i and item['markComplete'] and item['markAt']==3200 and item['reset']=='software'
    assert item['events'][-2:]==[[3000,'leave',2,4],[3200,'mark',0,1]]
    assert len(item['clips'])==2 and item['tail'][-1][2]==20
 assert '192.168.' not in json.dumps(cold) and 'ssid' not in cold
 for name in ['state','shared']:
    blob=(t/(name+'.json')).read_text();doc=json.loads(blob,object_pairs_hook=unique)
    assert not doc['ht40'] and doc['secondary']==0 and doc['width']==20 and doc['legacy']
    assert doc['version']=='1.0.0' and doc['profile']=='realtime'
    tx=doc['txStats']
    assert tx['limitQdbm']==80 and not tx['valid'] and tx['mask']==0
    if name=='shared':
        assert len(tx['samples'])==16 and tx['samples'][-1][0]-tx['samples'][0][0]==30000
        assert len(doc['history'][0]['tail'])==10 and doc['history'][0]['txStats']['limitQdbm']==80
    else:
        assert 'samples' not in tx
    assert doc['schema']==3 and doc['kind']=='corsairlink-ap' and doc['shared']==(name=='shared')
    assert len(doc['events'])==48 and len(doc['points'])==91 and len(doc['stations'])==4
    assert doc['points'][-1][0]-doc['points'][0][0]==180000
    assert doc['capture']==dict(pre=12000,post=8000,auto=0) and not doc['syncs']
    assert len(doc['clips'])==4 and sorted(c['value'] for c in doc['clips'])==list(range(177,181))
    assert all(c['why']=='mark' and c['weak']==-48 and c['peer']==4 for c in doc['clips'])
    assert doc['events'][0][3]==133 and doc['events'][-1][3]==180
    assert all(len(a)==12 for a in doc['points']) and doc['points'][-1][4:]==[1,-45,2,-46,3,-47,4,-48]
    assert not re.search(r'(?i)"(password|code|admin|mac|hostname)"',blob)
    if name=='shared':assert 'ssid' not in doc and '192.168.' not in blob and all('ip' not in a for a in doc['stations'])
    assert doc['flash']['writes'] and len(doc['history'])==1
    assert ('events' in doc['history'][0])==(name=='shared')
    if args.out:
        args.out.mkdir(exist_ok=True,parents=True)
        doc['simulation']=True
        (args.out/(name+'.json')).write_text(json.dumps(doc))
    print('PASS',name,'JSON,',len(blob),'bytes; chronological 91 samples and 48 events')
print('PASS host behavior only; no device emulation or RF claims.')
