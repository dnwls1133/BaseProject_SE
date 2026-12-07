"""In-place body motion for LevelOne's collision-driven creature charges."""

import math

import bpy
from mathutils import Euler, Vector


# Contact is frame 20. During this clip only the game advances the horizontal world position.
# Frames, body pitch, sideways roll, twist, limb tuck, clearance above the authored floor.
CHARGES = {
    "ThornDiveTumble": (
        (1, 0, 0, 0, 0, 0), (9, .34, -.11, -.21, .85, 0),
        (14, 1.20, -.10, -.14, .45, .31), (17, 1.35, .24, .22, .27, .39),
        (20, 1.06, .47, .30, .71, .02), (24, 1.88, .74, .24, 1, .03),
        (29, 2.98, .66, .36, .98, .025), (34, 4.26, .48, .26, .88, .02),
        (39, 5.29, .33, .12, .91, 0), (44, 6.58, -.19, -.18, .65, 0),
        (49, 6.45, .11, .12, .35, 0), (56, 0, 0, 0, 0, 0),
    ),
    "BellCrashTumble": (
        (1, 0, 0, 0, 0, 0), (9, .16, .18, .09, .88, 0),
        (14, .73, .16, .03, .52, .23), (17, .94, -.07, -.09, .26, .32),
        (20, 1.13, -.14, -.18, .74, 0), (25, 1.37, -.84, -.36, 1, 0),
        (31, 1.63, -1.65, -.67, .82, 0), (36, 1.18, -1.04, -.37, .95, 0),
        (41, .58, -.40, .05, .92, 0), (47, .37, .12, .20, .57, 0),
        (52, -.09, -.09, -.14, .24, 0), (56, 0, 0, 0, 0, 0),
    ),
    "AshVaultTumble": (
        (1, 0, 0, 0, 0, 0), (9, -.28, -.13, .10, .86, 0),
        (13, .37, -.13, .03, .44, .36), (17, .84, .13, -.12, .31, .49),
        (20, .71, .35, -.15, .51, 0), (24, .08, 1.10, .14, .94, .015),
        (29, -.27, 2.67, .04, 1, .02), (34, .37, 4.35, -.14, .89, .035),
        (39, .23, 5.60, -.26, .70, 0), (45, -.24, 6.53, .22, .52, 0),
        (51, .11, 6.17, -.09, .20, 0), (56, 0, 0, 0, 0, 0),
    ),
}


def giant_limbs(arm, helpers, frame, tuck, roll, heavy):
    brace = .80 if 18 <= frame <= 25 or 37 <= frame <= 50 else .36
    for side, sign in (("L", 1), ("R", -1)):
        stagger = .28 * sign * math.sin(frame * .31)
        reach = brace + (.24 if heavy else .12) * sign * roll
        helpers["bend_bone"](arm, "upper_arm." + side, -reach + stagger, sign * .68)
        helpers["bend_bone"](arm, "forearm." + side, -(.28 + .78 * tuck + stagger))
        helpers["bend_bone"](arm, "hand." + side, .16 + .38 * brace, .08 * sign)
        helpers["bend_bone"](arm, "thigh." + side, -.70 * tuck + stagger)
        helpers["bend_bone"](arm, "shin." + side, 1.46 * tuck + .14 * sign)
        helpers["bend_bone"](arm, "foot." + side, -.49 * tuck)
    helpers["bend_bone"](arm, "spine", .30 * tuck, -roll * .12)
    helpers["bend_bone"](arm, "head", -.11 * tuck, -.13 * roll, .12 * roll)
    helpers["bend_bone"](arm, "jaw", -.17 - .56 * tuck)


