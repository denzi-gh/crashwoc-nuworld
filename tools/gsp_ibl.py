"""GGX-prefilter a GSP cubemap offline and bind it as the scene's specular IBL.

python tools/gsp_ibl.py scene.GSP --cube 4 --output lit.GSP --size 64 --samples 128
Input: RGBA8 colour cube (display gamma 2.2), or DATA RGBA16F linear-radiance cube.
Output: a new DATA RGBA16F cube and ENVM; existing material and water bindings remain intact.
"""
from __future__ import annotations

import argparse
import math
import struct

from gsp_assets import Scene, TEXTURE


def unit(v):
    length = math.sqrt(sum(x*x for x in v))
    return tuple(x/length for x in v)


def direction(face, u, v):
    return unit(((1,-v,-u),(-1,-v,u),(u,1,v),(u,-1,-v),(u,-v,1),(-u,-v,-1))[face])


def coordinates(d):
    x,y,z = d
    ax,ay,az = abs(x),abs(y),abs(z)
    if ax >= ay and ax >= az:
        return (0,-z/ax,-y/ax) if x >= 0 else (1,z/ax,-y/ax)
    if ay >= az:
        return (2,x/ay,z/ay) if y >= 0 else (3,x/ay,-z/ay)
    return (4,x/az,-y/az) if z >= 0 else (5,-x/az,-y/az)


def sample(cube, size, ray):
    face,u,v = coordinates(ray)
    x = (u+1)*0.5*size-0.5
    y = (v+1)*0.5*size-0.5
    ix,iy = math.floor(x),math.floor(y)
    fx,fy = x-ix,y-iy
    result = [0.0]*3
    for dy in (0,1):
        for dx in (0,1):
            xx,yy = ix+dx,iy+dy
            f = face
            if not (0 <= xx < size and 0 <= yy < size):
                f,uu,vv = coordinates(direction(face,2*(xx+0.5)/size-1,2*(yy+0.5)/size-1))
                xx,yy = int((uu+1)*0.5*size),int((vv+1)*0.5*size)
            xx,yy = max(0,min(size-1,xx)),max(0,min(size-1,yy))
            w = (fx if dx else 1-fx)*(fy if dy else 1-fy)
            for c in range(3):
                result[c] += cube[(f*size*size+yy*size+xx)*3+c]*w
    return result


def radical_inverse(i):
    value, weight = 0.0,0.5
    while i:
        value += (i&1)*weight
        weight *= 0.5
        i >>= 1
    return value


def prefilter(cube, source_size, size, samples):
    levels = size.bit_length()
    out = bytearray()
    for level in range(levels):
        side = max(1,size >> level)
        rough = level/max(levels-1,1)
        a2 = max(rough**4,1e-8)
        half_vectors = []
        for k in range(samples):
            phi,xi = 2*math.pi*k/samples,radical_inverse(k)
            z = math.sqrt((1-xi)/(1+(a2-1)*xi))
            s = math.sqrt(max(0,1-z*z))
            half_vectors.append((math.cos(phi)*s,math.sin(phi)*s,z))
        for face in range(6):
            for y in range(side):
                for x in range(side):
                    n = direction(face,2*(x+0.5)/side-1,2*(y+0.5)/side-1)
                    if level == 0:
                        value = sample(cube,source_size,n)
                    else:
                        # Orthonormal frame; importance-sampled GGX, N=V=reflection direction.
                        up = (0,0,1) if abs(n[2]) < 0.999 else (1,0,0)
                        t = unit((up[1]*n[2]-up[2]*n[1],up[2]*n[0]-up[0]*n[2],up[0]*n[1]-up[1]*n[0]))
                        b = (n[1]*t[2]-n[2]*t[1],n[2]*t[0]-n[0]*t[2],n[0]*t[1]-n[1]*t[0])
                        value,weight = [0.0]*3,0.0
                        for hx,hy,hz in half_vectors:
                            h = tuple(t[j]*hx+b[j]*hy+n[j]*hz for j in range(3))
                            ray = tuple(2*hz*h[j]-n[j] for j in range(3))
                            nl = max(0,2*hz*hz-1)
                            if nl:
                                colour = sample(cube,source_size,ray)
                                for j in range(3):
                                    value[j] += colour[j]*nl
                                weight += nl
                        value = [v/max(weight,1e-9) for v in value]
                    out.extend(struct.pack('<4e',*value,1.0))
    return bytes(out),levels


