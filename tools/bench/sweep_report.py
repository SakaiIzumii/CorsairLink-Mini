"""Offline, allow-listed HomeLab sweep reports. No network or device access."""
from decimal import Decimal, ROUND_HALF_UP
import io
import json
import math
import os
from pathlib import Path
import re
import tempfile
import zipfile


PLANS = {'quick': '快速', 'full': '完整', 'diagnose': '对照诊断', 'current': '当前档'}
PHASES = {'running': '测试中', 'restoring': '正在恢复', 'done': '已结束',
          'stopped': '已停止', 'error': '失败'}
METHODS = {'http-pair-2': '双击突发', 'http-steady-1': '均匀对照'}
PROFILES = {'balanced': '均衡', 'stock': '基准', 'burst': '大缓冲', 'turbo': '极速', 'realtime': '实时', 'sprint': '冲刺', 'pace': '低延迟'}
BOOT_VERSIONS = ('0.5.1', '0.6.0', '0.7.0', '0.8.0', '0.9.0', '1.0.0')
BOARD_VERSIONS = ('0.5.0', *BOOT_VERSIONS)
MODES = {'mixed': '混合 20', 'ac': 'AC 20', 'legacy': '兼容 20', 'ht40': '高吞吐 40'}
CHANNELS = (149, 153, 157, 161)
LANES = ('idle', 'load', 'uploads')
SLOTS = tuple(i for i in range(400) if i % 40 in (20, 24))
ARCHIVE = '可发报告.zip'
RADIO_REASONS = ('ok', 'protocol', 'width', 'channel', 'side', 'band', 'unavailable')
STAGES = {'before': '准备', 'skip': '跳过', 'after': '轮后', 'restore': '恢复'}
BUFFER_KEYS = ('staticRx', 'dynamicRx', 'dynamicTx', 'rxBA')


def _uint(x, limit=4294967295):
    return type(x) is int and 0 <= x <= limit


def _phrase(text):
    # Only short, backend-authored status messages, never errors from peers.
    if isinstance(text, str) and re.fullmatch(
            r'[\u3400-\u9fffA-Za-z0-9 ，。；：、！？（）「」【】…—+%×-]{0,160}', text):
        return text.strip()
    return ''


def _info(info):
    if (info['plan'] not in PLANS or info['phase'] not in PHASES or
            type(info['simulation']) is not bool or not _uint(info['total'], 999) or
            info['restored'] is not None and type(info['restored']) is not bool):
        raise ValueError('测试状态无效。')
    out = {k: info[k] for k in ('plan', 'phase', 'simulation', 'total', 'restored')}
    version = info.get('version')
    out['version'] = version if isinstance(version, str) and re.fullmatch(
        r'[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}', version) else ''
    ch = info.get('channel')
    out['channel'] = ch if _uint(ch) and ch in CHANNELS else 0
    out['reason'] = _phrase(info.get('reason'))
    out['initial'] = _ap(info.get('initial'))
    out['final'] = _ap(info.get('final'))
    out['failures'] = []
    for f in info.get('failures', ()):
        if (not isinstance(f, dict) or f.get('stage') not in tuple(STAGES) or
                f.get('profile') not in tuple(PROFILES) or f.get('mode') not in tuple(MODES) or
                not _uint(f.get('index'), out['total']) or not _uint(f.get('count'), out['total'])):
            continue
        clean = {k: f[k] for k in ('stage', 'index', 'count', 'profile', 'mode')}
        clean.update(reason=_phrase(f.get('reason')), snapshot=_ap(f.get('snapshot')))
        out['failures'].append(clean)
    return out


