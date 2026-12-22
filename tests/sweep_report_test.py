#!/usr/bin/env python3
"""Standalone regression tests: Python 3.9+, no network, firmware or private inputs."""
from copy import deepcopy
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools/bench'))
import sweep_report as sr


def report(index, *, simulation=False, method='http-pair-2', profile='balanced'):
    def rows(n, rtt):
        return [[1, rtt] for i in range(n)]
    raw = dict(kind='corsairlink-lan', schema=2, method=method, id='%016x' % index,
               profile=profile, simulation=simulation, mode='mixed', channel=149, width=20, rate=4,
               idle=dict(elapsed=6000, probes=rows(120, 6)),
               load=dict(elapsed=20000, probes=rows(400, 11), uploads=rows(200, 26)))
    a = dict(schema=3, shared=True, kind='corsairlink-ap', up=100, simulation=simulation,
             channel=149, width=20, ht40=False, legacy=False, profile=profile, drops=1,
             boot=123456789, five=True, stations=[{'id': 4, 'rssi': -55}, {'rssi': -62}])
    return dict(index=index, data=raw, before=a, after=dict(a, up=27000, drops=2),
                verified=True, note='回读一致')


def read_result(folder, n):
    names = {'汇总.md', '汇总.json'} | {'round-%03d.json' % k for k in range(1, n+1)}
    with zipfile.ZipFile(folder/'可发报告.zip') as archive:
        assert set(archive.namelist()) == names and len(archive.namelist()) == len(names)
        for name in names:
            buf = archive.read(name)
            assert buf == (folder/name).read_bytes()
            for unwanted in (b'PRIVATE', b'123456789', b'history', b'ssid', b'stations', b'10.0.0.3'):
                assert unwanted not in buf
    return json.loads((folder/'汇总.json').read_text('utf-8')), (folder/'汇总.md').read_text('utf-8')


info = dict(plan='quick', total=9, channel=149, version='0.5.0', simulation=False,
            phase='running', restored=None, reason='')

for method in ('http-pair-2', 'http-steady-1'):
    for rate in (3, 4, 8):
        raw = report(1, method=method)['data']
        raw['rate'] = rate
        raw['load']['probes'] = [[2, i+1] for i in range(400)]
        measured = sr._measure([raw])
        assert measured['bytes'] == rate*2500000 and measured['mbps'] == rate
        assert measured['suitable'] and measured['delta'] == 374
        load = measured['load']
        assert (load['p50'], load['p95'], load['p99'], load['max']) == (200, 380, 396, 400)
        assert load['over100'] == 300 and load['fromScheduleP95'] == 382
        assert measured['control']['scheduled'] == 20
        raw['load']['uploads'][10][1] = -2
        measured = sr._measure([raw])
        assert measured['bytes'] == rate*(2500000-(35000 if method == 'http-pair-2' else 12500))
        assert not measured['suitable'] and measured['uploads']['busy'] == 1
for lane, key in (('idle', 'probes'), ('load', 'probes'), ('load', 'uploads')):
    raw = report(1)['data']
    for row in raw[lane][key]:
        row[0] = 20
    assert not sr._measure([raw])['suitable']
raw = report(1)['data']
raw['load']['elapsed'] = 21000
assert not sr._measure([raw])['suitable']
assert sr._round(2.25) == 2.3 and sr._round(-2.25) == -2.3
print('PASS nearest ranks, payload accounting, timer thresholds, speed and rounding')

