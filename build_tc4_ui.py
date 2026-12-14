from pathlib import Path
import base64,re
from playwright.sync_api import sync_playwright
base=Path(__file__).resolve().parent/'system256'
src=base/'royale'
out=base/'hd-ui'
out.mkdir(exist_ok=True)
with sync_playwright() as pw:
    browser=pw.chromium.launch(headless=True)
    page=browser.new_page()
    page.add_script_tag(path=str(src/'tc4_ui_vectors.js'))
    sheets=re.findall(r'0x([0-9a-f]{8})u,(\d+),(\d+),',(src/'tc4_ui_ids.inl').read_text())
    for name,w,h in sheets:
        data=base64.b64decode(page.evaluate("args => renderHud(...args)",[name,int(w),int(h)]))
        assert len(data)==int(w)*int(h)*100 and max(data[3::4]) in (64,128)
        temp=out/(name+'.tmp')
        temp.write_bytes(data)
        temp.replace(out/(name+'.rgba'))
    browser.close()
    print('Rendered',len(sheets),'HD sheets')
