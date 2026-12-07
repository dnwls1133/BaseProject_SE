"""Author LevelOne GLBs. Call author_level_one(resource_root) in Blender."""

import math

import bmesh
import bpy
from mathutils import Euler, Matrix, Vector


def evaluated_head(arm, name):
    return arm.matrix_world @ arm.pose.bones[name].head


def bend_bone(arm, name, x=0.0, y=0.0, z=0.0):
    bone = arm.pose.bones[name]
    basis = (arm.matrix_world @ bone.bone.matrix_local).to_quaternion()
    bend = Euler((x, y, z)).to_quaternion()
    bone.rotation_quaternion = basis.inverted() @ bend @ basis


def crouch(arm, amount, lean):
    pelvis = arm.pose.bones["pelvis"]
    basis = (arm.matrix_world @ pelvis.bone.matrix_local).to_3x3()
    pelvis.location += basis.inverted() @ Vector((0, 0, -.30 * amount))
    bend_bone(arm, "spine", lean)
    bend_bone(arm, "chest", lean * .32)
    for side in ("L", "R"):
        bend_bone(arm, "thigh." + side, -.70 * amount)
        bend_bone(arm, "shin." + side, 1.35 * amount)
        bend_bone(arm, "foot." + side, -.65 * amount)
    bpy.context.view_layer.update()


def direct_bone(arm, name, target):
    bone = arm.pose.bones[name]
    matrix = arm.matrix_world @ bone.matrix
    head = matrix.translation
    direction = target - head
    if direction.length < .0001:
        return
    current = (arm.matrix_world @ bone.tail) - head
    delta = current.normalized().rotation_difference(direction.normalized())
    bone.matrix = (
        arm.matrix_world.inverted()
        @ Matrix.Translation(head)
        @ delta.to_matrix().to_4x4()
        @ Matrix.Translation(-head)
        @ matrix
    )
    bpy.context.view_layer.update()


def aim_arm(arm, side, wrist):
    upper = "upper_arm." + side
    lower = "forearm." + side
    hand = "hand." + side
    shoulder = evaluated_head(arm, upper)
    elbow = evaluated_head(arm, lower)
    first = (elbow - shoulder).length
    second = (evaluated_head(arm, hand) - elbow).length
    toward = (Vector(wrist) - shoulder).normalized()
    reach = min((Vector(wrist) - shoulder).length, first + second - .002)
    reach = max(reach, abs(first - second) + .002)
    normal = Vector((.55 if side == "L" else -.55, .2, -1))
    normal = (normal - toward * toward.dot(normal)).normalized()
    along = (first * first - second * second + reach * reach) / (2 * reach)
    height = math.sqrt(max(0, first * first - along * along))
    elbow = shoulder + toward * along + normal * height
    direct_bone(arm, upper, elbow)
    direct_bone(arm, lower, shoulder + toward * reach)


def reset_pose(arm):
    for bone in arm.pose.bones:
        bone.rotation_mode = "QUATERNION"
        bone.matrix_basis = Matrix.Identity(4)


def record_pose(arm, frame):
    for bone in arm.pose.bones:
        bone.keyframe_insert(data_path="location", frame=frame)
        bone.keyframe_insert(data_path="rotation_quaternion", frame=frame)
        bone.keyframe_insert(data_path="scale", frame=frame)


def new_action(arm, name):
    action = bpy.data.actions.new(name=name)
    arm.animation_data.action = action
    return action


def park_action(arm, action, name, start_frame=1):
    data = arm.animation_data
    slot = data.action_slot
    data.action = None
    track = data.nla_tracks.new()
    track.name = name
    strip = track.strips.new(name, start_frame, action)
    if slot:
        strip.action_slot = slot
    track.mute = True


def sample_walk(arm, strip, count):
    data = arm.animation_data
    data.action = strip.action
    if strip.action_slot:
        data.action_slot = strip.action_slot
    start, end = strip.action_frame_start, strip.action_frame_end
    poses = []
    for frame in range(count):
        time = start + (end - start) * frame / (count - 1)
        tick = math.floor(time)
        bpy.context.scene.frame_set(tick, subframe=time - tick)
        poses.append([bone.matrix_basis.copy() for bone in arm.pose.bones])
    data.action = None
    return poses


