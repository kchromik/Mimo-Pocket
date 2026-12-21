"""Build a signed Mimo Pocket 1.46C update. Keep the signing key outside the repo."""
import hashlib, json, re, struct, subprocess, sys
from pathlib import Path
root=Path(__file__).resolve().parents[1]
header=(root/'firmware/MimoPocket/RoundRelease.h').read_text()
release=int(re.search(r'#define MIMO_RELEASE (\d+)',header)[1])
key=Path(sys.argv[1])
if key.stat().st_mode & 0o077:
    raise SystemExit("Require owner-only key permissions")
der=subprocess.check_output(['openssl','pkey','-in',key,'-pubout','-outform','DER'])
if der!=bytes(map(int,header.split('{')[1].split('}')[0].split(','))):
    raise SystemExit('Wrong signing key')
out=root/'build/round'
image=(out/'MimoPocket.ino.bin').read_bytes()
if not (1024<len(image)<=0x290000 and image[0]==233 and image[12:14]==bytes([9,0])
        and hashlib.sha256(image[:-32]).digest()==image[-32:] and b'PANEL412' in image
        and b'/api/firmware' in image and der in image
        and b'ota_1' in (out/'MimoPocket.ino.partitions.bin').read_bytes()):
    raise SystemExit('Wrong image')
payload=struct.pack('<8sII',b'MIMO146C',release,len(image))+image
signature=subprocess.check_output(['openssl','dgst','-sha256','-sign',key],input=payload)
(out/'Mimo-Pocket.mimo').write_bytes(payload+signature)
(out/'ota.json').write_text(json.dumps({'release':release,'model':'MIMO146C'})+'\n')
