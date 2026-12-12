"""Build the Frontier set inside a clean Blender 5.3 session.

Call author_frontier(resource_folder) with the absolute Resource folder.
Inputs are immutable. Rebuild Topdown before this stage if its sources changed.
"""
import bpy, math
from mathutils import Vector,Quaternion
from math import sin,cos,pi

MONSTERS = ('AshWeaver', 'RibBrute', 'HollowThrall')


def scene_for(name):
    scene=bpy.data.scenes.new('Frontier_'+name)
    bpy.context.window.scene=scene
    scene.render.fps=30
    return scene


def load_actor(folder,name):
    scene=scene_for(name)
    directory='Topdown' if 'Duelist' in name or 'Warden' in name else 'LevelOne'
    bpy.ops.import_scene.gltf(filepath=folder+'/'+directory+'/'+name+'.glb')
    return next(o for o in scene.objects if o.type=='ARMATURE')


def save_asset(path,actor):
    props=bpy.ops.export_scene.gltf.get_rna_type().properties
    mode=next(i.identifier for i in props['export_animation_mode'].enum_items if i.identifier=='NLA_TRACKS')
    images=next(i.identifier for i in props['export_image_format'].enum_items if i.identifier=='NONE')
    for ob in bpy.context.scene.objects:
        ob.select_set(actor is None or ob==actor or ob.parent==actor)
    if actor:
        bpy.context.view_layer.objects.active=actor
    print(path,bpy.ops.export_scene.gltf(filepath=path,use_selection=True,use_active_scene=True,
          export_image_format=images,export_animations=actor is not None,
          export_animation_mode=mode,export_force_sampling=True))


def carving():
    return [],[],[],[],[]


def pipe(parts,points,radii,mat,bone='',n=10):
    vertices, faces, materials, bones, uv = parts
    pts=[Vector(p) for p in points]
    axis=(pts[-1]-pts[0]).normalized()
    side=axis.orthogonal().normalized()
    back=axis.cross(side)
    start=len(vertices)
    for j,p in enumerate(pts):
        radius=radii[j]
        for i in range(n+1):
            t=2*pi*i/n
            vertices.append(p+radius*(cos(t)*side+sin(t)*back))
            bones.append(bone)
            uv.append((i/n,j/(len(pts)-1)))
            if i and j:
                k=len(vertices)-1
                faces.append((k-n-2,k-n-1,k,k-1))
                materials.append(mat)
    end=len(vertices)-n-1
    faces.extend([tuple(reversed(range(start,start+n))),tuple(range(end,end+n))])
    materials.extend([mat,mat])


def block(parts,x,y,z,w,d,h,mat):
    vertices, faces, materials, bones, uv = parts
    a=len(vertices)
    for dz in [0,h]:
        for dx,dy in [(-1,-1),(1,-1),(1,1),(-1,1)]:
            vertices.append((x+dx*w*.5,y+dy*d*.5,z+dz))
            bones.append('')
            uv.append((dx*.5+.5,dy*.5+.5))
    for face in [(3,2,1,0),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)]:
        faces.append(tuple(a+i for i in face))
        materials.append(mat)


def finish(parts,name,arm=None):
    vertices, faces, materials, bones, uv = parts
    mesh=bpy.data.meshes.new(name)
    mesh.from_pydata(vertices,[],faces)
    mesh.update()
    layer=mesh.uv_layers.new()
    names=sorted(set(materials))
    for ident in names:
        material=bpy.data.materials.new(ident)
        material.use_nodes=True
        node=next(node for node in material.node_tree.nodes if node.type=='BSDF_PRINCIPLED')
        tint={'SootStone':(.66,.74,.81),'Amber':(1,.78,.43),'TarnishedBrass':(.98,.77,.46),
              'Chitin':(.51,.71,.75),'OldBone':(.92,.88,.69),'BloodCloth':(.88,.45,.34),
              'Mycelium':(.71,.47,.59),'Slate':(.36,.58,.69)}.get(ident,(.84,.84,.8))
        node.inputs['Base Color'].default_value=(*tint,1)
        node.inputs['Roughness'].default_value=.51 if ident in ('Chitin','TarnishedBrass') else .84
        mesh.materials.append(material)
    for p,m in zip(mesh.polygons,materials):
        p.material_index=names.index(m)
        for k in p.loop_indices:
            i=mesh.loops[k].vertex_index
            if arm:
                layer.data[k].uv=uv[i]
            else:
                x,y,z=vertices[i]
                layer.data[k].uv=(x+.37*y,y*.63+z)
    obj=bpy.data.objects.new(name,mesh)
    bpy.context.scene.collection.objects.link(obj)
    if arm:
        obj.parent=arm
        for bone in sorted(set(bones)):
            group=obj.vertex_groups.new(name=bone)
            group.add([i for i,b in enumerate(bones) if b==bone],1,'REPLACE')
        source=next(m for o in bpy.context.scene.objects for m in o.modifiers if m.type=='ARMATURE')
        obj.modifiers.new('Bind',source.type).object=arm
    return obj


