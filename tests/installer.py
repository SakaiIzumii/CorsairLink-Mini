#!/usr/bin/env python3
"""Use real bundle verification, but a mocked serial interface for all board actions."""
import contextlib
import io
import os
from pathlib import Path
import shutil
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import MagicMock, patch
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.hazmat.primitives import serialization

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import flash

base = Path(sys.argv[1]).resolve()
real = flash.check_bundle(base)
offset = 0x2000
simulated_mac = (2,3,4,5,6,7)
ident = flash.digest(bytes(simulated_mac))[:12]
original = bytes([0x78])*flash.SIZE
existing = bytes([0x52])*flash.SIZE


def guard(case):
    chip = MagicMock()
    chip.CHIP_NAME = 'ESP32-C3' if case=='not-c5' else 'ESP32-C5'
    chip.secure_download_mode = case=='protected'
    chip.get_chip_revision.return_value = {'early':1, 'later':200}.get(case,100)
    chip.get_flash_encryption_enabled.return_value = case=='encrypted'
    chip.get_secure_boot_enabled.return_value = case=='secure'
    chip.read_mac.return_value = (0,)*6 if case=='unreadable-id' else simulated_mac
    chip.__enter__.return_value = chip
    tool = MagicMock()
    tool.detect_chip.return_value = chip
    tool.detect_flash_size.return_value = '8MB' if case=='wrong-size' else '16MB'
    tool.read_flash.return_value = original[:1024] if case=='incomplete' else original
    tool.verify_flash.side_effect = ([ValueError('backup mismatch')] if case=='verify' else
                                     [None,ValueError('after-write mismatch')] if case=='after-write' else [None,None])
    if case=='write-error':tool.write_flash.side_effect=ValueError('write-error')
    with tempfile.TemporaryDirectory() as tmp:
        args = ['--port','mock']
        if case=='check':args=['--check']
        if case=='no-port':args=[]
        if case=='probe':args.append('--probe')
        if case=='slow':args+=['--baud','115200']
        is_restore=case.startswith('restore')
        if is_restore:
            which = 'other' if case=='restore-wrong' else ident
            backup = Path(tmp)/('C5-'+which+'-20260910-160100.bin')
            backup.write_bytes(existing if case!='restore-short' else existing[:24])
            sums = backup.with_suffix('.sha256')
            checksum = flash.digest(backup.read_bytes()) if case!='restore-bad-checksum' else '1'*64
            sums.write_text(checksum+'  '+backup.name+'\n')
            args += ['--restore',str(backup)]
        with contextlib.redirect_stdout(io.StringIO()), patch.object(flash,'BASE',base), \
                patch.object(flash,'esptool',tool),patch.dict(os.environ,HOME=tmp), \
                patch.object(flash.list_ports,'comports',return_value=[]), \
                patch('builtins.input',return_value='y' if case=='cancel' else 'YES'):
            if case=='disk-full':
                with patch.object(flash,'save_new',side_effect=OSError('disk full')):
                    try:flash.run(args)
                    except OSError:pass
                    else:raise AssertionError(case)
            else:
                try:rc=flash.run(args)
                except ValueError:
                    assert case not in ('cancel','no-port','check','probe','normal','restore','slow'),case
                else:
                    if case in ('cancel','no-port'):assert rc==2,case
                    else:assert case in ('normal','restore','check','probe','slow') and rc==0,case
        if case in ('check','no-port'):tool.detect_chip.assert_not_called()
        if case in ('check','no-port','cancel','probe'):tool.read_flash.assert_not_called()
        if case in ('normal','slow','restore','write-error','after-write'):
            assert [k[0] for k in tool.method_calls if k[0] in ('read_flash','write_flash','verify_flash')]==(
                ['read_flash','verify_flash','write_flash']+([] if case=='write-error' else ['verify_flash']))
            saved = list((Path(tmp)/'CorsairLink-Backups').glob('*.bin'))
            assert len(saved)==1 and saved[0].name.startswith('C5-'+ident+'-')
            assert saved[0].stat().st_mode&0o077==0 and flash.image(saved[0],saved[0].with_suffix('.sha256'))==original
            tool.write_flash.assert_called_once()
            at,data=tool.write_flash.call_args[0][1][0]
            assert at==(0 if is_restore else offset)
            cards = list((Path(tmp)/'CorsairLink-Cards').glob('*.txt'))
            if is_restore or not flash.public_template(real):
                assert data == (existing if is_restore else real) and not cards
            else:
                start = flash.NVS_START
                end = start + flash.NVS_SIZE
                assert data[:start] == real[:start] and data[end:] == real[end:]
                assert data[start:end] != real[start:end] and len(cards) == 1
                assert cards[0].stem == saved[0].stem and not cards[0].stat().st_mode & 0o077
                values = cards[0].read_text('utf-8-sig').splitlines()
                for line in values[2:4]:
                    assert line.split('：')[1].encode() in data[start:end]
                if case != 'write-error':
                    assert tool.verify_flash.call_args[0][1] == [(offset, data)]
            if case in ('write-error','after-write'):
                tool.reset_chip.assert_not_called()
            else:tool.reset_chip.assert_called_once()
            if case=='slow':tool.run_stub.return_value.change_baud.assert_not_called()
        else:tool.write_flash.assert_not_called()
    print('PASS',case)


def tamper(case):
    with tempfile.TemporaryDirectory() as tmp:
        t=Path(tmp)
        sums=t/'image.sha256'
        name=(base/sums.name).read_text().split()[1]
        pub=t/'ota-public.pem'
        shutil.copy2(base/pub.name,pub)
        data=bytearray(real)
        if case=='wrong-public-key':
            k=rsa.generate_private_key(public_exponent=65537,key_size=3072)
            pub=k.public_key().public_bytes(serialization.Encoding.PEM,serialization.PublicFormat.SubjectPublicKeyInfo)
            (t/'ota-public.pem').write_bytes(pub)
        elif case=='truncated':data=data[:-1]
        else:
            target={'checksum':0,'bootloader':130,'partitions':0x6000+21,
                    'app':0xe000+500,'signature':-4096+50}[case]
            data[target]^=2
        (t/name).write_bytes(data)
        sums.write_text(flash.digest(data if case!='checksum' else real)+'  '+name+'\n')
        with contextlib.redirect_stdout(io.StringIO()):
            try:flash.check_bundle(t)
            except (ValueError,flash.esptool.FatalError):pass
            else:raise AssertionError(case)
    print('PASS refused',case)


for case in ('check','probe','no-port','cancel','not-c5','early','later','wrong-size','unreadable-id',
             'protected','encrypted','secure','incomplete','disk-full','verify','write-error','after-write',
             'normal','slow','restore-wrong','restore-bad-checksum','restore-short','restore'):
    guard(case)
for case in ('checksum','truncated','bootloader','partitions','app','signature','wrong-public-key'):
    tamper(case)
print('PASS 30 installer checks; serial and flash are simulated. No real device opened.')