def _ap(a):
    """Export radio and health evidence, not event history, boot IDs or client rows."""
    if not isinstance(a, dict) or a.get('schema') != 3 or a.get('shared') is not True:
        return {}
    keys = ('up', 'ap', 'dhcp', 'two', 'paired', 'drops', 'minHeap', 'heap', 'largest',
            'maxLag', 'late', 'readErrors', 'syncs', 'trial', 'update', 'protocols')
    out = {k: a[k] for k in keys if _uint(a.get(k))}
    for k in ('five', 'safe', 'legacy', 'ht40', 'ac', 'serving', 'simulation', 'gateway', 'canUpdate'):
        if type(a.get(k)) is bool:
            out[k] = a[k]
    # Keep unexpected numeric readbacks too: the discrepancy itself is the evidence.
    for k in ('channel', 'secondary', 'width', 'rawSide'):
        if _uint(a.get(k), 255):
            out[k] = a[k]
    if a.get('radioReason') in RADIO_REASONS:
        out['radioReason'] = a['radioReason']
    if a.get('version') in BOARD_VERSIONS:
        out['version'] = a['version']
    if _uint(a.get('lab'), 86400):
        out['lab'] = a['lab']
    if a.get('profile') in tuple(PROFILES):
        out['profile'] = a['profile']
    buffers = a.get('buffers')
    if isinstance(buffers, dict):
        out['buffers'] = {k: buffers[k] for k in BUFFER_KEYS
                          if _uint(buffers.get(k))}
    stations = a.get('stations')
    if isinstance(stations, list):
        out['stationCount'] = len(stations)
        signal = [s['rssi'] for s in stations if isinstance(s, dict) and
                  type(s.get('rssi')) is int and -127 <= s['rssi'] < 0]
        if signal:
            out['weakestDbm'] = min(signal)
    return out


def _evidence(before, after):
    a, b = _ap(before), _ap(after)
    same = None
    if a and b and _uint(before.get('boot')) and _uint(after.get('boot')):
        same = before['boot'] == after['boot']
    drops = None
    if (same and 'drops' in a and 'drops' in b and b['drops'] >= a['drops']
            and b.get('up', 0) >= a.get('up', 0)):
        drops = b['drops'] - a['drops']
    return {'before': a, 'after': b, 'sameBoot': same, 'newDrops': drops}


