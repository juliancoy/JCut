"""Check local report players, links and the new full-recording downloads."""
import argparse
import hashlib
import json
from pathlib import Path

import soundfile as sf
from playwright.sync_api import sync_playwright

p = argparse.ArgumentParser()
p.add_argument('--mode', choices=('previews','full'), required=True)
p.add_argument('--expected-full', type=int, default=3)
p.add_argument('--only-stem', help='Validate only newly added full audio after earlier downloads passed')
a = p.parse_args()
root = Path('/mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121')
report = root/'analysis/phone_restored_20261123/report.html'
data = json.loads(report.with_name('measurements.json').read_text())
selected = ([v for row in data['excerpts'] for v in row['variants']] if a.mode=='previews' else data['full_recordings'])
if a.mode=='full':
    assert len(selected)==a.expected_full
    if a.only_stem:
        selected = [row for row in selected if Path(row['output']).name.startswith(a.only_stem+'_loiacono')]
        assert selected
checks = []
with sync_playwright() as pw:
    installed = sorted(Path.home().glob('.cache/ms-playwright/chromium_headless_shell-*/chrome-headless-shell-linux64/chrome-headless-shell'))
    browser = pw.chromium.launch(headless=True, **({'executable_path':str(installed[-1])} if installed else {}))
    page = browser.new_page(viewport={'width':1280,'height':1000})
    errors = []
    page.on('pageerror', lambda e:errors.append(str(e)))
    page.goto(report.as_uri())
    for entry in selected:
        path = Path(entry['path'] if a.mode=='previews' else entry['output'])
        info = sf.info(path)
        locator = page.locator('audio').filter()
        result = page.evaluate('''async ({url, duration}) => {
          const a = [...document.querySelectorAll('audio')].find(a => a.src === url);
          if (!a) throw new Error('Missing audio player: '+url);
          a.preload='metadata';
          await new Promise((resolve,reject) => {
            a.onloadedmetadata=resolve;
            a.onerror=()=>reject(new Error('Cannot decode '+url));
            a.load();
          });
          if(Math.abs(a.duration-duration)>.001) throw new Error('Wrong duration');
          return {duration:a.duration, readyState:a.readyState};
        }''', {'url':path.as_uri(),'duration':info.duration})
        if a.mode=='full':
            assert page.locator('a[download]').evaluate_all('(as) => as.map(a=>a.href)').count(path.as_uri())==1
            original = root.parent/'audio_review_20261121/originals'/path.name.replace('_loiacono_phone_master','')
            original_info = sf.info(original)
            assert (info.frames,info.channels,info.samplerate,info.subtype)==(original_info.frames,2,48000,'PCM_24')
        checks.append(dict(path=str(path),duration=result['duration'],channels=info.channels,playable=True))
    # A real user gesture starts the first visible selected player.
    first_path = Path(selected[0]['path'] if a.mode=='previews' else selected[0]['output'])
    handle = page.locator(f'audio[src$="{first_path.name}"]').first
    handle.scroll_into_view_if_needed()
    box = handle.bounding_box()
    page.mouse.click(box['x']+18,box['y']+box['height']/2)
    page.wait_for_function('(url)=>[...document.querySelectorAll("audio")].find(a=>a.src===url).currentTime>.2', arg=first_path.as_uri())
    handle.evaluate('(a)=>a.pause()')
    assert not errors, errors
    page.evaluate('window.scrollTo(0,0)')
    page.screenshot(path=str(report.with_name('browser-'+a.mode+'.png')))
    browser.close()
print(json.dumps(dict(mode=a.mode,report_sha256=hashlib.sha256(report.read_bytes()).hexdigest(),checks=checks,page_errors=errors), indent=2))