def creature(arm,name):
    spider='AshWeaver' in name
    heavy='RibBrute' in name
    detail=name.endswith('_High')
    c=carving()
    if spider:
        for s in (1,-1):
            for j in range(4):
                y=.24+.16*j
                pipe(c,[(s*.20,y,.95),(s*.32,y+.07,1.10),(s*.40,y+.16,1.23)],
                       [.096,.062,.006],'Chitin','abdomen',12 if detail else 6)
                key='leg'+str(j+1)+'_lower.'+('L' if s>0 else 'R')
                v=arm.data.bones[key].head_local
                pipe(c,[v-Vector((0,0,.072)),v,v+Vector((s*.04,0,.127))],
                       [.054,.072,.005],'OldBone',key,10 if detail else 6)
    else:
        for s in (1,-1):
            for j in range(4 if heavy else 3):
                z=2.10+j*.13
                w=.72 if heavy else .52
                pipe(c,[(s*.13,.21,z),(s*.29,.34,z+.09),(s*w,.38,z+.22),
                        (s*(w+.13),.31,z+(.50 if heavy else .34))],
                       [.086,.085,.05,.006],'OldBone' if heavy else 'Chitin','chest',14 if detail else 7)
    finish(c,'Dorsal Crown',arm)


def alter(arm,track,style,name):
    monster = any(k in name for k in MONSTERS)
    action=track.strips[0].action
    curves=action.layers[0].strips[0].channelbags[0].fcurves
    start,end=action.frame_range
    for bone in arm.pose.bones:
        if (shape(style,name,bone.name,.3) if monster else human_pose(style,name,bone.name,.3)) is None:
            continue
        path=bone.path_from_id('rotation_quaternion')
        fs={f.array_index:f for f in curves if f.data_path==path}
        if len(fs)!=4:
            continue
        basis=bone.bone.matrix_local.to_quaternion()
        samples=[]
        for frame in range(int(start),int(end)+1):
            u=(frame-start)/(end-start)
            x,y,z = (shape(style,name,bone.name,u) if monster
                     else human_pose(style,name,bone.name,u))
            d=Quaternion((0,0,1),z) @ Quaternion((0,1,0),y) @ Quaternion((1,0,0),x)
            q=(basis.inverted() @ d @ basis @ Quaternion([fs[i].evaluate(frame) for i in range(4)])).normalized()
            if samples and samples[-1][1].dot(q)<0:
                q.negate()
            samples.append((frame,q))
        for i,f in fs.items():
            for frame,q in samples:
                f.keyframe_points.insert(frame,q[i])
            f.update()


def monster_motion(arm,name):
    for track in arm.animation_data.nla_tracks:
        tag=track.name
        tumble=tag.endswith('Tumble')
        if not tumble and tag not in ('Hit','Walk','Run','AshPounce','BellSlam','HollowRake'):
            continue
        alter(arm,track,tag,name)


def shape(tag,name,b,u):
    spider='AshWeaver' in name
    heavy='RibBrute' in name
    tumble=tag.endswith('Tumble')
    hit=tag=='Hit'
    s=1 if b.endswith('.L') else -1
    gait=tag in ('Run','Walk')
    envelope=sin(pi*u)**2
    kick=sin(pi*u)*math.exp(-4*u)*3 if hit else envelope
    wobble=sin(6*pi*u)*envelope if tumble else kick
    if spider and b.startswith('leg'):
        phase=2*pi*u+int(b[3])*pi+(pi if s<0 else 0)
        if gait:
            lift=max(0,sin(phase))**2*(.21 if tag=='Run' else .14)
            return (0,-s*lift if 'upper' in b else s*lift*.7,s*.048*cos(phase))
        return (0,s*(.37*kick+.18*wobble),s*.17*wobble)
    if b in ('head','abdomen','chest','body'):
        if gait:
            return (.035*sin(4*pi*u),.055*sin(2*pi*u),.045*cos(2*pi*u))
        factor=-.6 if b=='head' else 1
        return (factor*(-.32*kick if hit else .14*wobble),
                factor*(.11 if heavy else .23)*wobble, (.08 if heavy else -.17)*kick)
    if not gait and b.startswith(('forearm','upper_arm','fang')):
        return (-.24*kick,s*.27*wobble,s*.19*kick)


