"""Audit estimated high-band envelopes separately from exact waveform fidelity."""
import argparse,json
from pathlib import Path
import numpy as np
import soundfile as sf

p=argparse.ArgumentParser();p.add_argument('--evaluation',type=Path,required=True);a=p.parse_args()
rows=json.loads((a.evaluation/'metrics.json').read_text());frequency=np.geomspace(4000,16000,16)
t=(np.arange(1024)-511.5)/48000;window=np.hanning(1025)[:-1]
angle=2*np.pi*frequency[:,None]*t[None]
bank=np.concatenate((np.cos(angle),np.sin(angle)))*window/window.sum()
def envelope(x):
    z=np.lib.stride_tricks.sliding_window_view(x,1024)[::256]@bank.T
    return np.sqrt(z[:,:16]**2+z[:,16:]**2+1e-10)
results=[]
for kind in ('bandwidth','bandwidth_hard','combined','noisy_combined'):
    for clip in sorted({r['clip'] for r in rows if r['kind']==kind}):
        selected={r['method']:r for r in rows if r['kind']==kind and r['clip']==clip}
        ref,_=sf.read(a.evaluation/selected['Reference']['raw_file']);scale=max(np.sqrt(np.mean(ref**2)),1e-7)
        target=envelope(ref/scale)
        for method in ('Input','Reconstructed'):
            x,_=sf.read(a.evaluation/selected[method]['raw_file']);pred=envelope(x/scale)
            results.append(dict(clip=clip,kind=kind,method=method,
                log_envelope_error=float(np.mean(abs(np.log(pred+.001)-np.log(target+.001)))),
                high_band_energy_ratio=float(np.mean(pred**2)/max(np.mean(target**2),1e-12))))
summary={}
for kind in sorted({r['kind'] for r in results}):
    summary[kind]={method:{key:float(np.mean([r[key] for r in results if r['kind']==kind and r['method']==method])) for key in ('log_envelope_error','high_band_energy_ratio')} for method in ('Input','Reconstructed')}
(a.evaluation/'band_envelopes.json').write_text(json.dumps(dict(summary=summary,measurements=results,
    method='16 direct quadrature projections at 4–16kHz, 1024-sample Hann window, 256-sample hop; log amplitude floor 0.001 after common reference-RMS scaling',
    limitation='Envelope agreement measures estimated spectral detail, not recovery of original missing phase or words.'),indent=2))
print(json.dumps(summary,indent=2))
