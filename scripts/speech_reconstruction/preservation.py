"""Conservative residual gate for the experimental speech proposal.

The proposed waveform correction is an estimate, not a calibrated speech/noise
probability. Small corrections are discarded; large corrections fade in over a
200 ms energy context. This protects good speech at the cost of less cleanup
under speech. No normalization, frequency transform, or file-specific bypass.
"""
import numpy as np

START, END, WINDOW = .6, .9, 9600


def preserve_clean(original, proposal, start=START, end=END, window=WINDOW):
    if not 0 < start < end or window < 2 or window % 2:
        raise ValueError('Invalid preservation gate configuration')
    x, y = np.asarray(original), np.asarray(proposal)
    if x.ndim != 1 or x.shape != y.shape or not len(x):
        raise ValueError('Expected matching nonempty mono signals')
    if not np.isfinite(x).all() or not np.isfinite(y).all():
        raise ValueError('Nonfinite preservation input')
    x64 = x.astype('float64')
    delta = y.astype('float64')-x64
    # Centered, truncated windows at recording endpoints. No chunk resets.
    index = np.arange(len(x))
    left = np.maximum(0, index-window//2)
    right = np.minimum(len(x), index+window//2)
    def energy(v):
        prefix = np.r_[0., np.cumsum(v*v, dtype='float64')]
        return np.maximum(0., prefix[right]-prefix[left])
    ratio = np.sqrt(energy(delta)/np.maximum(energy(x64), 1e-20))
    u = np.clip((ratio-start)/(end-start), 0, 1)
    gate = u*u*(3-2*u)
    return (x64+gate*delta).astype('float32'), gate