def bake(folder,name):
    arm=load_actor(folder,name)
    if any(k in name for k in MONSTERS):
        beast(arm,name)
    else:
        human(arm,name)
    for t in arm.animation_data.nla_tracks:
        t.mute=False
        if t.name in ('BloodMend','BloodInvoke'):
            t.strips[0].frame_start=0
            t.strips[0].frame_end=30
    bpy.context.scene.frame_set(1)
    save_asset(folder+'/Frontier/'+name+'.glb',arm)


def beast(arm,name):
    creature(arm,name)
    monster_motion(arm,name)


def human_pose(tag,name,b,u):
    s=1 if b.endswith('.L') else -1
    cycle=2*pi*u
    arc=sin(pi*u)**2
    wave=sin(cycle)
    arm=b.startswith('upper_arm')
    elbow=b.startswith('forearm')
    if tag=='Duty':
        care='Healer' in name
        study='Pilgrim' in name
        trade='Scavenger' in name
        guard='Warden' in name
        if b=='chest':
            return ((.05 if guard else .18)+.09*arc,.035*wave,(.44 if guard else .13)*wave)
        if b=='head':
            return (.13+.09*wave if not guard else -.04,0,.31*wave if guard else -.09*wave)
        if arm:
            lift=.22 if guard else (.63 if study else .40+.32*arc)
            if not (study or care) and s<0:
                lift+=.30*wave
            return (-lift,-s*.27,s*(.10+.09*wave))
        if elbow:
            return (-(.91 if study else .63)+(.22 if trade else .14)*sin(2*cycle+s),0,-s*.22)
        if b.startswith('hand'):
            return (.20*sin(2*cycle+s),s*.14*wave,0)
    if tag in ('EvadeStep','BrakeStep','TurnLeft90','TurnRight90'):
        evade=tag=='EvadeStep'
        pivot=tag.startswith('Turn')
        turn=-1 if tag=='TurnLeft90' else 1
        if b=='chest':
            return ((.57 if evade else -.21 if not pivot else .12)*arc,
                    (.24 if evade else -.13*turn)*arc, (.41 if evade else .23*turn)*wave)
        if b=='head':
            return (-.24*arc,0,-.18*turn*wave)
        if b=='cape':
            return ((.55 if evade else .28)*arc,.16*wave,-.15*wave)
        if arm:
            return (s*(.69 if evade else .28)*arc,s*.19*arc,0)
        if elbow:
            return (-.58*arc,0,0)
        if evade or not pivot:
            if b.startswith('thigh'):
                return (-.45*arc+s*(.67 if evade else .25)*wave*arc,0,0)
            if b.startswith('shin'):
                return (.78*arc-s*.36*wave*arc,0,0)
            if b.startswith('foot'):
                return (-.33*arc,0,0)
    if tag.startswith('Rite'):
        cast=tag[4:]
        sweep=cast in ('Volley','Chain','Nova')
        reach=cast in ('Bolt','Pierce','Dash','Drain')
        side=1 if sweep else -1
        if b.startswith('hand'):
            extent={'Bolt':.28,'Pierce':.12,'Dash':.34,'Drain':-.48,'Volley':.46,'Chain':-.29,'Nova':.60}
            return (extent[cast]*arc,s*.13*wave,0)
        if cast=='Chain' and elbow:
            return (-.3*arc,s*.21*wave,s*.25*arc)
        if cast=='Dash' and b=='chest':
            return (.55*arc,-.22*wave,.43*arc)
        if b=='chest':
            return ((.38 if reach else -.19)*arc,side*.14*wave,
                    (.53 if sweep else .22)*wave)
        if b=='head':
            return ((-.22 if reach else .09)*arc,0,-.23*wave)
        if arm:
            return ((-.53 if reach and s<0 else -.15)*arc,
                    s*(.56 if sweep else -.27)*arc,side*.24*wave)
        if elbow:
            return ((.48 if reach else -.34)*arc,s*.15*wave,0)
        if b=='cape':
            return (.32*arc,0,.22*wave)
    return None