def _raw(r, simulation):
    # Even if a future client adds fields, those fields do not enter the archive.
    if (r['kind'] != 'corsairlink-lan' or r['schema'] != 2 or r['simulation'] is not simulation or
            r['method'] not in METHODS or r['profile'] not in PROFILES or r['mode'] not in MODES or
            not re.fullmatch('[a-f0-9]{16}', r['id']) or r['channel'] not in CHANNELS or
            r['width'] != (40 if r['mode'] == 'ht40' else 20) or r['rate'] not in (3, 4, 8)):
        raise ValueError('轮次标签或模拟状态无效。')
    out = {k: r[k] for k in ('kind', 'schema', 'method', 'simulation', 'id', 'profile',
                             'channel', 'mode', 'width', 'rate')}

    def valid(v):
        return type(v) in (int, float) and 0 <= v <= 120000

    def rows(a, count):
        if not (isinstance(a, list) and len(a) == count and all(
                isinstance(row, list) and len(row) == 2 and valid(row[0]) and
                (valid(row[1]) or type(row[1]) is int and row[1] in (-1, -2, -3, -4))
                for row in a)):
            raise ValueError('探测数据不完整。')
        return a

    for lane, duration in (('idle', 6000), ('load', 20000)):
        elapsed = r[lane]['elapsed']
        if not valid(elapsed) or elapsed < duration:
            raise ValueError('采样时长错误。')
        out[lane] = dict(elapsed=elapsed, probes=rows(r[lane]['probes'], duration // 50))
    out['load']['uploads'] = rows(r['load']['uploads'], 200)
    return out


def _round(value, places=1):
    # Number(n.toFixed(places)) in stats.js, including halves, not bankers' rounding.
    return float(Decimal(value).quantize(Decimal(1).scaleb(-places), rounding=ROUND_HALF_UP))


def _median(values):
    a = sorted(values)
    if not a:
        return None
    i = len(a) // 2
    return a[i] if len(a) % 2 else _round((a[i-1] + a[i]) / 2, 2)


def _samples(rows):
    rtts = sorted(rtt for _, rtt in rows if rtt >= 0)
    codes = [rtt for _, rtt in rows if rtt < 0]

    def q(a, p):
        return a[math.ceil(len(a)*p)-1] if a else None

    late = sorted(delay for delay, _ in rows)
    schedule = sorted(_round(delay+rtt) for delay, rtt in rows if rtt >= 0)
    return dict(scheduled=len(rows), ok=len(rtts), missing=len(codes),
                timerSkipped=codes.count(-1), busy=codes.count(-2), timeouts=codes.count(-3),
                errors=codes.count(-4), p50=q(rtts, .5), p95=q(rtts, .95), p99=q(rtts, .99),
                max=q(rtts, 1), over50=sum(t > 50 for t in rtts), over100=sum(t > 100 for t in rtts),
                over200=sum(t > 200 for t in rtts), lateP95=q(late, .95), lateMax=q(late, 1),
                fromScheduleP95=q(schedule, .95))


def _pct(n, d):
    return _round(100*n/d) if d else None


def _measure(data):
    """Pool completed raw samples; for one run this is stats.js summarize()."""
    probes = [r['load']['probes'] for r in data]
    uploads = [r['load']['uploads'] for r in data]
    idle = _samples([x for r in data for x in r['idle']['probes']])
    load = _samples([x for a in probes for x in a])
    sent = _samples([x for a in uploads for x in a])
    pair = data[0]['method'] == 'http-pair-2'
    count = sum(r['rate'] * ((35000 if i % 20 in (10, 12) else 10000) if pair else 12500)
                for r, a in zip(data, uploads) for i, (_, t) in enumerate(a) if t >= 0)
    elapsed = sum(r['load']['elapsed'] for r in data)
    speed = _round(count*8/elapsed/1000, 3)
    out = dict(idle=idle, load=load, uploads=sent, bytes=count, elapsed=elapsed, mbps=speed,
               delta=None if load['p95'] is None or idle['p95'] is None
               else _round(load['p95'] - idle['p95']))
    if len(data) == 1:
        out['suitable'] = (speed >= data[0]['rate']*.98 and all(
            s['missing'] == 0 and s['lateP95'] < 20 for s in (idle, load, sent)))
    # For steady traffic these are matched *times*, not actual large uploads.
    control = _samples([a[i] for a in probes for i in SLOTS])
    overtaken = comparable = 0
    for a in probes:
        for i in SLOTS:
            delay, t = a[i]
            later, other = a[i+1]
            if t <= 100 or other < 0 or 50+later <= delay:
                continue
            comparable += 1
            # Recorded durations are in tenths of ms. A tie is not an overtake.
            if _round(50+later+other) < _round(delay+t):
                overtaken += 1
    out.update(control=control, slowPct=_pct(control['over100'], control['ok']),
               overtaken=overtaken, comparableNext=comparable,
               overtakenPct=_pct(overtaken, control['over100']),
               nextSlot=_samples([a[i+1] for a in probes for i in SLOTS]),
               sameSlotUploads=_samples([a[i//2] for a in uploads for i in SLOTS]),
               sameSlotUploadsOver300=sum(a[i//2][1] > 300 for a in uploads for i in SLOTS))
    if pair:
        out['firstSecond'] = _samples([x for a in probes for i, x in enumerate(a) if i % 40 < 20])
        out['pairSecond'] = _samples([x for a in probes for i, x in enumerate(a) if i % 40 >= 20])
    return out


def _summary(info, records, files):
    rounds, groups, seen = [], {}, set()
    tags = ('method', 'rate', 'channel', 'width', 'mode', 'profile')
    for row in records:
        index = row['index']
        if not _uint(index, info['total']) or index < 1:
            raise ValueError('轮次编号错误。')
        r = _raw(row['data'], info['simulation'])
        name = 'round-%03d.json' % index
        if r['id'] in seen or name in files:
            raise ValueError('重复的测试轮次。')
        seen.add(r['id'])
        files[name] = _json(r)
        evidence = _evidence(row.get('before'), row.get('after'))
        verified = row['verified'] is True
        stats = _measure([r])
        item = {k: r[k] for k in tags}
        if verified:
            groups.setdefault(tuple(item.values()), []).append((r, stats))
        item.update(index=index, file=name, verified=verified, note=_phrase(row.get('note')),
                    qualified=verified and stats['suitable'], stats=stats, **evidence)
        rounds.append(item)
    pooled = []
    for keys, entries in groups.items():
        good = [s for _, s in entries if s['suitable']]
        whole = _measure([r for r, _ in entries])
        whole.pop('suitable', None)
        medians = {k: _median(s['load'][k] for s in good) for k in ('p95', 'p99')}
        medians['delta'] = _median(s['delta'] for s in good)
        pooled.append(dict(zip(tags, keys), verified=len(entries), qualified=len(good),
                           medianQualified=medians, pooled=whole))
    return dict(kind='corsairlink-sweep', schema=1, info=info, recorded=len(rounds),
                verified=sum(x['verified'] for x in rounds),
                qualified=sum(x['qualified'] for x in rounds), groups=pooled, rounds=rounds)


def _show(n):
    return '—' if n is None else '%g' % n


def _ratio(a, b):
    return '%d/%d（%.1f%%）' % (a, b, _pct(a, b)) if b else '—'


def _label(x):
    return '%s %d Mbps · CH%d · %s · %s' % (
        METHODS[x['method']], x['rate'], x['channel'], PROFILES[x['profile']], MODES[x['mode']])


def _dual(s):
    return _show(s['p95'])+' / '+_show(s['p99'])


def _busy(s):
    return ' / '.join(str(s[k]['busy']) for k in LANES)


def _readback(a):
    if not a:
        return '未取得可核验的板端报告'
    profile = PROFILES.get(a.get('profile'), '—')
    protocol = a.get('protocols')
    bits = '—' if protocol is None else '%d（0x%02X）' % (protocol, protocol)
    sizes = '/'.join(_show(a.get('buffers', {}).get(k)) for k in BUFFER_KEYS)
    note = a.get('radioReason', '—')
    flag = lambda k: '—' if k not in a else str(int(a[k]))
    return ('%s，CH%s，%s MHz，协议 %s，5G/兼容/HT40/AC %s/%s/%s/%s，副信道 %s，方向 %s，'
            '缓冲 %s，板端 %s' % (
                profile, _show(a.get('channel')), _show(a.get('width')), bits, flag('five'),
                flag('legacy'), flag('ht40'), flag('ac'), _show(a.get('secondary')), _show(a.get('rawSide')),
                sizes, note))


def _markdown(summary):
    info = summary['info']
    restore = {True: '已确认恢复', False: '未确认恢复，请在管理页核对原设置',
               None: '暂无恢复结果或无需恢复'}[info['restored']]
    kind = '模拟 · 不代表真实无线性能' if info['simulation'] else '局域网双端测试'
    ch = 'CH%d' % info['channel'] if info['channel'] else '信道未记录'
    lines = [
        '# CorsairLink HomeLab｜自动路测', '',
        '**%s · %s · %s**' % (kind, PLANS[info['plan']], PHASES[info['phase']]), '',
        '固件 %s · %s · 恢复状态：%s。' % (info['version'] or '未记录', ch, restore),
        '', '已记录 **%d / %d** 轮，热点已核验 **%d** 轮，其中采样合格 **%d** 轮。' %
        (summary['recorded'], info['total'], summary['verified'], summary['qualified'])]
    if info['reason']:
        lines += ['', '状态说明：'+info['reason']]
    if info['failures']:
        lines += ['', '## 未通过核验的记录', '',
                  '| 阶段 | 目标 | 原因 | 原始回读 |', '|---|---|---|---|']
        for f in info['failures']:
            which = STAGES[f['stage']]
            if f['index']:
                which += ' #%d' % f['index']
                if f['count'] > 1:
                    which += '–%d' % (f['index'] + f['count'] - 1)
            lines.append('| %s | %s · %s | %s | %s |' % (
                which, PROFILES[f['profile']], MODES[f['mode']], f['reason'], _readback(f['snapshot'])))
    if info['initial'] or info['final'] or info['failures']:
        lines += ['', '## 原始与结束设置', '',
                  '- 开始前：'+_readback(info['initial']),
                  '- 恢复核对：'+_readback(info['final']),
                  '- 方向 0 为未观测到，1 为上方，2 为下方；旧版未提供的字段显示为 —。'
                  '缓冲依次为静态接收、动态接收、动态发送、接收 BA 窗口。恢复按开始前的实际回读核对，不代表其一定符合目标档位。']
    lines += ['', '## 各档记录（仅已核验轮次）', '']
    if not summary['groups']:
        lines.append('没有已核验的完整记录，暂不作性能判断。')
    else:
        lines += [
            '负载分位数取已核验轮次的全部成功样本；末列仅统计采样合格轮的逐轮分位数中位数。单位 ms，未完成的请求不当作零延迟。', '',
            '| 模式与档位 | 合格/已核验 | 负载 P95/P99 | 同步 P95/P99 | 同步慢请求 | 后发先回/慢请求 | 积压未发 | 合格轮负载 P95/P99 |',
            '|---|---:|---:|---:|---:|---:|---:|---:|']
        for group in summary['groups']:
            s = group['pooled']
            c = s['control']
            lines.append('| %s | %d/%d | %s | %s | %s | %s | %s | %s |' % (
                _label(group), group['qualified'], group['verified'], _dual(s['load']), _dual(c),
                _ratio(c['over100'], c['ok']), _ratio(s['overtaken'], c['over100']),
                _busy(s), _dual(group['medianQualified'])))
        lines += ['', '按测试顺序展示，不作档位排名。对比前需节奏、负载、信道、带宽相同，各组至少三轮且全部合格。']
    if summary['rounds']:
        lines += ['', '## 逐轮证据', '',
                  '| 轮次 | 条件 | 核验 / 采样 | 确认 Mbps | 空载 P95 | 负载 P95/P99 | 负载 >100 ms | 同步慢请求 | 后发先回 | 积压未发 | 未完成总数 | AP 回读前→后 MHz | 新离线 | 说明 |',
                  '|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|']
        for item in summary['rounds']:
            s = item['stats']
            c = s['control']
            status = ('合格' if item['qualified'] else '采样不合格') if item['verified'] else '未核验，不汇总'
            width = '→'.join(_show(item[k].get('width') or None) for k in ('before', 'after'))
            lines.append('| %d | %s | %s | %.3f | %s | %s | %d | %s | %s | %s | %d | %s | %s | %s |' % (
                item['index'], _label(item), status, s['mbps'], _show(s['idle']['p95']),
                _dual(s['load']), s['load']['over100'], _ratio(c['over100'], c['ok']),
                _ratio(s['overtaken'], c['over100']), _busy(s), sum(s[k]['missing'] for k in LANES),
                width, _show(item['newDrops']), item['note']))
    lines += [
        '', '## 怎么读', '',
        '- 同步：每 2 秒的第 1.0、1.2 秒，各安排一次小探测。双击突发在相同时隙上传大块，均匀对照仅取相同时间点。两种均使用 pulse 探测，不能直接与旧版 tap 结果混算。',
        '- 慢请求：耗时严格大于 100 ms，占已完成同步探测的比例。后发先回：慢请求中，计划晚 50 ms 的下一探测实际发起更晚且完成更早的比例，已计入调度偏差。下一探测未完成不算先回，不能据此认定链路停顿。',
        '- 积压未发按空载探测 / 负载探测 / 上传排列，仅计同类已有两个在途而未发的时隙（-2）。未完成还包括计时跳过、超时和请求失败，不等同于无线丢包。',
        '- 采样合格：所有时隙完成、确认上传速率达到目标 98%、三类调度迟到 P95 均小于 20 ms。未核验轮只保留证据，不计入档位统计。',
        '- 新离线是同一次启动前后离线计数的增量。AP 回读不等于两端协商带宽。HTTP 包含浏览器、操作系统、网络及接收端耗时，不等于 CarPlay 帧率或车机触摸响应。',
        '- 汇总.json 含每轮热点前后运行摘要和详细统计；round-*.json 是逐轮原始数字，单独查看时请核对汇总中的核验状态。', '']
    return '\n'.join(lines).encode('utf-8')


def _json(data, pretty=False):
    return json.dumps(data, ensure_ascii=False, allow_nan=False, indent=2 if pretty else None,
                      separators=None if pretty else (',', ':')).encode('utf-8')


def _write(path, payload, immutable=False):
    if path.is_symlink():
        raise OSError('报告目录包含异常链接。')
    if immutable and path.exists():
        if path.read_bytes() != payload:
            raise OSError('该轮原始记录已存在且内容不同。')
        return
    tmp = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
            tmp = Path(out.name)
            out.write(payload)
            out.flush()
            os.fsync(out.fileno())
        if tmp.read_bytes() != payload:
            raise OSError('报告核对失败。')
        tmp.replace(path)
    finally:
        if tmp is not None:
            tmp.unlink(missing_ok=True)


def save_reports(directory: Path, info: dict, records: list) -> None:
    """Publish a consistent archive last. Caller serializes updates to its own run directory."""
    directory = Path(directory)
    files = {}
    summary = _summary(_info(info), records, files)
    for name, data in files.items():
        _write(directory/name, data, immutable=True)
    files['汇总.md'] = _markdown(summary)
    files['汇总.json'] = _json(summary, pretty=True)
    # Never glob the directory: no stray uploads, previous archives, or system metadata.
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as z:
        for name, data in files.items():
            z.writestr(zipfile.ZipInfo(name), data, compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(buf) as z:
        if set(z.namelist()) != set(files) or any(z.read(k) != v for k, v in files.items()):
            raise OSError('压缩报告核对失败。')
    for name in ('汇总.md', '汇总.json'):
        _write(directory/name, files[name])
    _write(directory/ARCHIVE, buf.getvalue())
