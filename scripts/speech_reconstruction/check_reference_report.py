"""Verify references, decodable players, and identical gain across comparisons."""
import argparse,json
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import urlsplit,unquote
import numpy as np
import soundfile as sf
from playwright.sync_api import sync_playwright

p=argparse.ArgumentParser();p.add_argument('--report',type=Path,required=True);a=p.parse_args()
a.report=a.report.resolve()
class Links(HTMLParser):
    def __init__(self):super().__init__();self.links=[];self.audio=[]
    def handle_starttag(self,tag,attrs):
        attrs=dict(attrs)
        for k in ('href','src'):
            if k in attrs:self.links.append(attrs[k])
        if tag=='audio':self.audio.append(attrs['src'])
parser=Links();parser.feed(a.report.read_text())
for ref in parser.links:
    u=urlsplit(ref)
    if not u.scheme and u.path:assert (a.report.parent/unquote(u.path)).exists(),ref
for ref in parser.audio:
    x,sr=sf.read(a.report.parent/ref)
    assert sr==48000 and len(x)>0 and np.isfinite(x).all() and abs(x).max()<1,ref
metrics=a.report.parent/'metrics.json'
if metrics.exists():
    groups={}
    for row in json.loads(metrics.read_text()):
        if 'raw_file' not in row:continue
        x,_=sf.read(a.report.parent/row['raw_file']);y,_=sf.read(a.report.parent/row['audition_file'])
        assert x.shape==y.shape
        assert abs(y-x*row['audition_gain']).max()<1e-6
        key=(row['clip'],row['kind'])
        if key in groups:assert groups[key]==row['audition_gain']
        groups[key]=row['audition_gain']
with sync_playwright() as pw:
    installed=sorted(Path.home().glob('.cache/ms-playwright/chromium_headless_shell-*/chrome-headless-shell-linux64/chrome-headless-shell'))
    browser=pw.chromium.launch(headless=True,**({'executable_path':str(installed[-1])} if installed else {}))
    page=browser.new_page(viewport={'width':1280,'height':1000});errors=[]
    page.on('pageerror',lambda e:errors.append(str(e)))
    page.goto(a.report.as_uri())
    # Browser decode a representative player from each method, plus the last.
    indices=sorted({0,min(1,len(parser.audio)-1),min(2,len(parser.audio)-1),len(parser.audio)-1}) if parser.audio else []
    for index in indices:
        player=page.locator('audio').nth(index)
        actual=player.evaluate('''a=>new Promise((resolve,reject)=>{
          a.onloadedmetadata=()=>resolve(a.duration);
          a.onerror=()=>reject(Error('Audio decode failed'));
          a.preload='metadata'; a.load();
        })''')
        assert abs(actual-sf.info(a.report.parent/parser.audio[index]).duration)<.001
    if parser.audio:
        player=page.locator('audio').first;player.scroll_into_view_if_needed();box=player.bounding_box()
        page.mouse.click(box['x']+18,box['y']+box['height']/2)
        page.wait_for_function("document.querySelector('audio').currentTime>0.15")
        player.evaluate('(a)=>a.pause()')
    assert not errors,errors
    page.evaluate('window.scrollTo(0,0)');page.screenshot(path=str(a.report.with_name('browser.png')))
    browser.close()
result=dict(links=len(parser.links),audio_files=len(parser.audio),browser_playback=bool(parser.audio),status='passed')
a.report.with_name('report_check.json').write_text(json.dumps(result,indent=2));print(json.dumps(result))