def duplicate(arm,source,label):
    data=arm.animation_data
    src=data.nla_tracks[source].strips[0]
    act=src.action.copy()
    act.name=label
    track=data.nla_tracks.new()
    track.name=label
    track.strips.new(label,0,act)
    return track


def human(arm,name):
    tracks=arm.animation_data.nla_tracks
    if 'Duelist' in name:
        for label in ('TurnLeft90','TurnRight90'):
            alter(arm,tracks[label],label,name)
        for label,source in [('EvadeStep','Run'),('BrakeStep','Idle'),('RitePierce','PilgrimCleave'),
                             ('RiteDash','PilgrimBackhand'),('RiteBolt','BloodInvoke'),
                             ('RiteVolley','BloodInvoke'),('RiteNova','BloodMend'),
                             ('RiteDrain','BloodMend'),('RiteChain','BloodInvoke')]:
            alter(arm,duplicate(arm,source,label),label,name)
        return
    alter(arm,duplicate(arm,'Idle','Duty'),'Duty',name)
    if 'Warden' in name:
        return
    c=carving()
    cloth='FadedLinen' if 'Healer' in name else 'BloodCloth' if 'Pilgrim' in name else 'WornLeather'
    if 'Body_7H' in name:
        pipe(c,[(0,0,.78),(0,0,.99),(0,0,1.14)],[.247,.21,.18],'WornLeather','pelvis',18)
        pipe(c,[(0,0,1.01),(0,0,1.27),(0,0,1.43),(0,0,1.52)],
             [.19,.216,.263,.116],'FadedLinen','spine',20)
    if 'Scavenger' in name:
        pipe(c,[(-.29,.24,1.42),(-.21,.24,1.42),(.21,.24,1.42),(.29,.24,1.42)],
             [.083,.105,.105,.083],'FadedLinen','chest',16)
        for x in (-.18,.18):
            pipe(c,[(x-.026,.24,1.42),(x+.026,.24,1.42)],[.111,.111],'WornLeather','chest',16)
    for s in (-1,1):
        pipe(c,[(s*.216,0,1.401),(s*.216,0,1.47),(s*.20,0,1.536)],
             [.13,.133,.069],cloth,'clavicle.'+('L' if s>0 else 'R'),16)
    pipe(c,[(0,0,1.485),(0,0,1.516),(0,0,1.557)],[.192,.197,.138],cloth,'chest',22)
    pipe(c,[(0,-.188,1.478),(0,-.199,1.514),(0,-.188,1.55)],
         [.008,.042,.008],'TarnishedBrass','chest',10)
    finish(c,'Guild Vestments',arm)


