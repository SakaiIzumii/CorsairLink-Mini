"""Synthetic AP and deterministic time only, no hardware access."""
import sys,tempfile,json,zipfile,threading,http.client
from pathlib import Path
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'/'bench'))
from sweep import MockBoard,AutoHub,Board
from sweep_core import Sweep,Refused,check_board,radio_matches

class Clock:
    def __init__(self):self.now=5000
    def __call__(self):return self.now
    def add(self,x):self.now+=x

class AP(MockBoard):
    def __init__(self,f,version='0.5.1'):
        self.changed=[];self.lost=False;self.wide=True;self.pause=0
        super().__init__(f,version=version);self.changed.clear()
    def read(self):
        if self.pause:
            self.pause-=1
            raise OSError
        a=super().read()
        if not self.wide and a['ht40']:a['width']=20
        return a
    def change(self,a,mode,profile,step):
        self.changed.append((profile,mode))
        super().change(a,mode,profile,step)
        if self.lost:
            self.lost=False
            self.pause=2
            raise OSError('lost acknowledgement')

CLIENT='0102030405060708'
def begin(root,plan='quick'):
    t=Clock();ap=AP(t);s=Sweep(ap,ap.read(),root,t)
    s.control(dict(client=CLIENT,op='start',plan=plan))
    return s,t,ap

def result(job):
    return dict(client=CLIENT,data=dict(**job,schema=2,kind='corsairlink-lan',simulation=True,
        idle=dict(probes=[[0,10]]*120,elapsed=6000),
        load=dict(probes=[[1,14]]*400,uploads=[[1,25]]*200,elapsed=20000)))

def drive(s,t,ap):
    for n in range(550):
        t.add(2)
        s.tick()
        v=s.control(dict(client=CLIENT,op='status'))
        if v['phase'] in ('done','error','stopped'):return v
        if v['job']:
            t.add(27)
            payload=result(v['job'])
            payload['data']['simulation']=s.sim
            r=s.result(payload)
            assert r==s.result(payload)
    raise AssertionError('stuck')

def report(s):
    with zipfile.ZipFile(s.folder/'可发报告.zip') as z:
        assert z.testzip()==None
        assert len(z.namelist())==len(s.records)+2
        return json.loads(z.read('汇总.json'))

def cases(root):
    for plan,n,changes in [('quick',9,4),('full',27,10),('diagnose',6,4),('current',3,0)]:
        s,t,ap=begin(root,plan)
        ap.lost=True
        v=drive(s,t,ap)
        assert v['phase']=='done' and v['completed']==v['verified']==n and v['restored'],v
        assert len(ap.changed)==changes
        assert len(set(ap.changed))==changes
        assert not ap.read()['labId']
        doc=report(s)
        assert doc['info']['restored'] and doc['recorded']==n
        print('PASS',plan,n,'rounds including automatic reports, lost ACK, restore')
    s,t,ap=begin(root)
    ap.wide=False
    v=drive(s,t,ap)
    assert v['phase']=='error' and v['restored'] and v['verified']==v['completed']==6 and '未测' in v['message']
    assert not any(r['data']['mode']=='ht40' for r in s.records)
    s,t,ap=begin(root)
    ap.state['stations']=[{'id':1}]
    v=drive(s,t,ap)
    assert v['phase']=='error' and not ap.changed
    s,t,ap=begin(root)
    assert s.control(dict(client='a'*16,op='status'))['phase']=='busy'
    s.tick();assert ap.read()['labId']
    s.control(dict(client=CLIENT,op='stop'))
    v=drive(s,t,ap)
    assert v['restored'] and not v['completed'] and v['phase']=='stopped'
    s,t,ap=begin(root)
    s.tick();t.add(107)
    s.tick();v=drive(s,t,ap)
    assert v['phase']=='stopped' and v['restored']
    s,t,ap=begin(root)
    s.tick();t.add(3)
    ap.state['boot']+=1;ap.state['labId']='b'*16
    v=drive(s,t,ap)
    assert not v['restored'] and v['phase']=='error' and len(ap.changed)==1
    s,t,ap=begin(root)
    s.tick();t.add(4);s.tick();t.add(2);s.tick()
    j=s.control(dict(client=CLIENT,op='status'))['job']
    assert j
    s.control(dict(op='retry',client=CLIENT,id=j['id']))
    assert not s.job
    for i in range(3):
        t.add(2);s.tick()
        new=s.control(dict(op='status',client=CLIENT))['job']
    assert new and j!=new
    t.add(27)
    for bad in [j,dict(new,profile='burst')]:
        try:s.result(result(bad))
        except ValueError:pass
        else:raise AssertionError
    ap.state['drops']+=1
    v=s.result(result(new))
    assert v['verified']==0 and v['completed']==1
    assert not report(s)['rounds'][0]['verified']
    assert drive(s,t,ap)['verified']==8
    print('PASS width mismatch, radio/sender loss, stop, unexpected AP, incomplete round, retry, stale result, disconnection')
    s,t,ap=begin(root)
    a=ap.read()
    for bad in (dict(a,shared=False),dict(a,simulation=False),dict(a,update=99),dict(a,trial=120),dict(a,safe=True)):
        try:check_board(bad,True)
        except Refused:pass
        else:raise AssertionError
    assert not radio_matches(dict(a,protocols=20),'balanced','mixed',149)
    assert not radio_matches(dict(a,buffers={}),'balanced','mixed',149)
    assert not radio_matches(dict(a,secondary=153),'balanced','mixed',149)
    assert not radio_matches(dict(a,channel=161),'balanced','mixed',149)
    # Local loopback only. Original manual /save cannot write into a sweep.
    with AutoHub(s,'127.0.0.1') as hub:
        thr=threading.Thread(target=hub.serve_forever,daemon=True);thr.start()
        try:
            def call(path,origin=None):
                c=http.client.HTTPConnection(*hub.server_address,timeout=3)
                c.request('POST',hub.path+path,json.dumps(dict(op='status',client=CLIENT)),
                          {'Origin':origin or 'http://'+hub.authority,'X-CL-Lab':'pulse'})
                r=c.getresponse();r.read();c.close()
                return r.status
            assert call('control')==200 and call('control','http://localhost')==403
            assert call('save')==400 and call('result')==400
        finally:
            hub.shutdown();thr.join(2)
    print('PASS AP feature validation, HTTP client scope and automatic-only endpoints')