def author_slam(arm):
    data = arm.animation_data
    for track in data.nla_tracks:
        track.mute = True
    data.action = None
    reset_pose(arm)
    bpy.context.view_layer.update()
    height = evaluated_head(arm, "head").z
    action = new_action(arm, "BellSlam")
    keys = (
        (1, .05, .05, -.36, .59, .36),
        (9, .38, .19, -.61, .52, .45),
        (17, .10, -.14, -.43, 1.09, .49),
        (22, .04, -.23, -.36, 1.19, .43),
        (25, .83, .72, -.96, .23, .67),
        (28, .79, .63, -.93, .25, .62),
        (34, .40, .28, -.67, .39, .55),
        (38, .05, .07, -.36, .59, .36),
    )
    for frame, dip, lean, depth, lift, width in keys:
        reset_pose(arm)
        crouch(arm, dip, lean)
        bend_bone(arm, "head", -.36 * lean)
        bend_bone(arm, "jaw", -.36 * dip)
        for side, sign in (("L", 1), ("R", -1)):
            aim_arm(arm, side, (sign * width, depth, lift * height))
        record_pose(arm, frame)
    park_action(arm, action, "BellSlam")


def author_carry(arm):
    data = arm.animation_data
    walk = next(track.strips[0] for track in data.nla_tracks if track.name == "Walk")
    for track in data.nla_tracks:
        track.mute = True
    walk_poses = sample_walk(arm, walk, 17)
    for obj in bpy.context.scene.objects:
        if obj.type != "MESH" or not obj.name.startswith("Weapon_"):
            continue
        corners = [obj.matrix_world @ Vector(corner) for corner in obj.bound_box]
        center = sum(corners, Vector((0, 0, 0))) / len(corners)
        offset = obj.matrix_world.to_3x3().inverted() @ (Vector((-.34, .08, .84)) - center)
        for vertex in obj.data.vertices:
            vertex.co += offset
        obj.vertex_groups.clear()
        belt = obj.vertex_groups.new(name="pelvis")
        belt.add([vertex.index for vertex in obj.data.vertices], 1, "REPLACE")

    clips = {
        "CarryIdle": [(1, 0, .06, 1), (15, 0, .09, 1), (31, 0, .06, 1)],
        "CarryLift": [(1, .08, .08, .25), (9, .9, .55, 0), (18, .86, .50, 0),
                      (26, .29, .25, .68), (31, 0, .06, 1)],
        "CarrySetDown": [(1, 0, .06, 1), (10, .12, .18, .78), (23, .87, .52, .12),
                         (31, .9, .55, 0)],
        "CarryWalk": [(1 + i * 2, 0, 0, 1) for i in range(len(walk_poses))],
    }
    for name, keys in clips.items():
        action = new_action(arm, name)
        for i, (frame, dip, lean, lift) in enumerate(keys):
            if name == "CarryWalk":
                for bone, basis in zip(arm.pose.bones, walk_poses[i]):
                    bone.matrix_basis = basis
                bpy.context.view_layer.update()
            else:
                reset_pose(arm)
                crouch(arm, dip, lean)
            for side, sign in (("L", 1), ("R", -1)):
                aim_arm(arm, side, (sign * .255, -.59 + .10 * lift, .40 + .58 * lift))
            record_pose(arm, frame)
        park_action(arm, action, name)


def mute_base_motion(arm):
    arm.animation_data.action = None
    for track in arm.animation_data.nla_tracks:
        track.mute = True


