"""Offline IBL and visibility authoring, without game data or GPU dependencies."""
import copy
import math
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from gsp_assets import Scene, HEADER, TEXTURE
from gsp_ibl import bake, direction, coordinates
from gsp_visibility import attach
from gsp_probes import attach as attach_probes


def container(blocks):
    scene=Scene(HEADER.pack(b'GSP0',1,0,0,0,64,0))
    scene.flags=1
    for tag,body in blocks.items():
        scene.set(tag,body)
    return Scene(scene.bytes())


def table(rows,stride):
    return struct.pack('<II',len(rows),stride)+b''.join(rows)


class IblTests(unittest.TestCase):
    def scene(self,half=False):
        data=struct.pack('<4e',3.5,0.5,0.25,1)*24 if half else bytes((128,128,128,255))*24
        tex=TEXTURE.pack(0,2,2,2 if half else 1,1,3 if half else 1,0,1.0,0,len(data),0)
        scene=container({b'STRS':b'source\0',b'TEXR':table([tex],32),b'TEXD':data})
        scene.blocks[b'FUTR']=(7,0,b'preserve this')
        return scene

    def test_constant_environment_and_container_preservation(self):
        scene=self.scene()
        source=scene.blocks[b'TEXD'][2]
        bake(scene,0,size=4,samples=32)
        loaded=Scene(scene.bytes())
        self.assertEqual(loaded.blocks[b'FUTR'],(7,0,b'preserve this'))
        self.assertTrue(loaded.blocks[b'TEXD'][2].startswith(source))
        rows,_=loaded.table(b'TEXR',32)
        self.assertEqual(len(rows),2)
        row=TEXTURE.unpack(rows[1])
        self.assertEqual(row[3:7],(2,3,3,0))
        pixels=loaded.blocks[b'TEXD'][2][row[8]:row[8]+row[9]]
        expected=(128/255)**2.2
        for pixel in struct.iter_unpack('<4e',pixels):
            self.assertAlmostEqual(pixel[0],expected,delta=0.0005)
            self.assertEqual(pixel[3],1)

    def test_hdr_radiance_and_rotation_binding(self):
        scene=self.scene(True)
        bake(scene,0,size=2,samples=16,strength=2,yaw=90)
        rows,_=scene.table(b'TEXR',32);row=TEXTURE.unpack(rows[-1])
        self.assertEqual(struct.unpack_from('<e',scene.blocks[b'TEXD'][2],row[8])[0],3.5)
        env,_=scene.table(b'ENVM',16)
        index,strength,yaw,reserved=struct.unpack('<IffI',env[0])
        self.assertEqual((index,strength,reserved),(1,2,0));self.assertAlmostEqual(yaw,math.pi/2,places=6)

    def test_face_orientation_roundtrip(self):
        for face in range(6):
            f,u,v=coordinates(direction(face,0.3,-0.4))
            self.assertEqual(f,face);self.assertAlmostEqual(u,0.3);self.assertAlmostEqual(v,-0.4)

    def test_invalid_inputs(self):
        for kw in ({'size':3},{'samples':0},{'strength':-1},{'yaw':math.nan}):
            with self.assertRaises(ValueError): bake(self.scene(),0,**kw)
        scene=self.scene(True)
        scene.set(b'TEXD',struct.pack('<e',math.inf)+scene.blocks[b'TEXD'][2][2:])
        with self.assertRaises(ValueError): bake(scene,0,size=2,samples=1)


