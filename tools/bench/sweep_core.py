"""HomeLab: coordinator. Runs on the Mac, never in the AP's forwarding path."""
import datetime as dt
import math
import re
import secrets
import threading
import time
from pathlib import Path

from bench import safe_data
from sweep_report import save_reports, BUFFER_KEYS, RADIO_REASONS, BOARD_VERSIONS, BOOT_VERSIONS

# AC is a saved/current mode only, not a transient lab target.
MODES = ('mixed', 'legacy', 'ht40')
AC_VERSIONS = ('0.8.0', '0.9.0', '1.0.0')
PROFILES = {'balanced': (16,40,40,12), 'stock': (10,32,32,6), 'burst': (22,48,48,22),
            'turbo': (25,64,64,25), 'realtime': (25,64,40,25), 'sprint': (30,80,48,30), 'pace': (30,80,40,30)}
# Preserve the original 27-round matrix for comparison and older APs.
MATRIX_PROFILES = ('balanced','stock','burst')
NAMES = dict(mixed='混合 20',ac='AC 20',legacy='兼容 20',ht40='高吞吐 40',
             balanced='均衡',stock='基准',burst='大缓冲',turbo='极速',realtime='实时',sprint='冲刺',pace='低延迟')
PAIR, STEADY = 'http-pair-2', 'http-steady-1'
ENDED = ('idle','done','stopped','error')
WIDTH = dict(mixed=20,ac=20,legacy=20,ht40=40)


class Refused(Exception):
    """Only local, fixed messages may be supplied; never HTTP bodies."""


def mode(a):
    return 'ac' if a.get('ac') else 'ht40' if a['ht40'] else 'legacy' if a['legacy'] else 'mixed'


def check_board(a, simulation):
    if not isinstance(a,dict) or a.get('schema') != 3 or a.get('kind') != 'corsairlink-ap' or \
       a.get('simulation') is not simulation or a.get('shared') is not True or a.get('version') not in BOARD_VERSIONS:
        raise Refused('请先安装并确认保留支持的固件版本。')
    if not all(type(a.get(k)) is int and 0 <= a[k] <= 4294967295 for k in
               ('boot','up','lab','channel','width','secondary','protocols','update','trial','drops','syncs')) or \
       not all(type(a.get(k)) is bool for k in
               ('legacy','ht40','gateway','five','serving','safe','canUpdate')) or \
       not isinstance(a.get('labId'),str) or not re.fullmatch('(?:[0-9a-f]{16})?',a['labId']) or \
       not isinstance(a.get('stations'),list) or not all(isinstance(s,dict) and type(s.get('id')) is int
               and s['id']>0 for s in a['stations']) or not isinstance(a.get('buffers'),dict) or \
       a.get('profile') not in tuple(PROFILES) or not a['boot'] or \
       (a['profile']=='turbo' and a['version'] not in ('0.6.0','0.7.0',*AC_VERSIONS)) or \
       (a['profile']=='realtime' and a['version'] not in ('0.7.0',*AC_VERSIONS)) or \
       (a['profile']=='sprint' and a['version'] not in ('0.9.0','1.0.0')) or \
       (a['profile']=='pace' and a['version']!='1.0.0'):
        raise Refused('板端运行报告异常，未下发设置。')
    if a['version'] in AC_VERSIONS:
        if type(a.get('ac')) is not bool or (a['ac'] and (a['ht40'] or a['legacy'])):
            raise Refused('AC 模式标志缺失或与兼容模式冲突。')
    elif a.get('ac',False) is not False:
        raise Refused('旧固件不支持独立 AC 模式。')
    if a['safe'] or a['update'] or a['trial'] or not a['serving']:
        raise Refused('热点处于恢复、试用或待确认状态，请先检查管理页。')
    return a