def author_duelist(arm):
    mute_base_motion(arm)
    # Each sequence uses frame 19 for contact. The right-hand offsets trace three distinct swings.
    swings = {
        "PilgrimCleave": (
            (1, .05, .05, -.15, -.34, -.36, 1.08),
            (8, .14, -.05, -.54, -.66, -.14, 1.51),
            (14, .24, .12, -.40, -.60, -.53, 1.39),
            (19, .28, .19, .25, .37, -.78, 1.10),
            (24, .11, .13, .46, .51, -.47, .96),
            (31, .03, .05, 0, -.34, -.36, 1.08),
        ),
        "PilgrimBackhand": (
            (1, .05, .05, .14, .20, -.44, 1.13),
            (9, .21, .16, .55, .54, -.41, .79),
            (14, .27, .18, .34, .26, -.73, .88),
            (19, .21, .10, -.30, -.63, -.68, 1.12),
            (25, .10, .02, -.46, -.70, -.29, 1.34),
            (31, .03, .05, 0, -.34, -.36, 1.08),
        ),
        "PilgrimOverhead": (
            (1, .09, .04, 0, -.30, -.35, 1.13),
            (7, .22, -.05, -.05, -.23, -.20, 1.67),
            (14, .06, -.18, -.04, -.15, -.22, 2.01),
            (19, .52, .56, .04, -.09, -.95, .69),
            (23, .47, .49, .10, -.15, -.80, .72),
            (31, .03, .05, 0, -.34, -.36, 1.08),
        ),
    }
    for name, keys in swings.items():
        action = new_action(arm, name)
        for frame, dip, lean, twist, x, y, z in keys:
            reset_pose(arm)
            crouch(arm, dip, lean)
            bend_bone(arm, "chest", lean * .35, 0, twist)
            bend_bone(arm, "head", -.20 * lean, 0, -.45 * twist)
            bpy.context.view_layer.update()
            aim_arm(arm, "R", (x, y, z))
            guard = (-.19 if name == "PilgrimOverhead" else .28, -.44, min(1.77, z + .17))
            aim_arm(arm, "L", guard)
            wrist = evaluated_head(arm, "hand.R")
            blade = Vector((.65 * twist, -.5, .65 if frame < 16 else -.36))
            direct_bone(arm, "hand.R", wrist + blade)
            record_pose(arm, frame)
        park_action(arm, action, name)


def author_blood_casts(arm):
    mute_base_motion(arm)
    idle = next(track.strips[0] for track in arm.animation_data.nla_tracks if track.name == "Idle")
    neutral = sample_walk(arm, idle, 2)[0]

    # Frame 16 is the release. The first and last frames reuse grounded idle.
    # Frame, forward lean, chest twist, head pitch, right wrist, left wrist.
    casts = {
        "BloodInvoke": (
            (5, -.06, .15, -.04, (-.40, -.03, 1.27), (.25, -.36, 1.22)),
            (11, -.10, .29, -.07, (-.45, .07, 1.41), (.19, -.49, 1.42)),
            (16, .17, -.21, -.12, (-.29, -.84, 1.37), (.19, -.42, 1.53)),
            (20, .20, -.28, -.14, (-.34, -.74, 1.30), (.29, -.36, 1.42)),
            (26, .06, -.04, -.07, (-.43, -.36, 1.10), (.36, -.26, 1.14)),
        ),
        "BloodMend": (
            (6, .05, -.08, .11, (-.45, -.21, 1.03), (.41, -.42, 1.31)),
            (12, .11, -.15, .18, (-.48, -.12, 1.00), (.24, -.44, 1.40)),
            (16, .07, -.11, .16, (-.46, -.09, 1.00), (.12, -.30, 1.33)),
            (21, -.05, .04, .03, (-.42, -.18, 1.01), (.39, -.39, 1.15)),
            (27, -.01, .01, .00, (-.39, -.22, 1.00), (.37, -.27, 1.02)),
        ),
    }
    for name, keys in casts.items():
        action = new_action(arm, name)
        for frame in (1, 31):
            for bone, pose in zip(arm.pose.bones, neutral):
                bone.matrix_basis = pose
            record_pose(arm, frame)

        for frame, lean, twist, head_pitch, right, left in keys:
            for bone, pose in zip(arm.pose.bones, neutral):
                bone.matrix_basis = pose
            bend_bone(arm, "spine", lean * .62, 0, twist * .22)
            bend_bone(arm, "chest", lean * .38, 0, twist * .78)
            bend_bone(arm, "head", head_pitch, 0, -twist * .70)
            if "cape" in arm.pose.bones:
                bend_bone(arm, "cape", .05 + .31 * lean, .11 * twist, .22 * twist)
            bpy.context.view_layer.update()
            aim_arm(arm, "R", right)
            aim_arm(arm, "L", left)

            if name == "BloodInvoke":
                right_fingers = Vector((-.05, -.54, .10 if frame < 16 else .22))
                left_fingers = Vector((.02, -.12, .39))
            else:
                right_fingers = Vector((-.14, -.10, -.32))
                left_fingers = (Vector((-.18, .11, .27)) if frame <= 16
                                else Vector((.24, -.18, -.30)))
            direct_bone(arm, "hand.R", evaluated_head(arm, "hand.R") + right_fingers)
            direct_bone(arm, "hand.L", evaluated_head(arm, "hand.L") + left_fingers)
            record_pose(arm, frame)
        park_action(arm, action, name, start_frame=0)