def revision_tests(root):
    # No real device; the transport and adapter are both replaced before any call.
    x=MockBoard(version='0.5.1').read()
    old=dict(x,version='0.5.0')
    del old['rawSide'],old['radioReason']
    assert check_board(old,True) and radio_matches(old,'balanced','mixed',149)
    assert not radio_matches(dict(old,protocols=20),'balanced','mixed',149)
    assert radio_matches(dict(x,protocols=52),'balanced','mixed',149)
    assert radio_matches(dict(x,protocols=84),'balanced','mixed',149)
    for fields in (dict(protocols=20),dict(protocols=96),dict(rawSide=1),dict(rawSide=255),
                   dict(width=40),dict(channel=157),dict(legacy=True),dict(five=False),
                   dict(radioReason='unavailable'),dict(radioReason='protocol'),dict(radioReason='unknown')):
        assert not radio_matches(dict(x,**fields),'balanced','mixed',149)
    wide=dict(x,legacy=True,ht40=True,width=40,protocols=20)
    assert radio_matches(wide,'balanced','ht40',149)  # No evidence of a side is not a wrong side.
    assert radio_matches(dict(wide,rawSide=1,secondary=153),'balanced','ht40',149)
    assert radio_matches(dict(wide,channel=153,rawSide=2,secondary=149),'balanced','ht40',153)
    for v in (dict(rawSide=2,secondary=153),dict(rawSide=0,secondary=153),dict(rawSide=1,secondary=0)):
        assert not radio_matches(dict(wide,**v),'balanced','ht40',149)
    board=Board('mock')
    with patch('sweep.adapter',return_value='mock'),patch.object(board,'exchange',return_value={'restart':True}) as send:
        for mode in ('mixed','restore'):
            board.code=None
            try:board.change(old,mode,'balanced',CLIENT)
            except Refused:pass
            else:raise AssertionError('old board must have approval')
            send.assert_not_called()
            board.code='legacy-only'
            board.change(old,mode,'balanced',CLIENT)
            assert send.call_args[0][1]['X-CL-Code']==board.code
            for fw in ('0.5.1','0.6.0','0.7.0','0.8.0','0.9.0','1.0.0'):
                current=MockBoard(version=fw).read()
                board.change(current,mode,'balanced',CLIENT)
                path,h=send.call_args[0]
                assert path=='/lab' and 'X-CL-Code' not in h and h['X-CL-Boot']==str(current['boot'])
            send.reset_mock()
    import sweep
    for firmware,needs_code in ((x,False),(old,True),(MockBoard(version='0.6.0').read(),False),(MockBoard().read(),False)):
        with patch.object(sweep,'adapter',return_value='mock'), \
             patch.object(sweep.sys,'argv',['sweep.py','--no-qr']), \
             patch.object(sweep.sys,'platform','darwin'), \
             patch.object(sweep.sys,'stdin') as stdin, \
             patch.object(sweep.Board,'read',return_value=dict(firmware,simulation=False)), \
             patch.object(sweep.getpass,'getpass',return_value='0'*10) as ask, \
             patch.object(sweep,'run') as start:
            stdin.isatty.return_value=needs_code
            sweep.main()
            start.assert_called_once()
            assert ask.call_count==int(needs_code)
            assert bool(start.call_args.args[0].code)==needs_code
    print('PASS 0.5.0 legacy-only code and 0.5.1 / 0.6.0 / 0.7.0 / 0.8.0 / 0.9.0 / 1.0.0 boot-bound headers, strict mixed and raw secondary')

    # Capture a 0/3 existing-mode failure. Never turn a label into a result.
    for fw in ('0.5.0','0.5.1'):
        t=Clock();ap=AP(t)
        ap.state.update(version=fw,protocols=20,ssid='PRIVATE',history=[{'value':'PRIVATE'}],
                        stations=[{'id':1,'ip':'PRIVATE'},{'id':2}])
        if fw=='0.5.0':
            del ap.state['radioReason'],ap.state['rawSide']
        else:
            ap.state.update(radioReason='protocol')
        s=Sweep(ap,ap.read(),root,t)
        s.control(dict(client=CLIENT,op='start',plan='current'))
        v=drive(s,t,ap)
        assert v['phase']=='error' and v['restored'] and v['completed']==0
        doc=report(s);entry=doc['info']['failures'][0]
        assert (entry['index'],entry['count'],entry['stage'])==(1,3,'skip')
        assert entry['snapshot']['protocols']==20 and entry['snapshot']['width']==20
        assert entry['snapshot']['buffers']['rxBA']==12
        assert '混合协议' in entry['reason']
        assert not doc['groups'] and not doc['rounds']
        md=(s.folder/'汇总.md').read_text('utf-8')
        assert '0x14' in md and '混合协议' in md and '16/40/40/12' in md
        for text in [md,json.dumps(doc)]:
            assert all(word not in text for word in ('PRIVATE','labId','"boot"','"stations"','"history"'))
    print('PASS zero-round skips keep masked runtime evidence; no IDs, network strings or history')

    # A skipped group cannot prevent the next mode from running.
    s,t,ap=begin(root)
    s.tick()
    ap.state.update(rawSide=255,radioReason='side')
    v=drive(s,t,ap)
    assert v['phase']=='error' and v['verified']==v['completed']==6 and v['restored']
    failure=report(s)['info']['failures'][0]
    assert failure['snapshot']['rawSide']==255 and failure['snapshot']['radioReason']=='side'
    assert all(r['data']['mode']!='mixed' for r in s.records)

    # All groups fail independently at readback: keep even the last skipped one.
    s,t,ap=begin(root)
    read=ap.read
    def broken():
        a=read()
        if a['labId']:
            if not a['legacy']:a.update(protocols=20,radioReason='protocol')
            elif a['ht40']:a.update(width=20,radioReason='width')
            else:a.update(channel=0,five=False,radioReason='unavailable')
        return a
    with patch.object(ap,'read',side_effect=broken):
        v=drive(s,t,ap)
    failures=report(s)['info']['failures']
    assert v['phase']=='error' and v['completed']==0 and v['restored']
    assert [f['snapshot']['radioReason'] for f in failures]==['protocol','unavailable','width']
    assert [f['index'] for f in failures]==[1,4,7] and all(f['count']==3 for f in failures)
    assert failures[1]['snapshot']['channel']==0

    # Changed driver state at the end of a round, while labels remain the same.
    s,t,ap=begin(root,'current')
    s.tick();t.add(3);s.tick()
    j=s.control(dict(op='status',client=CLIENT))['job']
    t.add(27)
    ap.state.update(radioReason='side',rawSide=2)
    s.result(result(j))
    doc=report(s)
    assert doc['recorded']==1 and doc['verified']==0 and not doc['groups']
    assert doc['info']['failures'][0]['stage']=='after' and '副信道' in doc['rounds'][0]['note']
    print('PASS partial/all skipped groups and end-of-round radio drift never count')

    # Capture the original/final differences after a seemingly successful lab exit.
    s,t,ap=begin(root)
    s.tick();s.control(dict(client=CLIENT,op='stop'))
    t.add(3);s.tick()
    assert not ap.read()['labId']
    ap.state.update(protocols=52)
    v=drive(s,t,ap)
    assert v['phase']=='error' and v['restored'] is False and t()-s.since<=74
    info=report(s)['info']
    assert info['initial']['protocols']==116 and info['final']['protocols']==52
    assert '协议掩码' in info['failures'][-1]['reason']
    # Do not give up on a single unconfirmed transmission.
    s,t,ap=begin(root)
    s.tick();s.control(dict(client=CLIENT,op='stop'))
    change=ap.change
    calls=[]
    def lost(a,mode,profile,step):
        calls.append(mode)
        if len(calls)==1:raise OSError()
        change(a,mode,profile,step)
    with patch.object(ap,'change',side_effect=lost):
        v=drive(s,t,ap)
    assert calls==['restore','restore'] and v['restored'] and v['phase']=='stopped'
    print('PASS actual baseline differences fail closed, bounded restore retry and reboot stabilization')


