"""Bake ground contacts for the in-place Human_7H_v1 gait clips."""

import math

import bpy
from mathutils import Quaternion, Vector


WALK_DISTANCE = 1.1333333
RUN_DISTANCE = 2.175
FORWARD = Vector((0, -1, 0))
RIGHT_AXIS = Vector((1, 0, 0))
SIDES = ("L", "R")
CLIPS = {
    "Idle": 60,
    "Walk": 32,
    "Run": 24,
    "WalkToRun": 18,
    "RunToWalk": 20,
}


def mix(a, b, t):
    return a + (b - a) * t


def ease(t):
    t = min(1.0, max(0.0, t))
    return t * t * (3.0 - 2.0 * t)


def travel_profile(clip):
    start = .08 if clip == "RunToWalk" else 0.0
    span = .34 if clip in ("WalkToRun", "RunToWalk") else 1.0
    initial = float(clip in ("Run", "RunToWalk"))
    final = float(clip in ("Run", "WalkToRun"))
    return start, span, initial, final


def run_weight(travel, phase):
    start, span, initial, final = travel
    return mix(initial, final, ease((phase - start) / span))


def travel_position(travel, phase):
    # Integral of the speed ramp, extended on both sides for adjacent footfalls.
    start, span, initial, final = travel
    p = (phase - start) / span
    u = min(1.0, max(0.0, p))
    ramp_area = u ** 3 - u ** 4 / 2 + max(0.0, p - 1.0)
    run_area = initial * p + (final - initial) * ramp_area
    return span * (WALK_DISTANCE * p + (RUN_DISTANCE - WALK_DISTANCE) * run_area)


def footfall(travel, phase):
    run = run_weight(travel, phase)
    stance = mix(.62, .42, run)
    reach = mix(WALK_DISTANCE, RUN_DISTANCE, run) * stance / 2
    return travel_position(travel, phase) + reach, stance, run


def sole_profile(arm, bone_name, ankle, scale):
    points = []
    for obj in bpy.context.scene.objects:
        if obj.type != "MESH" or not any(
            modifier.type == "ARMATURE" and modifier.object == arm for modifier in obj.modifiers
        ):
            continue
        group = obj.vertex_groups.get(bone_name)
        if group is None:
            continue
        for vertex in obj.data.vertices:
            if any(weight.group == group.index and weight.weight >= .90 for weight in vertex.groups):
                point = obj.matrix_world @ vertex.co - ankle
                if point.z < -.025 * scale:
                    points.append(point)

    if not points:
        points = [Vector((0, y * scale, z * scale))
                  for y, z in ((.045, -.075), (-.065, -.105), (-.16, -.075))]

    base = min(point.z for point in points)
    front = min(point.y for point in points)
    rear = max(point.y for point in points)
    heel = Vector((0, mix(rear, front, .18), base))
    toe = Vector((0, mix(rear, front, .82), base))
    return points, base, heel, toe


def lower_body(arm):
    world = arm.matrix_world.copy()
    scale = world.to_scale().z
    legs = {}
    for side in SIDES:
        bones = [arm.pose.bones[name + "." + side] for name in ("thigh", "shin", "foot")]
        rest = [world @ bone.bone.matrix_local for bone in bones]
        sole = sole_profile(arm, bones[-1].name, rest[-1].translation, scale)
        legs[side] = (bones, rest, sole)
    return scale, legs