def author_rake(arm):
    mute_base_motion(arm)
    reset_pose(arm)
    bpy.context.view_layer.update()
    height = evaluated_head(arm, "head").z
    action = new_action(arm, "HollowRake")
    keys = (
        (1, .11, .17, .02, -.43, -.27, .47),
        (7, .49, .38, -.34, -.60, .12, .56),
        (14, .37, .37, -.29, -.72, -.48, .69),
        (19, .53, .61, .32, .43, -1.26, .43),
        (24, .57, .54, .42, .52, -.95, .32),
        (31, .11, .17, .02, -.43, -.27, .47),
    )
    for frame, dip, lean, twist, x, y, z in keys:
        reset_pose(arm)
        crouch(arm, dip, lean)
        bend_bone(arm, "chest", lean * .32, 0, twist)
        bend_bone(arm, "jaw", -.45 * dip)
        bpy.context.view_layer.update()
        aim_arm(arm, "R", (x, y, z * height))
        aim_arm(arm, "L", (.54, -.33 - .27 * dip, (.63 - .2 * dip) * height))
        record_pose(arm, frame)
    park_action(arm, action, "HollowRake")


def author_spider(arm):
    mute_base_motion(arm)
    action = new_action(arm, "AshPounce")
    keys = ((1, 0, 0, 0), (6, -.12, -.14, .60), (13, .14, -.28, -.43),
            (19, -.08, .42, -.74), (25, -.09, .30, .32), (31, 0, 0, 0))
    for frame, lift, pitch, curl in keys:
        reset_pose(arm)
        root = arm.pose.bones["root"]
        basis = (arm.matrix_world @ root.bone.matrix_local).to_3x3()
        root.location = basis.inverted() @ Vector((0, 0, lift))
        for bone in arm.pose.bones:
            if bone.name.startswith("leg") and "_upper." in bone.name:
                front = bone.name.startswith(("leg1", "leg2"))
                bend_bone(arm, bone.name, pitch * (.9 if front else -.5), 0,
                          curl * (.35 if bone.name.endswith(".L") else -.35))
            elif bone.name.startswith("leg") and "_lower." in bone.name:
                bend_bone(arm, bone.name, curl if bone.name.startswith("leg1") else curl * .4)
        if "head" in arm.pose.bones:
            bend_bone(arm, "head", pitch)
        bend_bone(arm, "abdomen", -.45 * pitch)
        bend_bone(arm, "jaw", -.65 * abs(curl))
        bend_bone(arm, "fang.L", 0, 0, .7 * curl)
        bend_bone(arm, "fang.R", 0, 0, -.7 * curl)
        record_pose(arm, frame)
    park_action(arm, action, "AshPounce")


def set_surface(material, palette, tint, roughness):
    material.name = palette + ".LevelOne"
    material.use_nodes = True
    shader = next(node for node in material.node_tree.nodes if node.type == "BSDF_PRINCIPLED")
    for name in ("Base Color", "Roughness"):
        input_socket = shader.inputs[name]
        for link in list(input_socket.links):
            material.node_tree.links.remove(link)
    shader.inputs["Base Color"].default_value = (*tint, 1)
    shader.inputs["Roughness"].default_value = roughness
    material.diffuse_color = (*tint, 1)


def finish_materials(scene, variant):
    surfaces = {slot.material for obj in scene.objects if obj.type == "MESH"
                for slot in obj.material_slots if slot.material}
    for material in surfaces:
        base = material.name.split(".")[0]
        if variant == "warehouse" and base == "DeadWood":
            set_surface(material, base, (.91, .73, .51), .96)
        elif variant == "archive" and base in ("SootStone", "Plaster"):
            set_surface(material, "SootStone", (.64, .79, .87), .58)
        elif variant == "salt" and base == "DeadWood":
            set_surface(material, base, (1, .91, .74), .89)


def cart_box(name, size, position, material, rotation=0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=position, rotation=(rotation, 0, 0))
    obj = bpy.context.object
    obj.name = name
    obj.dimensions = size
    obj.data.materials.append(material)


