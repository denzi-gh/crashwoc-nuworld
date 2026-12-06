"""Prepare local, box-projected specular probes in a GSP 1.0 scene.

python tools/gsp_probes.py scene.GSP probes.json --output lit.GSP --size 64 --samples 128
JSON: {"probes":[{"name":"room","cube":4,"position":[0,2,0],
                  "bounds":[-5,0,-5,5,4,5],"blend":1,"strength":1,"yaw":0,"priority":0}]}
Source cubes are GGX-prefiltered offline. Set "prefiltered":true to reuse an already filtered DATA RGBA16F cube.
World bounds define both influence and projection. Existing ENVM and unrelated scene data are preserved.
"""
from __future__ import annotations
import argparse
import json
import math
import struct
from pathlib import Path
from gsp_assets import Scene, TEXTURE
from gsp_ibl import bake
from gsp_visibility import finite


def attach(scene, config, size=64, samples=128):
    probes=config['probes']
    if len(probes)>64:
        raise ValueError('at most 64 local probes are supported')
    names=set();rows=[];filtered={}
    # Validate the author data before filtering any cubemap.
    parameters=[]
    for p in probes:
        name=p['name']
        if not isinstance(name,str) or not name or '\0' in name or name in names:
            raise ValueError('probe names must be nonempty and unique')
        names.add(name)
        position=finite(p['position'],3);box=finite(p['bounds'],6)
        finite([box[j+3]-box[j] for j in range(3)],3)
        strength,blend,yaw=finite([p.get('strength',1),p.get('blend',0),p.get('yaw',0)],3)
        if strength<0 or blend<0 or any(not box[j]<position[j]<box[j+3] or blend>(box[j+3]-box[j])*0.5 for j in range(3)):
            raise ValueError('capture must be inside bounds; strength/blend must be nonnegative and blend must fit the box')
        priority=p.get('priority',0);index=p['cube'];prefiltered=p.get('prefiltered',False)
        if not isinstance(priority,int) or isinstance(priority,bool) or not -(2**31)<=priority<2**31:
            raise ValueError('priority must be a signed 32-bit integer')
        if not isinstance(index,int) or isinstance(index,bool) or not isinstance(prefiltered,bool):
            raise ValueError('cube must be a texture index; prefiltered must be a boolean')
        parameters.append((name,index,position,box,strength,blend,yaw,priority,prefiltered))
    for name,index,position,box,strength,blend,yaw,priority,prefiltered in parameters:
        if not prefiltered:
            if index not in filtered:
                filtered[index]=bake(scene,index,size,samples,bind=False)
            index=filtered[index]
        textures,_=scene.table(b'TEXR',32)
        if not 0<=index<len(textures):
            raise ValueError('probe texture index outside TEXR')
        _,w,h,fmt,levels,flags,_,_,at,n,_=TEXTURE.unpack_from(textures[index])
        if not w or w!=h or w & (w-1) or fmt!=2 or flags!=3 or levels!=w.bit_length():
            raise ValueError('probe requires a complete GGX-prefiltered linear DATA RGBA16F cube')
        expected=sum(max(1,w>>l)**2*6*8 for l in range(levels))
        data=scene.blocks[b'TEXD'][2]
        if n!=expected or at+n>len(data):
            raise ValueError('truncated probe cubemap')
        for pixel in struct.iter_unpack('<4e',data[at:at+n]):
            if any(not math.isfinite(v) for v in pixel) or any(v<0 for v in pixel[:3]):
                raise ValueError('probe contains invalid radiance')
        strings=scene.blocks[b'STRS'][2];name_at=len(strings)
        scene.set(b'STRS',strings+name.encode('utf-8')+b'\0')
        rows.append(struct.pack('<II3ff6fffiI',name_at,index,*position,strength,*box,blend,math.radians(yaw),priority,0))
    scene.set_table(b'PROB',rows,64)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('scene');p.add_argument('config');p.add_argument('--output',required=True)
    p.add_argument('--size',type=int,default=64);p.add_argument('--samples',type=int,default=128)
    args=p.parse_args()
    try:
        scene=Scene.read(args.scene)
        attach(scene,json.loads(Path(args.config).read_text(encoding='utf-8')),args.size,args.samples)
        scene.write(args.output)
    except (ValueError,KeyError,TypeError,OverflowError,OSError,struct.error) as error:
        p.exit(1,f'{error}\n')


if __name__=='__main__':
    main()