def radio_issue(a, profile, m, ch):
    """Explain an inconsistent readback. A firmware 'ok' is never sufficient by itself."""
    faults = []
    pair = {149:153,153:149,157:161,161:157}
    if a['version'] in BOOT_VERSIONS:
        reasons={'protocol':'协议掩码','width':'频宽','channel':'主信道','side':'副信道方向',
                 'band':'频段','unavailable':'驱动回读不可用'}
        reason=a.get('radioReason')
        if reason not in RADIO_REASONS:
            faults.append('缺少有效板端判定')
        elif reason!='ok':
            faults.append('板端报告'+reasons[reason]+'异常')
        raw=a.get('rawSide')
        expected=0 if not a['secondary'] else 1 if a['secondary']>ch else 2
        if type(raw) is not int or raw!=expected:
            faults.append('副信道方向不一致')
    if not a['five']:faults.append('并非仅用 5 GHz')
    if ch not in pair or a['channel']!=ch:faults.append('主信道不一致')
    if a['profile']!=profile:faults.append('缓冲档名不一致')
    if (a['legacy']!=(m in ('legacy','ht40')) or a['ht40']!=(m=='ht40') or
            a.get('ac',False)!=(m=='ac')):
        faults.append('模式标志不一致')
    if a['width']!=WIDTH[m]:faults.append('频宽不是 %d MHz'%WIDTH[m])
    p=a['protocols']
    if m=='ac':
        if a['version'] not in AC_VERSIONS or p!=52:
            faults.append('AC 模式协议掩码须为 52')
    elif m=='mixed':
        if a['version'] in AC_VERSIONS and p!=116:
            faults.append('混合协议掩码须为 116')
        elif (p & 20)!=20 or not (p & 96):
            faults.append('混合协议须同时含 a、n 及 ac 或 ax')
    elif p!=20:
        faults.append('兼容协议掩码须为 20')
    if a['secondary'] and (m!='ht40' or a['secondary']!=pair.get(ch)):
        faults.append('副信道与目标不符')
    if tuple(a['buffers'].get(k) for k in BUFFER_KEYS)!=PROFILES[profile]:
        faults.append('缓冲参数与目标不符')
    return '；'.join(faults)


def radio_matches(a, profile, m, ch):
    return not radio_issue(a,profile,m,ch)


def base_issue(a, initial):
    # A faithful restoration may report a pre-existing mixed-mode mismatch. Compare
    # observed facts to the original rather than silently waiving target validation.
    if a['labId'] or a['lab'] or not a['canUpdate']:
        return '未退出临时档或未恢复可用状态'
    if any(not board['five'] or board['channel'] not in (149,153,157,161)
           or board['width'] not in (20,40) or not board['protocols']
           or any(type(board['buffers'].get(k)) is not int for k in BUFFER_KEYS)
           or (board['version'] in BOOT_VERSIONS and (board.get('radioReason') not in RADIO_REASONS
               or board['radioReason']=='unavailable' or type(board.get('rawSide')) is not int))
           for board in (initial,a)):
        return '原始或当前无线回读不完整'
    fields=(('version','固件版本'),('profile','缓冲档'),('channel','主信道'),('gateway','网关策略'),
            ('five','频段'),('legacy','兼容标志'),('ht40','高吞吐标志'),('protocols','协议掩码'),
            ('width','频宽'),('secondary','副信道'))
    if initial['version'] in AC_VERSIONS:
        fields+=(('ac','AC 标志'),)
        if initial['ac'] or initial['profile'] in ('sprint','pace'):
            issue=radio_issue(a,initial['profile'],mode(initial),initial['channel'])
            if issue:return (NAMES[initial['profile']] if initial['profile'] in ('sprint','pace') else 'AC')+' 档回读不符：'+issue
    if initial['version'] in BOOT_VERSIONS:
        fields+=(('rawSide','副信道方向'),('radioReason','板端判定'))
    changed=[name for k,name in fields if a.get(k)!=initial.get(k)]
    if any(a['buffers'].get(k)!=initial['buffers'].get(k) for k in BUFFER_KEYS):
        changed.append('缓冲参数')
    return '与初始回读不一致：'+'、'.join(changed) if changed else ''


def peers(a):
    return tuple(sorted(s['id'] for s in a['stations']))


def schedule(plan, initial):
    if plan == 'current':
        return [(initial['profile'],mode(initial),PAIR)]*3
    if plan not in ('quick','full','diagnose'):
        raise ValueError('plan')
    return [(p,m,method) for p in (MATRIX_PROFILES if plan=='full' else ('balanced',))
            for m in MODES for method in ((STEADY,PAIR) if plan=='diagnose' else (PAIR,)*3)]


def last_result(record):
    if not record:
        return None
    d = record['data']
    rtts = sorted(x[1] for x in d['load']['probes'] if x[1]>=0)
    missing = sum(x[1]<0 for lane in (d['idle']['probes'], d['load']['probes'],d['load']['uploads']) for x in lane)
    return dict(p95=rtts[math.ceil(len(rtts)*.95)-1] if rtts else None,
                over100=sum(t>100 for t in rtts),missing=missing,verified=record['verified'])


