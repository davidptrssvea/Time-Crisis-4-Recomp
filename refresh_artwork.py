"""Refresh release hashes only after reviewing a deliberate artwork change."""
from pathlib import Path
import hashlib, json, re
base=Path(__file__).resolve().parent
st=base/'system256'
ids=re.findall(r'0x([0-9a-f]{8})u,(\d+),(\d+),',(st/'royale/tc4_ui_ids.inl').read_text())
items={'hd-ui/'+name+'.rgba':int(w)*int(h)*100 for name,w,h in ids}
if len(items)!=45 or len(ids)!=45:
    raise ValueError('Expected exactly 45 HUD sheets')
items['arcade-safe-r12/solo.rgba']=1254*1254*4
manifest={}
for name,size in items.items():
    data=(st/name).read_bytes()
    if len(data)!=size or (name.startswith('hd-ui/') and max(data[3::4]) not in (64,128)):
        raise ValueError('Unexpected dimensions or alpha range in '+name)
    manifest[name]=[size,hashlib.sha256(data).hexdigest()]
(base/'installer/artwork.json').write_text(json.dumps(manifest,indent=2,sort_keys=True)+'\n')