def foot_pose(travel, phase, side, rest, sole, scale):
    offset = 0.0 if side == "L" else .5
    strike_phase = math.floor(phase + offset) - offset
    stride_phase = phase - strike_phase
    start, stance, run = footfall(travel, strike_phase)
    landing_yaw = (.075 if side == "L" else -.095)
    width = mix(.82, .69, run)

    if stride_phase <= stance:
        load = stride_phase / stance
        forward = start
        pitch = -.20 * (1.0 - run) * (1.0 - ease(load / .24))
        pitch += mix(.40, .51, run) * ease((load - .56) / .44)
        lift = 0.0
    else:
        swing = (stride_phase - stance) / (1.0 - stance)
        stop, _, next_run = footfall(travel, strike_phase + 1.0)
        forward = mix(start, stop, ease(swing))
        swing_run = mix(run, next_run, ease(swing))
        lift = mix(.12, .31, swing_run) * math.sin(math.pi * swing) ** 1.5
        width = mix(width, mix(.82, .69, next_run), ease(swing))
        width += .08 * math.sin(math.pi * swing) ** 2
        pitch = mix(.40, .51, run) * (1.0 - ease(swing / .54))
        pitch -= mix(.20, .0, next_run) * ease((swing - .57) / .43)

    yaw = Quaternion((0, 0, 1), landing_yaw)
    rotation = yaw @ Quaternion(RIGHT_AXIS, pitch)
    points, floor, heel, toe = sole
    pivot = heel if pitch < 0 else toe
    ankle = rest[-1].translation.copy()
    ankle.x *= width
    ankle += FORWARD * ((forward - travel_position(travel, phase)) * scale)
    ankle += yaw @ pivot - rotation @ pivot
    ankle.z = rest[-1].translation.z + floor + lift * scale
    ankle.z -= min((rotation @ point).z for point in points)
    return ankle, rotation


def install_bone_pose(bone, world_pose, parent_pose, world_inverse):
    pose = world_inverse @ world_pose
    bone.matrix_basis = bone.bone.convert_local_to_pose(
        pose, bone.bone.matrix_local, parent_matrix=parent_pose,
        parent_matrix_local=bone.parent.bone.matrix_local, invert=True,
    )
    return pose


def solve_leg(leg, target, foot_rotation, arm_world, world_inverse, side):
    bones, rest, _ = leg
    thigh, shin, foot = bones
    pelvis_matrix = thigh.parent.matrix
    hip = arm_world @ thigh.head
    upper = rest[1].translation - rest[0].translation
    lower = rest[2].translation - rest[1].translation
    offset = target - hip
    direction = offset.normalized()
    distance = min(offset.length, upper.length + lower.length - .0001)
    ankle = hip + direction * distance

    # The knee pole stays forward and slightly outward as the pelvis transfers load.
    pole = Vector((.085 if side == "L" else -.085, -1, 0))
    bend = (pole - direction * pole.dot(direction)).normalized()
    along = (upper.length_squared - lower.length_squared + distance ** 2) / (2 * distance)
    knee = hip + direction * along + bend * math.sqrt(max(0.0, upper.length_squared - along ** 2))
    swing = upper.rotation_difference(knee - hip)
    world_pose = swing.to_matrix().to_4x4() @ rest[0]
    world_pose.translation = hip
    parent_pose = install_bone_pose(thigh, world_pose, pelvis_matrix, world_inverse)

    swing = lower.rotation_difference(ankle - knee)
    world_pose = swing.to_matrix().to_4x4() @ rest[1]
    world_pose.translation = knee
    parent_pose = install_bone_pose(shin, world_pose, parent_pose, world_inverse)

    world_pose = foot_rotation.to_matrix().to_4x4() @ rest[2]
    world_pose.translation = ankle
    install_bone_pose(foot, world_pose, parent_pose, world_inverse)


def animate_torso(arm, helpers, phase, run, idle):
    beat = math.tau * phase
    step = math.sin(beat)
    twist = math.cos(beat - .16)
    if idle:
        helpers["bend_bone"](arm, "pelvis", .007, -.012 + .010 * step, .007 * step)
        helpers["bend_bone"](arm, "spine", .015 + .013 * step, .01 * step)
        helpers["bend_bone"](arm, "chest", .010 + .018 * step, .006 * step)
        helpers["bend_bone"](arm, "neck", -.009 * step)
        helpers["bend_bone"](arm, "head", -.020 - .020 * step, -.011 * step, .014 * twist)
    else:
        hip_twist = -mix(.045, .072, run) * twist
        helpers["bend_bone"](arm, "pelvis", mix(.020, .12, run), -.033 * step, hip_twist)
        helpers["bend_bone"](arm, "spine", mix(.016, .095, run), .014 * step, -.77 * hip_twist)
        helpers["bend_bone"](arm, "chest", .015 - .015 * run, .023 * step, -1.47 * hip_twist)
        helpers["bend_bone"](arm, "neck", -.012 - .10 * run, -.012 * step, .55 * hip_twist)
        helpers["bend_bone"](arm, "head", -.028 - .095 * run, .008 * step, .48 * hip_twist)

    for side in SIDES:
        sign = 1 if side == "L" else -1
        lead = sign * math.cos(beat - (.32 if side == "L" else .45))
        swing = mix(.27, .61, run) * lead * (1.0 if side == "L" else .90)
        if idle:
            swing = .03 * lead
        flex = mix(.16, .92, run) - mix(.055, .16, run) * lead
        helpers["bend_bone"](arm, "upper_arm." + side, swing - .027,
                          sign * (.48 - .025 * lead), .025 * lead)
        helpers["bend_bone"](arm, "forearm." + side, -flex, sign * .095)
        helpers["bend_bone"](arm, "hand." + side, .045 + .047 * lead, sign * .04)

    if "cape" in arm.pose.bones:
        flutter = .012 * step if idle else .045 * math.sin(2 * beat - .65)
        helpers["bend_bone"](arm, "cape", .05 + .26 * run + flutter, .021 * step, .034 * step)