class Sweep:
    """One foreground sender, one active round, one writer. No AP polling during measurement."""
    def __init__(self, board, initial, root, clock=time.monotonic):
        self.lock = threading.RLock()
        self.board, self.clock, self.root = board, clock, Path(root)
        self.sim = board.simulation
        self.initial = check_board(initial,self.sim)
        if initial['labId'] or initial['lab'] or not initial['canUpdate']:
            raise Refused('请等原临时档恢复、确认固件后，重新启动工具。')
        self.observed = None
        self.phase, self.message, self.plan, self.client = 'idle','连接正常，开始后自动核验板端。','',''
        self.items, self.records, self.job, self.restored = [],[],None,None
        self.ack = set()
        self.folder = None
        self.reason = ''
        self.next_poll = 0
        self.shutdown = False

    def view(self):
        return dict(phase=self.phase,message=self.message,plan=self.plan,completed=len(self.records),
                    total=len(self.items),verified=sum(x['verified'] for x in self.records),
                    restored=self.restored,job=self.job if self.phase=='measuring' else None,
                    last=last_result(self.records[-1] if self.records else None))

    def read(self):
        self.observed=None
        self.observed=self.board.read()
        a=check_board(self.observed,self.sim)
        if a['version']!=self.initial['version']:
            raise Refused('固件版本已改变，停止本次测试。')
        return a

    def archive(self):
        phase = self.phase if self.phase in ('restoring','done','error','stopped') else 'running'
        info = dict(plan=self.plan,total=len(self.items),phase=phase,version=self.initial['version'],
                    channel=self.initial['channel'],simulation=self.sim,restored=self.restored,reason=self.reason,
                    initial=self.initial,final=self.final,failures=self.failures)
        save_reports(self.folder, info, self.records)

    def failure(self, stage, reason, snapshot, count=1):
        if stage=='restore':
            index,count=0,0
            p,m=self.initial['profile'],mode(self.initial)
        else:
            index=self.i+1
            p,m,_=self.items[self.i]
        self.failures.append(dict(stage=stage,index=index,count=count,profile=p,mode=m,
                                  reason=reason,snapshot=snapshot))

    def base_ok(self, a):
        return not base_issue(a,self.initial)

    def start(self, client, plan):
        if self.shutdown or self.phase not in ENDED:
            return
        items = schedule(plan,self.initial)
        folder = self.root/('CL-'+dt.datetime.now().strftime('%Y%m%d-%H%M%S-')+secrets.token_hex(3))
        folder.mkdir(mode=0o700,parents=True,exist_ok=False)
        self.folder = folder
        self.items,self.plan,self.client = items,plan,client
        self.i,self.retries,self.skipped = 0,0,[]
        self.records, self.restored = [],None
        self.failures,self.final=[],None
        self.job,self.before = None,None
        self.active_id,self.active_boot,self.pending,self.previous_boot = '',self.initial['boot'],'',0
        self.active_group,self.changed = None,False
        self.first_good,self.mismatch = None,None
        self.phase,self.message,self.reason = 'waiting','核对原设置与双端连接。',''
        self.last_seen=self.started=self.since=self.next_poll=self.clock()
        self.archive()
        print('本组报告：',folder,flush=True)

    def finish(self,phase,reason):
        if self.phase in ENDED or self.phase=='restoring':
            return
        self.end_phase,self.reason = phase,reason
        if self.skipped:
            self.reason += ' 未测：'+'、'.join(self.skipped)+'。'
        self.job = None
        self.phase,self.message = 'restoring','正在核对并恢复原设置。'
        self.restore_attempts,self.restore_next=0,0
        self.confirmed_boot,self.restore_problem=None,''
        self.since=self.next_poll=self.clock()
        self.archive()

    def terminal(self, restored):
        self.restored=restored
        self.phase=self.end_phase if restored is not False else 'error'
        if restored is False:
            reason=self.restore_problem or '未能取得与开始前一致的稳定回读'
            self.failure('restore',reason,self.final)
            self.reason += ' 未确认恢复，请检查管理页。'
        self.message=self.reason
        self.archive()
        print(self.message, '已确认原设置。' if restored else '请查看恢复状态。', self.folder,flush=True)

    def restore(self, a, now):
        self.final=a
        self.restore_problem=base_issue(a,self.initial)
        if not a['labId']:
            # A pre-restart response or transient driver defaults are not a restore.
            stale = (self.pending and a['boot']==self.previous_boot and now-self.since<10) or (
                    self.changed and self.active_id and a['boot']==self.active_boot)
            if self.restore_problem or stale:
                self.confirmed_boot=None
                if stale:self.restore_problem='尚未观察到退出临时档后的新启动'
                self.message='等待初始设置稳定回读。'
                return
            if self.confirmed_boot!=a['boot']:
                self.confirmed_boot=a['boot']
                self.message='已读到原设置，正在复核。'
                return
            self.terminal(True)
            self.initial=a  # Only refresh the baseline after the final archive is sealed.
            return
        self.confirmed_boot=None
        if a['labId'] not in (self.active_id,self.pending):
            self.restore_problem='发现其他临时测试，不接管其设置'
            self.terminal(False)
            return
        if self.pending and a['labId']!=self.pending and now-self.since<10:
            return
        # At most two attempts against a known lab ID. Lost ACKs must not hang the UI.
        if self.restore_attempts<2 and now>=self.restore_next and a['lab']>5:
            self.restore_attempts+=1
            self.restore_next=now+10
            self.board.change(a,'restore','',a['labId'])
            self.message='已请求退出临时档，正在等原热点重新上线。'

    def wait(self,a,now):
        if self.pending:
            if a['boot']==self.previous_boot and now-self.since<12:
                return
            if a['boot']==self.previous_boot or a['labId']!=self.pending:
                raise Refused('未读到预期的新启动和临时档，停止以免误标。')
            self.active_boot,self.active_id,self.pending=a['boot'],self.pending,''
        if a['boot']!=self.active_boot or a['labId']!=self.active_id:
            raise Refused('板端发生非计划重启或其他临时档已接管。')
        if not self.active_id:
            issue=base_issue(a,self.initial)
            if issue:raise Refused(issue)
        if a['gateway']!=self.initial['gateway']:
            raise Refused('网关策略已改变，请核对热点。')
        if self.initial['channel'] not in (149,153,157,161) or not self.initial['five']:
            raise Refused('初始频段或主信道不可用，未下发设置。')
        if self.active_id and a['lab']<45:
            raise Refused('当前档剩余时间不足，结束并恢复。')
        if len(a['stations'])!=2 or len(set(peers(a)))!=2 or now-self.last_seen>6:
            self.message='请只让 Mac 和 iPhone 接入同一热点，并保持扫码页在前台。'
            self.first_good=self.mismatch=None
            return
        p,m,method = self.items[self.i]
        label=NAMES[p]+' · '+NAMES[m]+' MHz'
        if self.active_group!=(p,m):
            self.active_group=(p,m)
            self.first_good=self.mismatch=None
            if self.plan!='current':
                self.pending=secrets.token_hex(8)
                self.previous_boot=a['boot']
                self.changed=True
                self.since=now
                self.message='已请求 '+label+'，等待板子重启。'
                self.next_poll=now+3
                self.board.change(a,m,p,self.pending)
                return
        issue=radio_issue(a,p,m,self.initial['channel'])
        if issue:
            self.first_good=None
            if self.mismatch is None:self.mismatch=now
            self.message=label+' 回读未匹配：'+issue+'。'
            if now-self.mismatch>=14:
                self.skipped.append(NAMES[p]+NAMES[m])
                end=self.i+1
                while end<len(self.items) and self.items[end][:2]==(p,m):end+=1
                self.failure('skip',issue,a,end-self.i)
                self.archive()
                self.i=end
                self.first_good=self.mismatch=None
                self.since=now
                if self.i==len(self.items):
                    self.finish('error','部分档位回读未通过，已跳过。')
            return
        self.mismatch=None
        if self.first_good is None or self.first_good[1]!=peers(a):
            self.first_good=(now,peers(a))
            self.message=label+' 已读回，等待双端稳定。'
            return
        if now-self.first_good[0]<2:
            return
        self.before,self.prepared = a,now
        self.phase,self.message='ready',label+' 已就绪。'

    def retry(self):
        self.job=None
        self.retries+=1
        if self.retries>2:
            self.finish('error','本轮多次中断，保留已完成记录。')
            return
        self.phase,self.message='waiting','已丢弃中断轮次，等待自动重测。'
        self.since=self.next_poll=self.clock()
        self.first_good=None

    def control(self, obj):
        client,op=obj['client'],obj['op']
        if op not in ('start','status','retry','stop'):
            raise ValueError
        now=self.clock()
        with self.lock:
            if self.phase not in ENDED and client!=self.client:
                # A different origin (e.g. DHCP fallback QR) cannot run a second test.
                # Allow a hand-off only after the old page has gone quiet for a full round.
                if op!='status' or now-self.last_seen<55 or self.phase=='restoring':
                    return dict(phase='busy',message='已有页面在测试。原页面离线约一分钟后可重新扫码接续。')
                self.client=client
                if self.phase=='measuring':self.retry()
            if op=='start':
                self.start(client,obj['plan'])
            if client!=self.client or self.phase in ENDED:
                return self.view()
            self.last_seen=now
            if op=='stop':
                self.finish('stopped','已按要求停止，保留已完成记录。')
            elif op=='retry' and self.job and obj.get('id')==self.job['id']:
                self.retry()
            elif op=='status' and self.phase=='ready':
                if now-self.prepared>5:
                    self.phase='waiting'
                else:
                    p,m,method=self.items[self.i]
                    self.job=dict(id=secrets.token_hex(8),profile=p,mode=m,method=method,
                                  channel=self.initial['channel'],width=WIDTH[m],rate=4)
                    self.phase='measuring'
                    self.job_time=now
            return self.view()

    def result(self,obj):
        d=safe_data(obj['data'],self.sim)
        with self.lock:
            if (obj['client'],d['id']) in self.ack:
                return self.view()
            if self.client!=obj['client'] or self.phase!='measuring' or not self.job or \
               d['schema']!=2 or any(d[k]!=v for k,v in self.job.items()):
                raise ValueError('wrong job')
            if self.clock()-self.job_time<25:
                raise ValueError('premature result')
            try:
                after=self.read()
            except (OSError, Refused):
                after={}  # Keep the failed snapshot separately; never accept its data.
            a=self.before
            ok=bool(after and after['boot']==a['boot'] and after['labId']==a['labId'] and
                    after['up']>=a['up']+25000 and after['gateway']==a['gateway'] and
                    after['drops']==a['drops'] and after['syncs']==a['syncs'] and
                    peers(after)==peers(a) and after['protocols']==a['protocols'] and
                    radio_matches(after,d['profile'],d['mode'],d['channel']))
            note=''
            if not ok:
                note=(radio_issue(after,d['profile'],d['mode'],d['channel']) if after else
                      '轮后未取得可核验回读')
                if not note:
                    note='协议掩码在轮内改变' if after['protocols']!=a['protocols'] else '双端连续性或启动状态不一致'
                self.failure('after',note,self.observed)
            entry=dict(index=self.i+1,data=d,before=a,after=after,verified=ok,note=note)
            self.records.append(entry)
            try:
                self.archive()  # Only acknowledge a round after publishing its verified ZIP.
            except Exception:
                self.records.pop()
                if not ok:self.failures.pop()
                raise
            self.ack.add((self.client,d['id']))
            self.last_seen=self.since=self.clock()
            self.job,self.retries,self.first_good=None,0,None
            self.i+=1
            self.phase,self.message='waiting','本轮已保存，正在核验下一轮。'
            self.next_poll=self.since+1
            print('已保存 %d / %d'%(len(self.records),len(self.items)),NAMES[d['profile']],NAMES[d['mode']],
                  '已核验' if ok else '未核验，单独保留',flush=True)
            if self.i==len(self.items):
                self.finish('error' if self.skipped else 'done',
                            '部分档位未测。' if self.skipped else
                            '测试已结束，未核验轮次已单列。' if not all(r['verified'] for r in self.records) else '测试已完成。')
            return self.view()

    def tick(self):
        with self.lock:
            now=self.clock()
            if self.phase in ENDED:return
            if self.phase=='restoring':
                if now-self.since>70:
                    self.terminal(False)
                    return
            elif self.shutdown or now-self.started>2100 or now-self.last_seen>105:
                self.finish('stopped','已退出或长时间未收到测试页回应。')
            elif self.phase=='measuring':
                if now-self.job_time>95:self.finish('error','等待本轮完成超时。')
                return
            elif self.phase=='ready':
                if now-self.prepared<=5:return
                self.phase='waiting'
            elif now-self.since>100:
                self.failure('before','等待板端重连或配置稳定超时',self.observed)
                self.finish('error','等待板端重连或配置稳定超时。')
            if now<self.next_poll:return
            self.next_poll=now+1.5
            try:
                a=self.read()
                if self.phase=='restoring':self.restore(a,now)
                else:self.wait(a,now)
            except OSError:
                if self.phase=='restoring':
                    self.confirmed_boot=None
                self.first_good=None
                self.message='等待热点重新上线。'
            except Refused as exc:
                if self.phase=='restoring':
                    self.restore_problem=str(exc)
                    self.final=self.observed
                    self.terminal(False)
                else:
                    self.failure('before',str(exc),self.observed)
                    self.finish('error',str(exc))