def landmark(folder,name):
    scene_for(name)
    c=carving()
    stone='SootStone'
    gold='TarnishedBrass'
    if name=='BroodChancel':
        for i in range(11):
            a=i*2*pi/11
            x,y=cos(a),sin(a)
            h=1.95+.38*cos(3*a)
            pipe(c,[(1.37*x,1.37*y,.02),(1.20*x,1.20*y,.70),(.97*x,.97*y,h*.7),
                    (.63*x,.63*y,h),(.31*x,.31*y,h+.37)],
                 [.19,.22,.135,.074,.01],'OldBone',n=14)
            for j in range(3):
                b=a+.14*j
                pipe(c,[(.4*x,.4*y,.14),(.82*cos(b),.82*sin(b),.20),
                        (1.53*cos(b+.13),1.53*sin(b+.13),.025)],
                     [.13,.085,.012],'Mycelium',n=10)
        for i in range(7):
            a=2*pi*i/7
            x,y=.5*cos(a),.5*sin(a)
            pipe(c,[(x,y,.04),(x,y,.45),(x,y,.84),(.84*x,.84*y,1.18),(.7*x,.7*y,1.43)],
                 [.16,.32,.29,.19,.02],'Chitin',n=18)
        pipe(c,[(0,0,.1),(0,0,1.4),(0,0,1.85),(0,0,2.18)],[.62,.53,.30,.025],'Mycelium',n=32)
    else:
        fort=name=='CinderKeep'
        block(c,0,0,0,3.05,3.05,.22,stone)
        for sx in (-1,1):
            for sy in (-1,1):
                x,y=1.16*sx,1.16*sy
                h=3.05 if fort else (3.86 if sx==sy else 2.24)
                r=.43 if fort else .26
                pipe(c,[(x,y,z) for z in (.12,.36,.47,h-.45,h-.28,h)],
                     [r*1.13,r*1.13,r*.91,r*.91,r*1.06,r*1.06],stone,n=16)
                for z in (.52,h-.34,h-.15):
                    pipe(c,[(x,y,z),(x,y,z+.064)],[r*1.09,r*1.09],gold if z>h-.2 else 'Slate',n=16)
                if fort:
                    for k in range(8):
                        a=k*pi/4
                        block(c,x+.34*cos(a),y+.34*sin(a),h,.17,.17,.26,stone)
                else:
                    pipe(c,[(x,y,h),(x,y,h+.29),(x,y,h+1.05)],[.34,.20,.009],'Slate',n=12)
        for s in (-1,1):
            for j in range(8):
                p=-.88+j*.25
                height=2.32 if fort else .52+.24*((j+3*s)%4)
                block(c,1.23*s,p,.20,.36,.25,height,stone)
                if fort:
                    block(c,p,1.23*s,.2,.25,.35,2.32 if s>0 or abs(p)>.43 else .12,stone)
                    if j%2==0:
                        block(c,1.23*s,p,2.52,.37,.27,.28,stone)
                        block(c,p,1.23*s,2.52,.27,.37,.28,stone)
            if not fort:
                for j in range(3):
                    y=-.72+j*.72
                    block(c,1.20*s,y,.20,.20,.21,1.92,stone)
                    pipe(c,[(1.2*s,y,2.12),(.99*s,y,2.63),(.56*s,y,3.05),
                            (.31*s,y,3.22)],[.14,.105,.09,.025],stone,n=10)
        if fort:
            block(c,0,0,2.23,2.34,2.39,.25,'Slate')
            block(c,0,-1.24,1.67,1.06,.39,.78,stone)
            for sign in (-1,1):
                block(c,sign*.64,-1.444,.92,.29,.045,1.38,'BloodCloth')
                block(c,sign*.64,-1.47,1.33,.049,.03,.65,gold)
            for j in range(24):
                a=2*pi*j/24
                pipe(c,[(.28*cos(a),.28*sin(a),2.52),(.64*cos(a),.64*sin(a),2.53)],
                     [.045,.012],gold,n=8)
            pipe(c,[(0,0,2.48),(0,0,2.58),(0,0,2.76)],[.26,.19,.015],'Amber',n=24)
        else:
            for j in range(5):
                for s in (-1,1):
                    block(c,s*.56,.81-j*.34,.22,.29,.25,.14+(j%2)*.09,'Slate')
            for s in (-1,1):
                block(c,s*.88,1.17,.22,.28,.36,2.7,stone)
                for j in range(8):
                    a=j*pi/16
                    b=(j+1)*pi/16
                    pipe(c,[(s*.88*cos(a),1.17,2.9+.96*sin(a)),
                            (s*.88*cos(b),1.17,2.9+.96*sin(b))],[.14,.14],stone,n=10)
            for j in range(12):
                a=j*pi/6
                b=(j+1)*pi/6
                pipe(c,[(.64*cos(a),1.17,2.87+.64*sin(a)),(.64*cos(b),1.17,2.87+.64*sin(b))],
                     [.048,.048],gold,n=10)
                pipe(c,[(0,1.17,2.87),(.62*cos(a),1.17,2.87+.62*sin(a))],[.06,.023],gold,n=8)
            block(c,0,.54,.21,.93,.46,.63,stone)
            block(c,0,.54,.84,1.05,.51,.1,gold)
    finish(c,name)
    save_asset(folder+'/Frontier/'+name+'.glb',None)


def author_frontier(folder):
    original = bpy.context.window.scene
    try:
        for species in MONSTERS:
            for suffix in ('', '_High'):
                bake(folder, 'LevelOne_' + species + suffix)
        for role in ('Healer', 'Duelist', 'Duelist_High', 'Warden', 'Warden_High',
                     'Scavenger', 'Pilgrim', 'Body_7H'):
            bake(folder, 'LevelOne_' + role)
        for building in ('BroodChancel', 'CinderKeep', 'RoseRuin'):
            landmark(folder, building)
    finally:
        bpy.context.window.scene = original
