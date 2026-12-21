"""Offline regression for local import, tag, processing, vault and device-only delete."""
import io
import json
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch
import wave
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'companion'))
import server

items=[dict(id='1797594000-00000001',tag='Idee'),dict(id='1797594001-00000002')]
state=dict(deviceId='e83677bbc784',sd=True,storageReady=True,syncMode=True,revision=1)
audio=io.BytesIO()
with wave.open(audio,'wb') as wav:
    wav.setparams((1,2,16000,0,'NONE',''))
    wav.writeframes(bytes(32000))
class Recorder:
    def __init__(self,*args):pass
    def json(self,path,*args):
        return {'/api/status':state,'/api/recordings':items,'/api/output':{'release':10002}}[path]
    def open(self,path,fields=None,method=None):
        assert path.startswith('/api/audio?id=')
        if method=='DELETE':
            assert 'device='+state['deviceId'] in path and 'rev='+str(state['revision']) in path
            items.remove(next(i for i in items if i['id'] in path))
            state['revision']+=1
        f=io.BytesIO(b'{}' if method else audio.getvalue())
        f.status=200
        f.headers={'Content-Length':len(f.getvalue())}
        return f

with tempfile.TemporaryDirectory() as tmp, patch.object(server,'Recorder',Recorder), patch.object(server,'chatgpt_status',return_value='missing'), patch.object(server,'whisper_ready',return_value=True), patch.object(server,'transcribe',return_value={'text':'Lokaler Sprachtest'}):
    root=Path(tmp)
    lib=server.Library(root/'library')
    lib.configure(dict(host='192.168.4.1',auto=True,autoProcess=True,obsidianPath=tmp))
    lib.sync()
    assert len(lib.records())==2 and lib.processing_wake.is_set()
    for c in lib.records():lib.start_job(c['key'],'transcribe',automatic=True)
    lib.sync()
    assert server.export_notes(lib,root)['saved']==2
    assert len(list(root.glob('*.md')))==2
    assert any('#mimo-pocket/idee' in f.read_text() for f in root.glob('*.md'))
    first=next(root.glob('*.md'))
    first.write_text(first.read_text()+'Meine Ergänzung')
    snap=lib.device_library()
    ids=[item['id'] for item in snap['rows']]
    for changes in [dict(device='000000000000'),dict(revision=0),dict(ids=[]),dict(ids=[ids[0]]*2)]:
        try:lib.device_library({**snap,'ids':ids,**changes})
        except server.LibraryError:pass
        else:raise AssertionError(changes)
    assert len(items)==2
    assert lib.device_library({**snap,'ids':ids})=={'removed':2}
    lib.sync()
    assert not items and len(lib.records())==2 and all(c['transcribed'] for c in lib.records())
    assert server.export_notes(lib,root)['saved']==2
    assert first.read_text().endswith('Meine Ergänzung')
    print('Sync, tags, vault, idempotency, invalid selection and device-only deletion passed')