def build_salt_cart():
    wood = bpy.data.materials.new("DeadWood.SaltCart")
    iron = bpy.data.materials.new("RustedIron.SaltCart")
    set_surface(wood, "DeadWood", (.77, .58, .37), .94)
    set_surface(iron, "RustedIron", (.65, .61, .49), .86)
    for plank in range(5):
        cart_box("Cart bed plank", (.17, 1.16, .07), ((plank - 2) * .18, 0, .51), wood)
    for side in (-1, 1):
        cart_box("Cart sideboard", (.055, 1.15, .23), (side * .47, 0, .65), wood)
        cart_box("Cart drawbar", (.065, .75, .07), (side * .29, -.66, .48), wood)
        for end in (-1, 1):
            cart_box("Cart corner strap", (.065, .07, .28), (side * .48, end * .5, .65), iron)
        x = side * .55
        bpy.ops.mesh.primitive_torus_add(
            major_segments=16, minor_segments=6, major_radius=.35, minor_radius=.035,
            location=(x, .14, .39), rotation=(0, math.pi / 2, 0),
        )
        bpy.context.object.name = "Iron wheel rim"
        bpy.context.object.data.materials.append(iron)
        for spoke in range(4):
            cart_box("Wheel spoke", (.045, .69, .052), (x, .14, .39), wood,
                     spoke * math.pi / 4)
    bpy.ops.mesh.primitive_cylinder_add(
        vertices=12, radius=.065, depth=1.22, location=(0, .14, .39),
        rotation=(0, math.pi / 2, 0),
    )
    bpy.context.object.name = "Iron axle"
    bpy.context.object.data.materials.append(iron)


def refine_combat_geometry():
    for obj in bpy.context.scene.objects:
        if obj.type != "MESH":
            continue
        mesh = bmesh.new()
        try:
            mesh.from_mesh(obj.data)
            bmesh.ops.triangulate(mesh, faces=list(mesh.faces))
            # Keep blades and layered armor crisp. Round organic and cloth forms modestly.
            rigid = obj.name.startswith(("Weapon_", "Boots_", "Gear_", "Giant_Danger"))
            bmesh.ops.subdivide_edges(
                mesh, edges=list(mesh.edges), cuts=1,
                smooth=0 if rigid else .20, use_grid_fill=True,
            )
            bmesh.ops.triangulate(mesh, faces=list(mesh.faces))
            mesh.normal_update()
            mesh.to_mesh(obj.data)
            obj.data.update()
        finally:
            mesh.free()


def export_variant(root, source, output, animation=None, material=None):
    original_scene = bpy.context.window.scene
    scene = bpy.data.scenes.new("LevelOne_" + output)
    old_objects = set(bpy.data.objects)
    old_actions = set(bpy.data.actions)
    old_materials = set(bpy.data.materials)
    bpy.context.window.scene = scene
    try:
        scene.render.fps = 30
        if source:
            bpy.ops.import_scene.gltf(filepath=root + "/" + source)
        else:
            build_salt_cart()
        if animation:
            arm = next(obj for obj in scene.objects if obj.type == "ARMATURE")
            if animation in ("carry", "duelist", "grounded"):
                from level_one_gait import author_grounded_gaits

                helpers = dict(
                    reset_pose=reset_pose, record_pose=record_pose, new_action=new_action,
                    park_action=park_action, bend_bone=bend_bone,
                )
                author_grounded_gaits(arm, helpers)
            if animation == "slam":
                author_slam(arm)
            elif animation == "duelist":
                author_duelist(arm)
                author_blood_casts(arm)
            elif animation == "rake":
                author_rake(arm)
            elif animation == "pounce":
                author_spider(arm)
            elif animation == "detail":
                refine_combat_geometry()
                # glTF import places NLA strips at the scene's first frame.
                # Keep the two release poses at time 0.5 in both detail variants.
                for track in arm.animation_data.nla_tracks:
                    if track.name in ("BloodInvoke", "BloodMend"):
                        strip = track.strips[0]
                        duration = strip.frame_end - strip.frame_start
                        strip.frame_start = 0
                        strip.frame_end = duration
            elif animation == "carry":
                author_carry(arm)
            charge_clips = {
                "slam": "BellCrashTumble",
                "rake": "ThornDiveTumble",
                "pounce": "AshVaultTumble",
            }
            if animation in charge_clips:
                from level_one_charge import author_charge

                helpers = dict(
                    mute_base_motion=mute_base_motion, sample_walk=sample_walk,
                    reset_pose=reset_pose, record_pose=record_pose, new_action=new_action,
                    park_action=park_action, bend_bone=bend_bone, evaluated_head=evaluated_head,
                )
                author_charge(arm, helpers, charge_clips[animation])
            for track in arm.animation_data.nla_tracks:
                track.mute = False
        if material:
            finish_materials(scene, material)
        bpy.ops.export_scene.gltf(
            filepath=root + "/LevelOne/" + output + ".glb",
            export_format="GLB",
            use_active_scene=True,
            export_image_format="NONE",
            export_animations=animation is not None,
            export_animation_mode="NLA_TRACKS",
            export_force_sampling=True,
        )
        print("Exported", output)
    finally:
        bpy.context.window.scene = original_scene
        bpy.data.scenes.remove(scene)
        for obj in set(bpy.data.objects) - old_objects:
            bpy.data.objects.remove(obj, do_unlink=True)
        for action in set(bpy.data.actions) - old_actions:
            bpy.data.actions.remove(action, do_unlink=True)
        for material in set(bpy.data.materials) - old_materials:
            bpy.data.materials.remove(material, do_unlink=True)