def daily_profile_tests(root,version,profile,title,dynamic_tx):
    from sweep_core import base_issue
    for plan,n,changes in [('current',3,0),('full',27,10)]:
        t=Clock();ap=AP(t,version=version)
        ap.state.update(txStats={'extra':'PRIVATE'},txMax=80)
        a=check_board(ap.read(),True)
        assert radio_matches(a,profile,'legacy',149)
        assert not radio_matches(dict(a,buffers={**a['buffers'],'dynamicTx':dynamic_tx+1}),profile,'legacy',149)
        if version=='0.7.0':
            old=MockBoard(version='0.6.0').read()
            assert radio_matches(check_board(dict(old,version=version),True),'turbo','legacy',149)
            try:check_board(dict(a,version='0.6.0'),True)
            except Refused:pass
            else:raise AssertionError('0.6.0 cannot have realtime profile')
        assert not radio_matches(dict(a,buffers={**a['buffers'],'rxBA':22}),profile,'legacy',149)
        assert not radio_matches(dict(a,radioReason='side'),profile,'legacy',149)
        assert base_issue(dict(a,rawSide=1),a)
        for fw in ('0.5.0','0.5.1','0.6.1'):
            try:check_board(dict(a,version=fw),True)
            except Refused:pass
            else:raise AssertionError('unsupported profile or firmware')
        s=Sweep(ap,a,root,t)
        s.control(dict(client=CLIENT,op='start',plan=plan))
        v=drive(s,t,ap)
        assert v['phase']=='done' and v['verified']==v['completed']==n and v['restored'],v
        assert len(ap.changed)==changes and not base_issue(ap.read(),a)
        doc=report(s)
        for side in ('initial','final'):
            state=doc['info'][side]
            assert state['version']==version and state['profile']==profile
            assert state['legacy'] and not state['ht40'] and state['width']==20
            assert state['buffers']==dict(staticRx=25,dynamicRx=64,dynamicTx=dynamic_tx,rxBA=25)
        profiles={r['profile'] for r in doc['rounds']}
        assert profiles==({profile} if plan=='current' else {'stock','balanced','burst'})
        assert 'PRIVATE' not in json.dumps(doc)
        assert title in (s.folder/'汇总.md').read_text('utf-8')
    print('PASS',version,profile,'current and classic full matrix, strict limits, restore and redaction')


