"""Check generated review links and playable audio before linking the report."""
import argparse,json
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import urlsplit,unquote
import numpy as np
import soundfile as sf

p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True);a=p.parse_args()
class Links(HTMLParser):
    def __init__(self):super().__init__();self.links=[];self.audio=[]
    def handle_starttag(self,tag,attrs):
        attrs=dict(attrs)
        for key in ('href','src'):
            if key in attrs:self.links.append(attrs[key])
        if tag=='audio':self.audio.append(attrs['src'])
reports=[a.output/'report.html',a.output/'clean/report.html',a.output/'suppression/report.html']
audios=set();links=0
for report in reports:
    parser=Links();parser.feed(report.read_text())
    for ref in parser.links:
        url=urlsplit(ref)
        if url.scheme or not url.path:continue
        path=report.parent/unquote(url.path)
        if not path.exists():raise RuntimeError('Broken report link: '+str(path))
        links+=1
    for ref in parser.audio:audios.add(report.parent/ref)
for path in audios:
    x,sr=sf.read(path,dtype='float32',always_2d=True)
    if sr!=48000 or not len(x) or not np.isfinite(x).all() or np.max(abs(x))>=1:
        raise RuntimeError('Invalid listening audio: '+str(path))
# Independently check that clean rows use one common playback gain. The raw
# waveforms retain the real model changes, including attenuation.
for i in range(12):
    for level in (-20,-38):
        gains=[]
        for method in ('original','previous','revised'):
            stem=a.output/'clean'/f'{i}_{level}_{method}'
            raw,_=sf.read(str(stem)+'_raw.wav',dtype='float64')
            listen,_=sf.read(str(stem)+'.wav',dtype='float64')
            if raw.shape!=listen.shape:raise RuntimeError('Listening length changed')
            gain=float(np.dot(raw,listen)/np.dot(raw,raw));gains.append(gain)
            if np.max(abs(listen-gain*raw))>5e-7:raise RuntimeError('Nonlinear audition processing')
        if max(gains)-min(gains)>1e-4:raise RuntimeError('Clean auditions independently normalized')
result=dict(reports=len(reports),local_links_checked=links,audio_files_checked=len(audios),clean_rows_with_verified_common_gain=24,result='passed')
(a.output/'audit.json').write_text(json.dumps(result,indent=2));print(json.dumps(result))
