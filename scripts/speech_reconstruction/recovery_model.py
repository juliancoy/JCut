"""Waveform residual reconstruction with phase correction and long context.

Independent of the magnitude-only Loiacono denoiser. No pretrained weights,
FFT, or resynthesized transcript. Zero input yields exact zero by construction.
"""
import torch
import struct
from pathlib import Path
from torch import nn
from torch.nn import functional as F

RATE = 48000
ALIGN = 64
HALO = 12288


class RecoveryNet(nn.Module):
    def __init__(self, edge_kernel=65):
        super().__init__()
        self.stem = nn.Conv1d(1, 16, edge_kernel, padding=edge_kernel//2, bias=False)
        self.down = nn.ModuleList([nn.Conv1d(a,b,8,stride=4,padding=2,bias=False)
                                  for a,b in [(16,32),(32,48),(48,64)]])
        self.context = nn.ModuleList([nn.Conv1d(64,64,3,padding=d,dilation=d,bias=False)
                                     for d in (1,2,4,8,16,32,64)])
        self.up = nn.ModuleList([nn.ConvTranspose1d(a,b,8,stride=4,padding=2,bias=False)
                                for a,b in [(64,48),(48,32),(32,16)]])
        self.merge = nn.ModuleList([nn.Conv1d(c*2,c,3,padding=1,bias=False) for c in (48,32,16)])
        self.head = nn.Conv1d(16,1,edge_kernel,padding=edge_kernel//2,bias=False)
        nn.init.zeros_(self.head.weight)

    def forward(self, x):
        n=x.shape[-1]
        x=F.pad(x,(0,(-n)%ALIGN))
        h=F.leaky_relu(self.stem(x),.1);skips=[]
        for layer in self.down:
            skips.append(h);h=F.leaky_relu(layer(h),.1)
        for layer in self.context:
            h=h+.2*F.leaky_relu(layer(h),.1)
        for up,merge,skip in zip(self.up,self.merge,reversed(skips)):
            h=F.leaky_relu(up(h),.1)
            h=F.leaky_relu(merge(torch.cat((h,skip),1)),.1)
        return (x+self.head(h))[...,:n]


def restore(model, x, chunk=48000, endpoint_fade=False):
    """One recording-wide scale and aligned halo crops; duration is unchanged."""
    if x.ndim!=2 or x.shape[-1]==0:raise ValueError('Expected nonempty channels x samples')
    chunk=((chunk+ALIGN-1)//ALIGN)*ALIGN
    scale=x.square().mean(-1,keepdim=True).sqrt().clamp_min(1e-7)
    normalized=x/scale
    pieces=[]
    for start in range(0,x.shape[-1],chunk):
        stop=min(start+chunk,x.shape[-1]);left=max(0,start-HALO);right=min(x.shape[-1],stop+HALO)
        y=model(normalized[:,None,left:right])[:,0]
        pieces.append(y[:,start-left:stop-left])
    y=torch.cat(pieces,-1)*scale
    if endpoint_fade:
        # Confidence falls where the noncausal model lacks its real context.
        # Apply at recording endpoints only, never at internal tile boundaries.
        t=torch.arange(x.shape[-1],device=x.device,dtype=x.dtype)
        distance=torch.minimum(t,x.shape[-1]-1-t)/HALO
        envelope=.5-.5*torch.cos(torch.pi*distance.clamp(0,1))
        y=x+(y-x)*envelope
    return y


def export_ncnn(model,prefix,endpoint_fade=False):
    """Explicit FP32 export; ncnn convolutions treat time as image width."""
    nodes=[];weights=bytearray()
    def add(kind,name,inputs,params=''):
        nodes.append([kind,name,list(inputs),name,params]);return name
    def conv(layer,name,src,activation=True):
        nonlocal weights
        deconv=isinstance(layer,nn.ConvTranspose1d)
        w=layer.weight.detach().cpu().numpy()
        if deconv:w=w.transpose(1,0,2)
        w=w.astype('<f4').copy();weights+=struct.pack('<I',0)+w.tobytes()
        params=f'0={layer.out_channels} 1={layer.kernel_size[0]} 11=1 2={layer.dilation[0]} 12=1 3={layer.stride[0]} 13=1 4={layer.padding[0]} 14=0 5=0 6={w.size}'
        if activation:params+=' 9=2 -23310=1,0.1'
        return add('Deconvolution' if deconv else 'Convolution',name,[src],params)
    h=conv(model.stem,'stem','wave');skips=[]
    for i,l in enumerate(model.down):skips.append(h);h=conv(l,f'down{i}',h)
    for i,l in enumerate(model.context):
        out=conv(l,f'context{i}',h)
        # ncnn text arrays infer each element's type from its spelling: 1.0
        # must be a float, otherwise its integer bits are read as a tiny float.
        h=add('Eltwise',f'residual{i}',[h,out],'0=1 -23301=2,1.0,0.2')
    for i,(u,m,s) in enumerate(zip(model.up,model.merge,reversed(skips))):
        h=conv(u,f'up{i}',h);h=add('Concat',f'concat{i}',[h,s],'0=0');h=conv(m,f'merge{i}',h)
    h=conv(model.head,'correction',h,False)
    add('Eltwise','restored',['wave',h],'0=1')
    # Explicit fan-out protects reused encoder/context buffers in light mode.
    uses={}
    for node in nodes:
        for src in node[2]:uses[src]=uses.get(src,0)+1
    lines=[];blobs=0;counts={}
    def emit(kind,name,ins,out,params=''):
        nonlocal blobs
        lines.append(f'{kind} {name} {len(ins)} {len(out)} '+ ' '.join(ins+out)+(' '+params if params else ''));blobs+=len(out)
    def split(out):
        if uses.get(out,0)>1:emit('Split',out+'_split',[out],[f'{out}_{i}' for i in range(uses[out])])
    emit('Input','input',[],['wave']);split('wave')
    for kind,name,ins,out,params in nodes:
        actual=[]
        for src in ins:
            idx=counts.get(src,0);counts[src]=idx+1
            actual.append(f'{src}_{idx}' if uses[src]>1 else src)
        emit(kind,name,actual,[out],params);split(out)
    prefix=Path(prefix)
    prefix.with_suffix('.param').write_text(f'7767517\n{len(lines)} {blobs}\n'+'\n'.join(lines)+'\n')
    prefix.with_suffix('.bin').write_bytes(weights)
    prefix.with_suffix('.meta').write_text(f'JCUT_WAVEFORM_V{2 if endpoint_fade else 1} {RATE} {ALIGN} {HALO}\n')