def ac_tests(root,version,profile):
    from sweep_core import base_issue,mode
    t=Clock();ap=AP(t,version=version)
    ap.saved_ac=True;ap.change(None,'restore','','');ap.changed.clear()
    baseline=check_board(ap.read(),True)
    assert mode(baseline)=='ac' and radio_matches(baseline,profile,'ac',149)
    assert not radio_matches(baseline,profile,'mixed',149)
    for fields in [dict(ac=False),dict(protocols=116),dict(protocols=20),dict(width=40),
                   dict(rawSide=1),dict(ht40=True),dict(legacy=True)]:
        drift=dict(baseline,**fields)
        assert not radio_matches(drift,profile,'ac',149)
        assert base_issue(drift,baseline)
    mixed=dict(baseline,ac=False)
    assert not radio_matches(mixed,profile,'mixed',149)
    assert radio_matches(dict(mixed,protocols=116),profile,'mixed',149)
    if profile in ('sprint','pace'):
        title={'sprint':'冲刺','pace':'低延迟'}[profile]
        expected=dict(staticRx=30,dynamicRx=80,dynamicTx=48 if profile=='sprint' else 40,rxBA=30)
        if profile=='sprint':
            upgraded=check_board(dict(baseline,version='1.0.0'),True)
            assert radio_matches(upgraded,profile,'ac',149)
        else:
            wrong=dict(baseline,buffers=dict(expected,dynamicTx=48))
            assert not radio_matches(wrong,profile,'ac',149) and base_issue(wrong,baseline)
        assert baseline['buffers']==expected
        for key in expected:
            drift=dict(baseline,buffers=dict(expected,**{key:expected[key]-1}))
            assert not radio_matches(drift,profile,'ac',149)
            assert base_issue(drift,baseline)
        older=('0.5.0','0.5.1','0.6.0','0.7.0','0.8.0')
        if profile=='pace':older+=('0.9.0',)
        for old in older:
            try:check_board(dict(baseline,ac=False,legacy=True,protocols=20,version=old),True)
            except Refused:pass
            else:raise AssertionError(profile+' unavailable on previous releases')
        for target,width,proto in [('legacy',20,20),('ht40',40,20),('mixed',20,116)]:
            test=AP(t,version=version)
            test.state.update(legacy=target!='mixed',ht40=target=='ht40',ac=False,width=width,protocols=proto)
            now=check_board(test.read(),True)
            assert radio_matches(now,profile,target,149)
            run=Sweep(test,now,root,t)
            run.control(dict(client=CLIENT,op='start',plan='current'))
            summary=drive(run,t,test)
            assert summary['verified']==3 and summary['restored'] and not test.changed
            assert {r['mode'] for r in report(run)['rounds']}=={target}
            assert title in (run.folder/'汇总.md').read_text('utf-8')
        print('PASS',version,profile,'all 4 modes, exact buffer validation and version gate')
    missing=dict(baseline);del missing['ac']
    for bad in (missing,dict(baseline,version='0.7.0'),dict(baseline,ht40=True),
                dict(baseline,legacy=True),dict(baseline,ac=1)):
        try:check_board(bad,True)
        except Refused:pass
        else:raise AssertionError('AC label missing, unsupported or contradictory')
    for plan,n in [('current',3),('full',27)]:
        s=Sweep(ap,ap.read(),root,t)
        s.control(dict(client=CLIENT,op='start',plan=plan))
        v=drive(s,t,ap)
        assert v['phase']=='done' and v['verified']==n and v['restored'],v
        doc=report(s);info=doc['info']
        assert all(info[k]['ac'] and info[k]['protocols']==52 for k in ('initial','final'))
        assert all(info[k]['profile']==profile for k in ('initial','final'))
        assert {r['profile'] for r in doc['rounds']}==({profile} if plan=='current' else {'balanced','stock','burst'})
        modes={r['mode'] for r in doc['rounds']}
        assert modes==({'ac'} if plan=='current' else {'mixed','ht40','legacy'})
        assert len(ap.changed)==(0 if plan=='current' else 10)
        assert all(m!='ac' for _,m in ap.changed)
    # User stops a sweep, AP claims old mask but drops AC flag: never report restored.
    s=Sweep(ap,ap.read(),root,t)
    s.control(dict(client=CLIENT,op='start',plan='quick'))
    s.tick();s.control(dict(client=CLIENT,op='stop'));t.add(3);s.tick()
    ap.state.update(ac=False,protocols=52)
    v=drive(s,t,ap)
    assert v['phase']=='error' and v['restored'] is False
    print('PASS',version,profile,'AC current, unchanged classic matrix, mask/flag validation, no false restore')

if __name__=='__main__':
    with tempfile.TemporaryDirectory() as d:
        cases(Path(d))
        revision_tests(Path(d))
        daily_profile_tests(Path(d),'0.6.0','turbo','极速',64)
        daily_profile_tests(Path(d),'0.7.0','realtime','实时',40)
        daily_profile_tests(Path(d),'0.8.0','realtime','实时',40)
        ac_tests(Path(d),'0.8.0','realtime')
        ac_tests(Path(d),'0.9.0','sprint')
        ac_tests(Path(d),'1.0.0','pace')
