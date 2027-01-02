"""Verify the restored constant-budget capture against the archived 100 windows."""
from pathlib import Path
import io, zipfile
import numpy as np
import pandas as pd
root = Path(__file__).resolve().parent
with zipfile.ZipFile(root/'Heltec_Data.zip') as z:
    d = pd.read_csv(io.BytesIO(z.read('Data/Wave5/flat_groups.csv')))
x = pd.read_csv(root/'restored/1587.csv', usecols=['avg']).avg.to_numpy()
if len(x)!=9647250 or not np.isfinite(x).all():
    raise ValueError('Sample count or missing value')
a,b = np.flatnonzero(np.diff(np.r_[False,x<12,False])).reshape(-1,2).T
markers = b[(b-a>1400)&(b-a<1600)]
if len(markers)!=100 or len(d)!=100 or (d.k>=0).sum()!=90:
    raise ValueError('Segment count')
# In the flat archive start_ms is the start of the full 90 s segment.
starts = d.start_ms.to_numpy(dtype=int)
aligned = markers + np.rint(d.offset_us.to_numpy()/1000).astype(int)
if np.max(np.abs(aligned - starts))>1:
    raise ValueError('Marker alignment')
means = []
for start in starts:
    w = x[start+15000:start+75000]
    if len(w)!=60000 or w.min()<=12:
        raise ValueError('Invalid measurement window')
    means.append(w.mean())
means = np.array(means)
np.testing.assert_allclose(means,d.avg_mA,rtol=0,atol=1e-9)
np.testing.assert_allclose(means*3.30*60/1000,d.measured_J,rtol=0,atol=1e-9)
print('100/100 windows verified: 90 active, 10 idle')

alternate = np.array([x[s+15000:s+75000].mean() for s in aligned])
print('One-sample differences:',np.count_nonzero(starts-aligned))
print('Peak absolute change in energy (microjoules):', np.max(np.abs(alternate-means))*198000)