def bake(scene, index, size=64, samples=128, strength=1.0, yaw=0.0, bind=True):
    if size < 2 or size > 512 or size & (size-1) or not 1 <= samples <= 4096:
        raise ValueError('size must be a power of two in 2..512; samples in 1..4096')
    if not math.isfinite(strength) or strength < 0 or not math.isfinite(yaw):
        raise ValueError('invalid strength or rotation')
    rows,stride = scene.table(b'TEXR',32)
    if not 0 <= index < len(rows):
        raise ValueError('cubemap texture index outside TEXR')
    _,w,h,fmt,_,flags,reserved,_,at,n,reserved2 = TEXTURE.unpack_from(rows[index])
    if w != h or not w or not flags & 1 or fmt not in (1,2) or (fmt == 2 and not flags & 2):
        raise ValueError('expected an RGBA8 colour or linear DATA RGBA16F cubemap')
    data = scene.blocks[b'TEXD'][2]
    count = 6*w*w
    needed = count*(8 if fmt == 2 else 4)
    if at+needed > len(data) or needed > n:
        raise ValueError('truncated cubemap')
    values = struct.iter_unpack('<4e' if fmt == 2 else '<4B',data[at:at+needed])
    cube = []
    for value in values:
        for v in value[:3]:
            v = v if fmt == 2 else (v/255.0 if flags & 2 else (v/255.0)**2.2)
            if not math.isfinite(v) or not 0 <= v <= 65504:
                raise ValueError('cubemap radiance must be finite and in 0..65504')
            cube.append(v)
    filtered,levels = prefilter(cube,w,size,samples)
    blob = data+bytes(-len(data)%4)
    offset = len(blob)
    scene.set(b'TEXD',blob+filtered)
    strings = scene.blocks.get(b'STRS',(1,0,b'\0'))[2]
    names = set()
    for existing in rows:
        ref = struct.unpack_from('<I',existing)[0]
        if ref < len(strings):
            end = strings.find(b'\0',ref)
            if end >= 0:
                names.add(strings[ref:end])
    suffix = len(rows)
    name = f'ibl.filtered.{suffix}'.encode()
    while name in names:
        suffix += 1
        name = f'ibl.filtered.{suffix}'.encode()
    name_at = len(strings)
    scene.set(b'STRS',strings+name+b'\0')
    row = TEXTURE.pack(name_at,size,size,2,levels,3,0,1.0,offset,len(filtered),0)
    rows.append(row+bytes(stride-32))
    scene.set_table(b'TEXR',rows,stride)
    if bind:
        scene.set_table(b'ENVM',[struct.pack('<IffI',len(rows)-1,strength,math.radians(yaw),0)],16)
    return len(rows)-1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('scene')
    parser.add_argument('--cube',type=int,required=True)
    parser.add_argument('--output',required=True)
    parser.add_argument('--size',type=int,default=64)
    parser.add_argument('--samples',type=int,default=128)
    parser.add_argument('--strength',type=float,default=1.0)
    parser.add_argument('--yaw',type=float,default=0.0,help='world Y rotation, degrees')
    args = parser.parse_args()
    try:
        scene = Scene.read(args.scene)
        bake(scene,args.cube,args.size,args.samples,args.strength,args.yaw)
        scene.write(args.output)
    except (ValueError,OverflowError,OSError,struct.error) as error:
        parser.exit(1,f'{error}\n')


if __name__ == '__main__':
    main()