def spider_limbs(arm, helpers, frame, tuck, roll):
    for index in range(1, 5):
        for side, sign in (("L", 1), ("R", -1)):
            reach = .20 * math.sin(index * 1.42 + sign + frame * .39) * tuck
            brace = .31 if (index <= 2 and 18 <= frame <= 24) else 0
            helpers["bend_bone"](arm, f"leg{index}_upper.{side}", reach - brace,
                              sign * (.51 * tuck + .24 * math.sin(roll)), sign * reach)
            helpers["bend_bone"](arm, f"leg{index}_lower.{side}", .35 * tuck - brace,
                              -sign * .77 * tuck, sign * reach)
    helpers["bend_bone"](arm, "abdomen", -.28 * tuck, -.21 * math.sin(roll))
    helpers["bend_bone"](arm, "head", -.16 + .42 * tuck, -.12 * math.sin(roll))
    helpers["bend_bone"](arm, "jaw", -.54 * tuck)


def floor_height(meshes):
    graph = bpy.context.evaluated_depsgraph_get()
    lowest = math.inf
    for mesh in meshes:
        posed = mesh.evaluated_get(graph)
        matrix = posed.matrix_world
        surface = posed.to_mesh()
        try:
            for vertex in surface.vertices:
                lowest = min(lowest, (matrix @ vertex.co).z)
        finally:
            posed.to_mesh_clear()
    return lowest


def clearance_at(keys, frame):
    for first, last in zip(keys, keys[1:]):
        if frame <= last[0]:
            blend = (frame - first[0]) / (last[0] - first[0])
            blend = blend * blend * (3 - 2 * blend)
            return first[-1] + (last[-1] - first[-1]) * blend
    return 0


def author_charge(arm, helpers, name):
    keys = CHARGES[name]
    scene = bpy.context.scene
    helpers["mute_base_motion"](arm)
    idle = next(track.strips[0] for track in arm.animation_data.nla_tracks if track.name == "Idle")
    idle_pose = helpers["sample_walk"](arm, idle, 2)[0]
    helpers["reset_pose"](arm)
    bpy.context.view_layer.update()
    root = arm.pose.bones["root"]
    basis = (arm.matrix_world @ root.bone.matrix_local).to_3x3().inverted()
    spider = name == "AshVaultTumble"
    body = "body" if spider else "pelvis"
    pivot = helpers["evaluated_head"](arm, body) - helpers["evaluated_head"](arm, "root")
    meshes = [obj for obj in scene.objects if obj.type == "MESH"]
    action = helpers["new_action"](arm, name)
    previous_rotation = None

    for frame, pitch, roll, twist, tuck, _ in keys:
        helpers["reset_pose"](arm)
        if frame in (1, 56):
            for bone, pose in zip(arm.pose.bones, idle_pose):
                bone.matrix_basis = pose
        else:
            if spider:
                spider_limbs(arm, helpers, frame, tuck, roll)
            else:
                giant_limbs(arm, helpers, frame, tuck, roll, name == "BellCrashTumble")
            rotation = Euler((pitch, roll, twist)).to_matrix()
            helpers["bend_bone"](arm, "root", pitch, roll, twist)
            imbalance = Vector((.14 * math.sin(roll), .12 * math.sin(pitch), 0))
            root.location = basis @ (pivot - rotation @ pivot + imbalance)
        if previous_rotation and previous_rotation.dot(root.rotation_quaternion) < 0:
            root.rotation_quaternion.negate()
        previous_rotation = root.rotation_quaternion.copy()
        helpers["record_pose"](arm, frame)

    scene.frame_set(1)
    baseline = floor_height(meshes)
    if not math.isfinite(baseline):
        raise RuntimeError(f"No evaluated skin found for {name}")
    grounded = []
    for frame in range(1, 57):
        scene.frame_set(frame)
        correction = baseline + clearance_at(keys, frame) - floor_height(meshes)
        grounded.append(root.location + basis @ Vector((0, 0, correction)))
    for frame, location in enumerate(grounded, 1):
        root.location = location
        root.keyframe_insert(data_path="location", frame=frame)
    helpers["park_action"](arm, action, name)
