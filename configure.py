"""Configure private Wi-Fi and the signed firmware build. Keep private/ across builds."""
from pathlib import Path
import os, secrets, json, re
os.chdir(Path(__file__).resolve().parent)
os.umask(0o077)
folder=Path("private")
folder.mkdir(exist_ok=True)
card=folder/"access.json"
if not card.exists():
    if (folder / 'owner-public.sha256').exists() or (folder / 'ota-owner.pem').exists():
        raise SystemExit('Missing private/access.json. Restore it before building.')
    chars='ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnpqrstuvwxyz23456789'
    with card.open('x') as f:
        json.dump(dict(ssid='CorsairLink',channel=149,
                       wifi=''.join(secrets.choice(chars) for _ in range(16))),f,indent=2)
v=json.loads(card.read_text())
if card.is_symlink() or not card.is_file():
    raise SystemExit('Expected a regular local credential file.')
card.chmod(0o600)
if not (re.fullmatch('[A-Za-z0-9_-]{1,31}',v['ssid']) and re.fullmatch('[A-Za-z0-9_-]{8,40}',v['wifi'])
        and v['channel'] in (149,153,157,161)):
    raise SystemExit('Invalid private/access.json')
out=''.join('#define CL_'+k.upper()+' '+json.dumps(v[k])+'\n' for k in ('ssid','channel','wifi'))
# A random, non-secret build marker lets the packager match card and image.
# Do not rely on finding literal passwords in an optimized object file.
p=Path('main/access.h')
prefix='#define CL_BUILD_STAMP "CL-CONFIG-'
existing = p.read_text() if p.exists() else ''
if not re.fullmatch(re.escape(out + prefix) + r'[0-9a-f]{32}"\n',existing):
    out += prefix + secrets.token_hex(16) + '"\n'
    if p.exists():
        from shutil import copy2
        copy2(p,folder/('access.h.bak-'+secrets.token_hex(4)))
    tmp=p.with_suffix('.tmp')
    tmp.write_text(out)
    tmp.replace(p)
# Sign app images using this installation's own offline private key. No fuse operations.
key = folder / 'ota-owner.pem'
pin = folder / 'owner-public.sha256'
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.hazmat.primitives import serialization
from hashlib import sha256
if not key.exists():
    if pin.exists():
        raise SystemExit('Missing owner key. Restore the original private/ before building.')
    k = rsa.generate_private_key(public_exponent=65537, key_size=3072)
    pem = k.private_bytes(serialization.Encoding.PEM,
                          serialization.PrivateFormat.TraditionalOpenSSL,
                          serialization.NoEncryption())
    with key.open('xb') as fp:
        fp.write(pem)
        fp.flush()
        os.fsync(fp.fileno())
    print('Created a new local OTA signing key. Back up private/ offline.')
if key.is_symlink() or not key.is_file() or key.stat().st_size < 1024:
    raise SystemExit("Invalid owner key. Restore private/ from your offline backup.")
owner_key = serialization.load_pem_private_key(key.read_bytes(), None)
if not (isinstance(owner_key,rsa.RSAPrivateKey) and owner_key.key_size == 3072):
    raise SystemExit('Expected the original local RSA-3072 key.')
public = owner_key.public_key().public_bytes(serialization.Encoding.DER,
                                            serialization.PublicFormat.SubjectPublicKeyInfo)
fingerprint = sha256(public).hexdigest()
if pin.exists():
    if pin.read_text().strip() != fingerprint:
        raise SystemExit('Owner key changed; restore the original private/ before building.')
else:
    with pin.open('x') as f:
        f.write(fingerprint+'\n')
key.chmod(0o600)
folder.chmod(0o700)
print('Ready: local configuration and owner key (never distribute private/).')