with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    (out/'PRIVATE.txt').write_bytes(b'PRIVATE')
    (out/'old.json').write_bytes(b'PRIVATE')
    sr.save_reports(out, info, [])
    obj, md = read_result(out, 0)
    assert '测试中' in md and obj['groups'] == []
    first = report(1)
    pristine = deepcopy(first['data'])
    first['before'].update(ssid='PRIVATE', history=[{'old': 'PRIVATE'}], events=['PRIVATE'],
                           clips=['PRIVATE'], previous=['PRIVATE'], buffers={'rxBA': 6, 'key': 'PRIVATE'})
    first['before']['stations'][0]['ip'] = '10.0.0.3'
    first['after']['legacy'] = 'PRIVATE'
    first['data']['unknown'] = 'PRIVATE'
    first['data']['idle']['unexpected'] = 'PRIVATE'
    first['note'] = 'PRIVATE / 10.0.0.3'
    sr.save_reports(out, dict(info, reason='/PRIVATE', unknown='PRIVATE'), [first])
    obj, md = read_result(out, 1)
    rawfile = out/'round-001.json'
    old = rawfile.stat()
    assert json.loads(rawfile.read_bytes()) == pristine
    assert obj['rounds'][0]['before']['weakestDbm'] == -62
    assert obj['rounds'][0]['sameBoot'] and obj['rounds'][0]['newDrops'] == 1
    assert obj['rounds'][0]['before']['buffers'] == {'rxBA': 6}
    assert obj['groups'][0]['medianQualified']['p95'] == 11
    assert obj['info']['reason'] == '' and obj['rounds'][0]['note'] == ''
    second = report(2)
    p = second['data']['load']['probes']
    p[20], p[21] = [5, 146], [1, 19]     # 151 vs 70, later start but earlier return.
    p[24], p[25] = [1, 101], [43, 12]    # 102 vs 105, late scheduling matters.
    p[60], p[61] = [1, 101], [1, 51]     # Tied completion does not count.
    p[64], p[65] = [1, 150], [1, -2]     # Missing next probe remains in denominator.
    p[100] = [0, 100]                     # Strictly >100.
    second['data']['idle']['probes'][0][1] = -1
    second['data']['load']['uploads'][0][1] = -3
    second['data']['load']['uploads'][1][1] = -4
    second['after']['boot'] += 1
    third = report(3, profile='burst')
    third.update(verified=False, after={}, note='测试后未读到报告')
    fourth = report(4, method='http-steady-1')
    records = [first, second, third, fourth]
    sr.save_reports(out, dict(info, phase='restoring'), records)
    obj, md = read_result(out, 4)
    assert '正在恢复' in md and '未核验，不汇总' in md
    assert (rawfile.stat().st_mtime_ns, rawfile.stat().st_ino) == (old.st_mtime_ns, old.st_ino)
    assert (obj['recorded'], obj['verified'], obj['qualified']) == (4, 3, 2)
    assert len(obj['groups']) == 2 and obj['groups'][0]['verified'] == 2
    assert obj['groups'][0]['pooled']['load']['scheduled'] == 800
    assert obj['groups'][0]['pooled']['control']['ok'] == 40
    assert obj['groups'][0]['pooled']['slowPct'] == 10
    assert obj['groups'][1]['method'] == 'http-steady-1'
    assert obj['rounds'][1]['newDrops'] is None
    s = obj['rounds'][1]['stats']
    assert s['control']['over100'] == 4 and s['overtaken'] == 1 and s['overtakenPct'] == 25
    assert s['comparableNext'] == 3 and s['load']['busy'] == 1 and s['idle']['timerSkipped'] == 1
    assert s['uploads']['timeouts'] == s['uploads']['errors'] == 1
    for phase, restored, text in [('stopped', False, '已停止'), ('error', None, '失败'),
                                  ('done', True, '已确认恢复')]:
        sr.save_reports(out, dict(info, phase=phase, restored=restored, reason='驻车测试'), records)
        obj, md = read_result(out, 4)
        assert text in md and '驻车测试' in md and obj['info']['restored'] is restored
    print('PASS phase and restore states, verified-only grouping, overtakes and AP allow-list')
    last = (out/'可发报告.zip').read_bytes()
    try:
        with patch.object(sr.os, 'fsync', side_effect=OSError('test')):
            sr.save_reports(out, info, records)
    except OSError:
        pass
    else:
        raise AssertionError('fsync error ignored')
    changed = deepcopy(first)
    changed['data']['idle']['probes'][0][1] += 1
    for bad in ([first, first], [changed], [report(2, simulation=True)]):
        try:
            sr.save_reports(out, info, bad)
        except (OSError, ValueError):
            pass
        else:
            raise AssertionError('bad input accepted')
    assert (out/'可发报告.zip').read_bytes() == last
    assert len(list(out.iterdir())) == 9
    print('PASS atomic file publication, unchanged raw records, unrelated-file exclusion')
with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    sample = report(1, simulation=True)
    sample['data']['load']['probes'] = [[1, -2] for _ in range(400)]
    sr.save_reports(out, dict(info, simulation=True, phase='done', total=1), [sample])
    obj, md = read_result(out, 1)
    assert '模拟' in md and obj['qualified'] == 0
    assert obj['groups'][0]['medianQualified']['p95'] is None
    assert obj['groups'][0]['pooled']['overtakenPct'] is None
    assert obj['groups'][0]['pooled']['load']['p95'] is None
print('PASS simulation and missing-only samples never become zero-latency evidence')
