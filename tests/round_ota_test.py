"""Verify the shipped P-256 signature, signed layout and image hash offline."""
import hashlib, re, struct, subprocess,tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]
src=(root/'firmware/MimoPocket/RoundRelease.h').read_text()
key=bytes(map(int,src.split('{')[1].split('}')[0].split(',')))
version=int(re.search(r'#define MIMO_RELEASE (\d+)',src)[1])
d=root/'build/round'
package=(d/'Mimo-Pocket.mimo').read_bytes()
model,v,n=struct.unpack_from('<8sII',package)
assert model==b'MIMO146C' and v==version and 1024<n<=0x290000
image=package[16:16+n]
assert image==(d/'MimoPocket.ino.bin').read_bytes()
assert hashlib.sha256(image[:-32]).digest()==image[-32:]
assert key in image
with tempfile.TemporaryDirectory() as work:
    pem=Path(work)/'pub.pem'
    sig=Path(work)/'sig'
    sig.write_bytes(package[16+n:])
    subprocess.run(['openssl','pkey','-pubin','-inform','DER','-out',pem],input=key,check=True)
    for i in [None,0,8,16,n]:
        body=bytearray(package[:16+n])
        if i is not None: body[i]^=1
        check=subprocess.run(['openssl','dgst','-sha256','-verify',pem,'-signature',sig],input=body,capture_output=True)
        assert (check.returncode==0)==(i is None)
print('Signature verified, modified model, version and image rejected')