def pose_frame(arm, helpers, travel, phase, scale, legs, idle):
    helpers["reset_pose"](arm)
    run = run_weight(travel, phase)
    animate_torso(arm, helpers, phase, run, idle)
    pelvis = arm.pose.bones["pelvis"]
    world = arm.matrix_world
    inverse = world.inverted()
    pelvis_basis = (world @ pelvis.bone.matrix_local).to_3x3().inverted()
    beat = math.tau * phase
    if idle:
        shift = Vector((-.018 + .013 * math.sin(beat), 0, -.027 + .006 * math.sin(beat)))
        feet = {side: (leg[1][-1].translation, Quaternion((0, 0, 1), 0.0))
                for side, leg in legs.items()}
    else:
        walk_bob = -.076 - .028 * math.cos(2 * beat - .24)
        run_bob = -.094 - .050 * math.cos(2 * beat - .64)
        shift = Vector((mix(.043, .025, run) * math.sin(beat - .11),
                        .009 * math.sin(2 * beat), mix(walk_bob, run_bob, run)))
        feet = {side: foot_pose(travel, phase, side, leg[1], leg[2], scale)
                for side, leg in legs.items()}

    pelvis.location = pelvis_basis @ (shift * scale)
    bpy.context.view_layer.update()

    # Give the pelvis enough reach before solving so a long step keeps its contact.
    drop = 0.0
    for side, (bones, rest, _) in legs.items():
        thigh = bones[0]
        delta = (world @ thigh.head) - feet[side][0]
        limit = (rest[1].translation - rest[0].translation).length
        limit += (rest[2].translation - rest[1].translation).length - .008 * scale
        vertical = math.sqrt(max(0.0, limit ** 2 - delta.x ** 2 - delta.y ** 2))
        drop = max(drop, delta.z - vertical)
    if drop > 0:
        pelvis.location -= pelvis_basis @ Vector((0, 0, drop))
        bpy.context.view_layer.update()

    for side, leg in legs.items():
        ankle, rotation = feet[side]
        solve_leg(leg, ankle, rotation, world, inverse, side)


def author_grounded_gaits(arm, helpers):
    """Replace the five gait tracks and leave the NLA muted for further authoring."""
    required = ["pelvis", "spine", "chest", "neck", "head"]
    required += [f"{part}.{side}" for side in SIDES
                 for part in ("thigh", "shin", "foot", "upper_arm", "forearm", "hand")]
    missing = [name for name in required if name not in arm.pose.bones]
    if missing:
        raise ValueError(f"{arm.name} cannot use the humanoid gait: {', '.join(missing)}")

    data = arm.animation_data_create()
    data.action = None
    for track in list(data.nla_tracks):
        if track.name in CLIPS:
            data.nla_tracks.remove(track)
        else:
            track.mute = True
    helpers["reset_pose"](arm)
    bpy.context.view_layer.update()
    scale, legs = lower_body(arm)

    for name, last_frame in CLIPS.items():
        action = helpers["new_action"](arm, name)
        travel = travel_profile(name)
        for frame in range(1, last_frame + 1):
            phase = travel[0] + travel[1] * (frame - 1) / (last_frame - 1)
            pose_frame(arm, helpers, travel, phase, scale, legs, name == "Idle")
            helpers["record_pose"](arm, frame)
        helpers["park_action"](arm, action, name)
