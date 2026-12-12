"""Blender 5.3: call author_topdown(resource_folder) in a clean authoring session.
The input is the Resource directory. Keep the LevelOne GLBs as immutable sources.
"""

import bpy
import math
from mathutils import Vector, Quaternion

def add_mantle(scene, arm, guard, high):
    # Fluted shoulder shells with inlaid rims, rivets and a central sunstone.
    verts, faces, slots, bones, uv = [], [], [], [], []
    def vertex(position, bone, tex):
        bones.append(bone)
        uv.append(tex)
        verts.append(position)
        return len(verts)-1

    def face(indices, slot):
        faces.append(indices)
        slots.append(slot)

    def dome(center, radii, bone, slot, rim, flute, n):
        cx, cy, cz = center
        rx, ry, rz = radii
        previous = []
        for j, (radius, lift) in enumerate(((1,-.12),(1.035,0),(.98,.13),(.92,.37),
                                               (.76,.67),(.49,.90),(.24,.985))):
            row = []
            for i in range(n+1):
                angle = 2*math.pi*i/n
                wave = math.cos(8*angle)*flute*math.sin(j*math.pi/6)
                size = radius*(1+wave)
                row.append(vertex((cx+rx*math.cos(angle)*size, cy+ry*math.sin(angle)*size,
                                   cz+rz*(lift+wave)),bone,(i/n,j/7)))
            if previous:
                for i in range(n):
                    face((previous[i],previous[i+1],row[i+1],row[i]),rim if j<=2 else slot)
            else:
                bottom = vertex((cx,cy,cz-rz*.15),bone,(.5,.5))
                for i in range(n):
                    face((bottom,row[i+1],row[i]),slot)
            previous = row
        top = vertex((cx,cy,cz+rz),bone,(.5,1))
        for i in range(n):
            face((previous[i],previous[i+1],top),slot)

    light = guard and not high
    for sign, side in ((1,'L'),(-1,'R')):
        bone = 'clavicle.'+side
        scale = 1.08 if guard else (1.0 if sign>0 else .79)
        x = .238*sign
        dome((x,0,1.444),(.156*scale,.164*scale,.112*scale),bone,
             0 if guard else 2,1,.065,12 if light else (32 if high and not guard else 24))
        dome((x,0,1.444+.108*scale),(.059,.068,.026),bone,1,1,.02,16)
        dome((x,0,1.444+.133*scale),(.028,.039,.018),bone,3,1,0,12)
        if light:
            continue
        for i in range(5):
            a = (i-2)*.62
            dome((x+sign*.139*scale*math.cos(a),.147*scale*math.sin(a),
                  1.444+.043*scale),(.013,.013,.015),bone,1,1,0,8)

    mesh = bpy.data.meshes.new('Vesper Mantle')
    mesh.from_pydata(verts,[],faces)
    mesh.update()
    layer = mesh.uv_layers.new()
    for loop in mesh.loops:
        layer.data[loop.index].uv = uv[loop.vertex_index]
    for name, tint, rough in [('RustedIron',(.54,.70,.81,1),.52),
                              ('TarnishedBrass',(1,.83,.54,1),.42),
                              ('BloodCloth',(.86,.34,.28,1),.81),
                              ('Amber',(1,.84,.40,1),.31)]:
        mat=bpy.data.materials.new(name)
        mat.use_nodes=True
        shader=next(node for node in mat.node_tree.nodes if node.type=='BSDF_PRINCIPLED')
        shader.inputs['Base Color'].default_value=tint
        shader.inputs['Roughness'].default_value=rough
        mesh.materials.append(mat)
    for poly,slot in zip(mesh.polygons,slots):
        poly.material_index=slot
        poly.use_smooth=True
    obj=bpy.data.objects.new('Vesper Mantle',mesh)
    scene.collection.objects.link(obj)
    obj.parent=arm
    for bone in sorted(set(bones)):
        group=obj.vertex_groups.new(name=bone)
        group.add([i for i,b in enumerate(bones) if b==bone],1.0,'REPLACE')
    source=next(m for ob in scene.objects for m in ob.modifiers if m.type=='ARMATURE')
    obj.modifiers.new('Vesper Bind',source.type).object=arm
    for ob in scene.objects:
        if ob.name.startswith(('Cape_Pilgrim','Tabard_Warden')):
            for material in ob.data.materials:
                if material.name.startswith(('CharcoalCloth','BloodCloth','FadedLinen')):
                    shader=next(n for n in material.node_tree.nodes if n.type=='BSDF_PRINCIPLED')
                    shader.inputs['Base Color'].default_value=(.3,.58,.78,1) if guard else (.78,.16,.19,1)
                    shader.inputs['Roughness'].default_value=.79
                    material.name='FadedLinen' if guard else 'BloodCloth'