class ProbeTests(unittest.TestCase):
    scene=IblTests.scene
    def config(self):
        return {'probes':[{'name':'room','cube':0,'position':[0,1,0],
                           'bounds':[-2,0,-2,2,2,2],'blend':0.5,'strength':2,'yaw':90,'priority':4}]}

    def test_local_probe_preserves_global_and_filters_source(self):
        scene=self.scene();bake(scene,0,size=2,samples=8)
        env=scene.blocks[b'ENVM'];config=self.config()
        config['probes'].append(dict(config['probes'][0],name='second',strength=0.5))
        attach_probes(scene,config,size=2,samples=8)
        self.assertEqual(scene.blocks[b'ENVM'],env)
        rows,_=scene.table(b'PROB',64)
        values=struct.unpack('<II3ff6fffiI',rows[0])
        self.assertEqual(values[1],2);self.assertEqual(values[5],2)
        self.assertAlmostEqual(values[13],math.pi/2,places=6)
        self.assertEqual(values[14:],(4,0))
        self.assertEqual(struct.unpack_from('<I',rows[1],4)[0],2) # one filtered cube shared by both
        self.assertEqual(len(scene.table(b'TEXR',32)[0]),3)

    def test_prefiltered_probe_and_no_global_environment(self):
        scene=self.scene();index=bake(scene,0,size=2,samples=8,bind=False)
        config=self.config();config['probes'][0].update(cube=index,prefiltered=True)
        attach_probes(scene,config)
        self.assertNotIn(b'ENVM',scene.blocks)
        self.assertEqual(len(scene.table(b'TEXR',32)[0]),2)

    def test_invalid_probe_metadata(self):
        for change in ({'position':[3,0,0]},{'blend':2},{'strength':-1},{'priority':2**31},
                       {'yaw':math.nan},{'prefiltered':True},{'name':''}):
            config=self.config();config['probes'][0].update(change)
            with self.assertRaises(ValueError,msg=str(change)):
                attach_probes(self.scene(),config,size=2,samples=8)


class VisibilityTests(unittest.TestCase):
    def scene(self):
        return container({b'STRS':b'\0one\0two\0three\0',b'NODE':table([struct.pack('<I',i)+bytes(68) for i in [1,5,9]],72)})

    def config(self):
        return {'rooms':[{'name':'one','bounds':[-2,-2,0,2,2,1],'nodes':['one']},
                         {'name':'two','bounds':[-2,-2,1,2,2,2],'nodes':['two']},
                         {'name':'three','bounds':[-2,-2,2,2,2,3],'nodes':['three']}],
                'portals':[{'name':'door','rooms':['one','two'],'open':False,
                            'points':[[-1,-1,1],[1,-1,1],[1,1,1],[-1,1,1]]}]}

    def test_connectivity_pvs_is_conservative_for_closed_doors(self):
        scene=self.scene();attach(scene,self.config());scene=Scene(scene.bytes())
        lists,_=scene.table(b'PVSR',8);indices,_=scene.table(b'PVSI',4)
        values=[struct.unpack('<I',r)[0] for r in indices]
        self.assertEqual(values,[0,1,0,1,2])
        self.assertEqual([struct.unpack('<II',r) for r in lists],[(0,2),(2,2),(4,1)])
        ports,_=scene.table(b'PORT',32);self.assertEqual(struct.unpack('<8I',ports[0])[5],0)

    def test_pvs_only_and_explicit_names(self):
        scene=self.scene();config=self.config();config.pop('portals')
        config['rooms'][0]['pvs']=['one']
        attach(scene,config)
        self.assertNotIn(b'PORT',scene.blocks)
        lists,_=scene.table(b'PVSR',8);self.assertEqual(struct.unpack('<II',lists[0]),(0,1))

    def test_invalid_portals(self):
        for change in ('nonplanar','concave','outside','same_room','duplicate','bad_open'):
            config=self.config();portal=config['portals'][0]
            if change=='nonplanar': portal['points'][3][2]=1.1
            elif change=='concave': portal['points'][2]=[0,-0.5,1]
            elif change=='outside': portal['points'][0][0]=-3
            elif change=='same_room': portal['rooms']=['one','one']
            elif change=='duplicate': config['portals'].append(copy.deepcopy(portal))
            else: portal['open']='false'
            with self.assertRaises(ValueError,msg=change): attach(self.scene(),config)


if __name__=='__main__': unittest.main()
