#!/usr/bin/env python3
"""Check the actual signed template, independent IDF NVS parser and production C boot path."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
sys.path.insert(0, str(Path(os.environ['IDF_PATH'])/'components/nvs_flash/nvs_partition_tool'))
import flash
import nvs_parser

raw = flash.check_bundle(Path(sys.argv[1]).resolve())
start = flash.NVS_START
end = start + flash.NVS_SIZE
assert flash.public_template(raw) and b'CL-CONFIG-' not in raw
assert raw[start:end] == b'\xff'*flash.NVS_SIZE
seen = set()
for _ in range(3):
    data, card = flash.provision(raw)
    assert data[:start] == raw[:start] and data[end:] == raw[end:]
    nvs = nvs_parser.NVS_Partition('nvs', bytearray(data[start:end]))
    assert len(nvs.pages) == 5 and all(page.is_empty for page in nvs.pages[1:])
    first = nvs.pages[0]
    crc = first.header['crc']
    assert first.header['status'] == 'Active' and crc['computed'] == crc['original']
    namespace, blob, index = [e for e in first.entries if e.state == 'Written']
    assert namespace.key == 'corsair' and namespace.data['value'] == 1
    assert blob.key == index.key == 'saved10'
    assert blob.metadata['namespace'] == index.metadata['namespace'] == 1
    assert blob.metadata['type'] == 'blob_data' and index.metadata['type'] == 'blob_index'
    for entry in (namespace, blob, index):
        crc = entry.metadata['crc']
        assert crc['computed'] == crc['original']
    crc = blob.metadata['crc']
    assert crc['data_original'] == crc['data_computed']
    net = b''.join(e.raw for e in blob.children)[:80]
    ssid = net[:32].rstrip(b'\0')
    password = net[32:73].rstrip(b'\0')
    assert re.fullmatch(rb'CorsairLink-[A-F0-9]{6}', ssid)
    assert re.fullmatch(rb'[A-Za-z2-9]{16}', password) and password not in seen
    assert password in card and ssid in card and password not in raw and ssid not in raw
    seen.add(password)
    try:
        flash.provision(data)
    except ValueError:
        pass
    else:
        raise AssertionError('already provisioned')
print('PASS fresh per-install credentials, private card, NVS namespace, CRCs and signed region')

with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    for source in (ROOT/'main').iterdir():
        if source.name != 'access.h' and source.suffix in ('.c', '.h'):
            shutil.copyfile(source, work/source.name)
    for name in ('mock_idf.h', 'core_test.c'):
        shutil.copyfile(ROOT/'tests'/name, work/name)
    for source in list(work.iterdir()):
        for inc in re.findall(r'^#include "([a-zA-Z0-9_/]+[.]h)"', source.read_text(), re.M):
            header = work/inc
            if not header.exists():
                header.parent.mkdir(parents=True, exist_ok=True)
                header.touch()
    # Same empty defaults as configure.py --public-usb; inject ONLY the parsed saved10 record.
    (work/'usb.c').write_text('''
#include "mock_idf.h"
#undef CL_WIFI
#undef CL_SSID
#define CL_WIFI ""
#define CL_SSID ""
#define main fixture_main
#include "core_test.c"
#undef main
int main(void) {
    assert(boot()==0 && !registered && !valid_network(&network));
    mock_record *rec=slot_for("saved10");
    rec->size=sizeof(network_t);
    assert(fread(rec->raw,1,rec->size,stdin)==rec->size);
    assert(boot()==1 && registered==11 && valid_network(&network));
    assert(!memcmp(rec->raw,&network,sizeof(network_t)));
    assert(network.channel==149 && network.profile==PROFILE_REALTIME && network.legacy);
    assert(!network.local_only && !network.ac && !network.ht40 && !trying_network());
    return 0;
}
''')
    subprocess.run([os.getenv('CC','cc'), '-std=gnu11', '-I.', 'usb.c', '-o', 'usb'], cwd=work, check=True)
    subprocess.run(['./usb'], input=net, check=True, cwd=work)
print('PASS simulated C boot: no AP with blank settings; saved10 starts CH149 / realtime / legacy')

ports = [SimpleNamespace(device=f'COM{i}', vid=vid, description=label)
         for i, vid, label in [(1, None, 'Standard'), (4, 0x1a86, 'CH340'),
                               (5, 0x303a, 'USB'), (6, 0x1a86, 'Bluetooth')]]
with patch.object(flash.list_ports, 'comports', return_value=ports):
    assert list(flash.windows_usb_ports()) == ['COM4', 'COM5']
    for typed, expected in [('5','COM5'), ('com4','COM4'), ('1',None), ('',None)]:
        with patch('builtins.input', return_value=typed), patch('builtins.print'):
            assert flash.choose_windows_port() == expected
print('PASS simulated Windows COM filtering and selection')