def polish(arm, guard):
    for track in arm.animation_data.nla_tracks:
        name=track.name
        strip=track.strips[0]
        track.mute=False
        if name in ('BloodInvoke','BloodMend'):
            strip.frame_start=0
            strip.frame_end=30
        if name not in ('Idle','Walk','Run','Attack','PilgrimCleave','PilgrimBackhand',
                        'PilgrimOverhead','BloodInvoke','BloodMend'):
            continue
        action=strip.action
        curves=action.layers[0].strips[0].channelbags[0].fcurves
        for bone in ('chest','head','cape','clavicle.L','clavicle.R'):
            pose=arm.pose.bones.get(bone)
            if not pose:
                continue
            path=pose.path_from_id('rotation_quaternion')
            def index_of(f):
                return f.array_index
            channels=sorted([f for f in curves if f.data_path==path],key=index_of)
            if len(channels)!=4:
                continue
            start,end=action.frame_range
            basis=pose.bone.matrix_local.to_quaternion()
            samples=[]
            for frame in range(int(start),int(end)+1):
                u=(frame-start)/(end-start)
                phase=2*math.pi*u
                if name=='Idle':
                    breath=math.sin(phase)
                    pitch,yaw,roll=.035*breath,.032*math.sin(phase-.4),.009*breath
                elif name in ('Walk','Run'):
                    speed=1 if name=='Run' else .56
                    pitch=.038*speed*math.sin(2*phase-.6)
                    yaw=.115*speed*math.sin(phase+.25)
                    roll=.056*speed*math.cos(phase)
                elif name.startswith('Blood'):
                    pitch=-.103*math.sin(phase)
                    yaw=(.12 if name=='BloodInvoke' else -.09)*math.sin(phase)
                    roll=.04*math.sin(phase)
                else:
                    # Oppose the windup, release through contact and settle without root motion.
                    sign=-1 if name=='PilgrimBackhand' else 1
                    twist=math.sin(math.pi*u)**2*math.sin(phase-math.pi*.21)
                    pitch=-.16*twist if name=='PilgrimOverhead' else -.05*twist
                    yaw=-sign*twist*(.055 if name=='PilgrimOverhead' else .18)
                    roll=.066*sign*twist
                if bone=='head':
                    pitch,yaw,roll=-pitch*.6,-yaw*.68,-roll*.6
                elif bone=='cape':
                    lift={'Idle':.036,'Walk':.097,'Run':.19}.get(name,.22)
                    pitch=lift*(.6-.4*math.cos(phase*2-.55)) if name in ('Idle','Walk','Run') else lift*math.sin(math.pi*u)**2
                    yaw,roll=roll*1.45,-yaw*.78
                elif bone.startswith('clavicle'):
                    side=1 if bone.endswith('.L') else -1
                    pitch,yaw,roll=0,yaw*.18,side*pitch*.58
                weight=.78 if guard else 1
                delta=Quaternion((0,0,1),yaw*weight) @ Quaternion((1,0,0),pitch*weight) @ Quaternion((0,1,0),roll*weight)
                old=Quaternion([f.evaluate(frame) for f in channels])
                q=(basis.inverted() @ delta @ basis @ old).normalized()
                if samples and samples[-1][1].dot(q)<0:
                    q.negate()
                samples.append((frame,q))
            for i,f in enumerate(channels):
                for frame,q in samples:
                    f.keyframe_points.insert(frame,q[i])
                f.update()


def export_variant(name, folder):
    scene=bpy.context.scene
    arm=next(o for o in scene.objects if o.type=='ARMATURE')
    guard='Warden' in name
    add_mantle(scene,arm,guard,name.endswith('_High'))
    polish(arm,guard)
    scene.frame_set(1)
    for o in scene.objects:
        o.select_set(o==arm or o.parent==arm)
    bpy.context.view_layer.objects.active=arm
    props=bpy.ops.export_scene.gltf.get_rna_type().properties
    mode=next(i.identifier for i in props['export_animation_mode'].enum_items if i.identifier=='NLA_TRACKS')
    images=next(i.identifier for i in props['export_image_format'].enum_items if i.identifier=='NONE')
    print(name,bpy.ops.export_scene.gltf(filepath=folder+'/Topdown/'+name+'.glb',
          use_selection=True,use_active_scene=True,export_image_format=images,
          export_animations=True,export_animation_mode=mode,export_force_sampling=True))


def author_topdown(folder):
    original = bpy.context.window.scene
    try:
        for name in ('LevelOne_Duelist', 'LevelOne_Duelist_High',
                     'LevelOne_Warden_High', 'LevelOne_Warden'):
            scene = bpy.data.scenes.new('Vesper_' + name)
            bpy.context.window.scene = scene
            scene.render.fps = 30
            source = 'LevelOne_Warden' if name == 'LevelOne_Warden_High' else name
            bpy.ops.import_scene.gltf(filepath=folder + '/LevelOne/' + source + '.glb')
            export_variant(name, folder)
    finally:
        bpy.context.window.scene = original