def author_level_one(resource_root):
    export_variant(resource_root, "Creatures/Giant/Danger_RibBrute.glb", "LevelOne_RibBrute",
                   animation="slam")
    for character in ("Body_7H", "Pilgrim", "Scavenger"):
        export_variant(resource_root, f"Characters/Presets/{character}.glb",
                       "LevelOne_" + character, animation="carry")
    export_variant(resource_root, "Environment/Architecture/Floor_Wood_2m.glb",
                   "Warehouse_Deck", material="warehouse")
    export_variant(resource_root, "Environment/Architecture/Floor_Stone_2m.glb",
                   "Archive_WetSlabs", material="archive")
    export_variant(resource_root, "Environment/Architecture/Wall_Window_2m.glb",
                   "Archive_WetWindow", material="archive")
    export_variant(resource_root, "Environment/Architecture/Fence_2m.glb",
                   "SaltRoad_Stockade", material="salt")
    export_variant(resource_root, None, "SaltRoad_Handcart")


def author_level_one_combat(resource_root):
    export_variant(resource_root, "Characters/Presets/Pilgrim.glb", "LevelOne_Duelist",
                   animation="duelist")
    export_variant(resource_root, "Creatures/Giant/Weak_HollowThrall.glb", "LevelOne_HollowThrall",
                   animation="rake")
    export_variant(resource_root, "Creatures/Spider/Weak_AshWeaver.glb", "LevelOne_AshWeaver",
                   animation="pounce")


def author_level_one_combat_detail(resource_root):
    for name in ("LevelOne_Duelist", "LevelOne_HollowThrall", "LevelOne_AshWeaver",
                 "LevelOne_RibBrute"):
        export_variant(resource_root, f"LevelOne/{name}.glb", name + "_High",
                       animation="detail")


def author_level_one_humanoids(resource_root):
    export_variant(resource_root, "Characters/Presets/Pilgrim.glb", "LevelOne_Duelist",
                   animation="duelist")
    for name in ("Body_7H", "Pilgrim", "Scavenger", "Warden", "Healer", "InfectedWanderer"):
        export_variant(resource_root, f"Characters/Presets/{name}.glb", "LevelOne_" + name,
                       animation="carry" if name in ("Body_7H", "Pilgrim", "Scavenger")
                       else "grounded")
    export_variant(resource_root, "LevelOne/LevelOne_Duelist.glb", "LevelOne_Duelist_High",
                   animation="detail")


def author_level_one_charges(resource_root):
    creatures = (
        ("Giant/Danger_RibBrute", "LevelOne_RibBrute", "slam"),
        ("Giant/Weak_HollowThrall", "LevelOne_HollowThrall", "rake"),
        ("Spider/Weak_AshWeaver", "LevelOne_AshWeaver", "pounce"),
    )
    for source, name, motion in creatures:
        export_variant(resource_root, f"Creatures/{source}.glb", name, animation=motion)
        export_variant(resource_root, f"LevelOne/{name}.glb", name + "_High", animation="detail")
