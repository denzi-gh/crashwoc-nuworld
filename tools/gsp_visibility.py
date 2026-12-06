"""Attach world-space rooms, convex portals and optional authored PVS to a GSP 1.0 scene.

python tools/gsp_visibility.py scene.GSP rooms.json --output cells.GSP
JSON: {"rooms":[{"name":"hall","bounds":[minx,miny,minz,maxx,maxy,maxz],"nodes":["node0000"],
                  "pvs":["hall","corridor"]}],
       "portals":[{"name":"door","rooms":["hall","corridor"],"open":true,"points":[[x,y,z],...]}]}
PVS can be supplied per room. Otherwise it conservatively includes its entire connected component, treating
doors as open. This is a safe connectivity bake, not a geometric occlusion bake; runtime portal cones refine it.
Omit "portals" for PVS-only scenes. Nodes not assigned to a room always draw normally.
"""
from __future__ import annotations

import argparse
import json
import math
import struct
from gsp_assets import Scene


def finite(values, count):
    if len(values) != count or any(isinstance(v,bool) or not isinstance(v,(int,float)) or not math.isfinite(v) for v in values):
        raise ValueError(f'expected {count} finite numbers')
    try:
        return tuple(struct.unpack('<f',struct.pack('<f',v))[0] for v in values)
    except OverflowError as error:
        raise ValueError('number outside finite float32 range') from error


def attach(scene, config):
    rooms = config['rooms']
    portals = config.get('portals',[])
    if not 1 <= len(rooms) <= 4096 or len(portals) > 16384:
        raise ValueError('room/portal count exceeds runtime limits')
    if any(not isinstance(r['name'],str) or not r['name'] or '\0' in r['name'] for r in rooms):
        raise ValueError('room names must be nonempty strings without NUL')
    room_names = {r['name']:i for i,r in enumerate(rooms)}
    if len(room_names) != len(rooms):
        raise ValueError('room names must be nonempty and unique')
    nodes,_ = scene.table(b'NODE',72)
    strings = scene.blocks[b'STRS'][2]

    def text(at):
        if at == 0xffffffff:
            return None
        end = strings.find(b'\0',at)
        if not 0 <= at < len(strings) or end < 0:
            raise ValueError('invalid string reference')
        return strings[at:end].decode('utf-8')

    node_names = {text(struct.unpack_from('<I',r)[0]):i for i,r in enumerate(nodes)}
    bounds = [finite(r['bounds'],6) for r in rooms]
    memberships,room_rows = [],[]
    for r,box in zip(rooms,bounds):
        if any(box[j] >= box[j+3] for j in range(3)):
            raise ValueError('room bounds must be nonempty')
        members = []
        for node in r.get('nodes',[]):
            index = node_names[node] if isinstance(node,str) else node
            if not isinstance(index,int) or isinstance(index,bool) or not 0 <= index < len(nodes):
                raise ValueError('invalid room node reference')
            members.append(index)
        members = sorted(set(members))
        room_rows.append(struct.pack('<6fII',*box,len(memberships),len(members)))
        memberships.extend(members)
    strings = bytearray(strings)
    portal_rows,points,names = [],[],set()
    adjacency = [set() for _ in rooms]
    for p in portals:
        name = p['name']
        if not isinstance(name,str) or not name or '\0' in name or name in names:
            raise ValueError('portal names must be nonempty, unique strings')
        names.add(name)
        if not isinstance(p.get('open',True),bool):
            raise ValueError('portal open must be a boolean')
        if len(p['rooms']) != 2:
            raise ValueError('a portal connects two rooms')
        a,b = (room_names[n] for n in p['rooms'])
        polygon = [finite(v,3) for v in p['points']]
        if a == b or not 3 <= len(polygon) <= 16:
            raise ValueError('invalid portal adjacency or polygon size')
        u = [polygon[1][j]-polygon[0][j] for j in range(3)]
        v = [polygon[2][j]-polygon[0][j] for j in range(3)]
        n = (u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0])
        length = math.sqrt(sum(x*x for x in n))
        if length <= 1e-6:
            raise ValueError('degenerate portal triangle')
        n = tuple(x/length for x in n)
        for i,v in enumerate(polygon):
            if abs(sum(n[j]*(v[j]-polygon[0][j]) for j in range(3))) > 0.001:
                raise ValueError('portal polygon is not planar')
            if any(not bounds[r][j]-0.001 <= v[j] <= bounds[r][j+3]+0.001 for r in (a,b) for j in range(3)):
                raise ValueError('portal must lie in both room bounds')
            edge = [polygon[(i+1)%len(polygon)][j]-v[j] for j in range(3)]
            if sum(x*x for x in edge) < 1e-12:
                raise ValueError('duplicate portal vertices')
            for other in polygon:
                d = [other[j]-v[j] for j in range(3)]
                cross = (edge[1]*d[2]-edge[2]*d[1],edge[2]*d[0]-edge[0]*d[2],edge[0]*d[1]-edge[1]*d[0])
                if sum(x*y for x,y in zip(cross,n)) < -0.0001:
                    raise ValueError('portal must be convex and consistently wound')
        at = len(strings)
        strings.extend(name.encode('utf-8')+b'\0')
        portal_rows.append(struct.pack('<8I',at,a,b,len(points),len(polygon),int(bool(p.get('open',True))),0,0))
        points.extend(polygon)
        adjacency[a].add(b); adjacency[b].add(a)
    pvs_rows,pvs = [],[]
    for i,r in enumerate(rooms):
        if 'pvs' in r:
            reachable = {room_names[n] for n in r['pvs']} | {i}
        elif 'portals' not in config:
            reachable = set(range(len(rooms)))
        else:
            reachable,queue = {i},[i]
            while queue:
                for other in adjacency[queue.pop()]:
                    if other not in reachable:
                        reachable.add(other);queue.append(other)
        pvs_rows.append(struct.pack('<II',len(pvs),len(reachable)))
        pvs.extend(sorted(reachable))
    scene.set(b'STRS',bytes(strings))
    scene.set_table(b'ROOM',room_rows,32)
    scene.set_table(b'RMND',[struct.pack('<I',n) for n in memberships],4)
    scene.set_table(b'PVSR',pvs_rows,8)
    scene.set_table(b'PVSI',[struct.pack('<I',r) for r in pvs],4)
    if 'portals' in config:
        scene.set_table(b'PORT',portal_rows,32)
        scene.set_table(b'PRTV',[struct.pack('<3f',*p) for p in points],12)
    else:
        scene.blocks.pop(b'PORT',None);scene.blocks.pop(b'PRTV',None)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('scene');p.add_argument('config');p.add_argument('--output',required=True)
    args = p.parse_args()
    try:
        from pathlib import Path
        scene = Scene.read(args.scene)
        attach(scene,json.loads(Path(args.config).read_text(encoding='utf-8')))
        scene.write(args.output)
    except (ValueError,KeyError,TypeError,OSError,struct.error) as error:
        p.exit(1,f'{error}\n')


if __name__ == '__main__':
    main()
