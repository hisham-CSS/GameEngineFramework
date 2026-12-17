#!/usr/bin/env python3
"""Generate the stylized articulated skinned glTF 2.0 characters for the 3D Platformer demo.

Standard library only (reproducible with zero external tools):
    python scripts/generate_platformer_assets.py

Outputs:
  - Editor/src/Exported/Model/platformer_hero.gltf   (8-joint hero, 4 PBR mats, idle/run/jump/celebrate)
  - Editor/src/Exported/Model/platformer_enemy.gltf  (7-joint sentinel bot, 3 PBR mats, patrol/chase/alert)

All clips are sampled strictly on the engine's 60 Hz integer frame grid so both
Model::Decode and AssetCooker validation pass cleanly.
"""
import base64
import json
import math
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "Editor", "src", "Exported", "Model")
FPS = 60.0

FLOAT, UBYTE, USHORT = 5126, 5121, 5123
ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963


def f32(vals):
    return struct.pack("<%df" % len(vals), *vals)


def u16(vals):
    return struct.pack("<%dH" % len(vals), *vals)


def u8(vals):
    return struct.pack("<%dB" % len(vals), *vals)


def pad4(b):
    return b + b"\0" * ((4 - len(b) % 4) % 4)


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return [
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    ]


def quat_axis_angle(axis, deg):
    x, y, z = axis
    l = math.sqrt(x * x + y * y + z * z)
    if l < 1e-8:
        return [0.0, 0.0, 0.0, 1.0]
    x, y, z = x / l, y / l, z / l
    h = math.radians(deg) * 0.5
    s = math.sin(h)
    return [x * s, y * s, z * s, math.cos(h)]


def quat_euler_yxz(rx_deg=0.0, ry_deg=0.0, rz_deg=0.0):
    qy = quat_axis_angle((0, 1, 0), ry_deg)
    qx = quat_axis_angle((1, 0, 0), rx_deg)
    qz = quat_axis_angle((0, 0, 1), rz_deg)
    return quat_mul(quat_mul(qy, qx), qz)


def translate_mat4(x, y, z):
    return [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1]


class PrimitiveBuilder:
    """Accumulates axis-aligned boxes skinned to a single joint index per part."""

    def __init__(self):
        self.pos = []
        self.nrm = []
        self.uv = []
        self.joints = []
        self.weights = []
        self.idx = []

    def add_box(self, cx, cy, cz, sx, sy, sz, joint_idx):
        hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
        faces = [
            # +Z (front)
            ((0, 0, 1), [(-hx, -hy, hz), (hx, -hy, hz), (hx, hy, hz), (-hx, hy, hz)]),
            # -Z (back)
            ((0, 0, -1), [(hx, -hy, -hz), (-hx, -hy, -hz), (-hx, hy, -hz), (hx, hy, -hz)]),
            # +X (right)
            ((1, 0, 0), [(hx, -hy, hz), (hx, -hy, -hz), (hx, hy, -hz), (hx, hy, hz)]),
            # -X (left)
            ((-1, 0, 0), [(-hx, -hy, -hz), (-hx, -hy, hz), (-hx, hy, hz), (-hx, hy, -hz)]),
            # +Y (top)
            ((0, 1, 0), [(-hx, hy, hz), (hx, hy, hz), (hx, hy, -hz), (-hx, hy, -hz)]),
            # -Y (bottom)
            ((0, -1, 0), [(-hx, -hy, -hz), (hx, -hy, -hz), (hx, -hy, hz), (-hx, -hy, hz)]),
        ]
        uvs = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]
        for normal, corners in faces:
            base = len(self.pos) // 3
            for (x, y, z), (u, v) in zip(corners, uvs):
                self.pos.extend([cx + x, cy + y, cz + z])
                self.nrm.extend(normal)
                self.uv.extend([u, v])
                self.joints.extend([joint_idx, 0, 0, 0])
                self.weights.extend([1.0, 0.0, 0.0, 0.0])
            self.idx.extend([base, base + 1, base + 2, base, base + 2, base + 3])


class GltfBuilder:
    def __init__(self):
        self.doc = {
            "asset": {"version": "2.0", "generator": "scripts/generate_platformer_assets.py"},
            "scene": 0,
            "scenes": [{"nodes": []}],
            "nodes": [],
            "meshes": [],
            "materials": [],
            "accessors": [],
            "bufferViews": [],
            "buffers": [],
            "skins": [],
            "animations": [],
        }
        self.blobs = []

    def accessor(self, blob, ctype, count, kind, min_=None, max_=None, target=None):
        blob = pad4(blob)
        off = sum(len(b) for b in self.blobs)
        self.blobs.append(blob)
        bv = {"buffer": 0, "byteOffset": off, "byteLength": len(blob)}
        if target is not None:
            bv["target"] = target
        self.doc["bufferViews"].append(bv)
        acc = {
            "bufferView": len(self.doc["bufferViews"]) - 1,
            "componentType": ctype,
            "count": count,
            "type": kind,
        }
        if min_ is not None:
            acc["min"] = min_
        if max_ is not None:
            acc["max"] = max_
        self.doc["accessors"].append(acc)
        return len(self.doc["accessors"]) - 1

    def material(self, name, base_color, metallic=0.1, roughness=0.5, emissive=None):
        mat = {
            "name": name,
            "pbrMetallicRoughness": {
                "baseColorFactor": list(base_color),
                "metallicFactor": metallic,
                "roughnessFactor": roughness,
            },
        }
        if emissive is not None:
            mat["emissiveFactor"] = list(emissive)
        self.doc["materials"].append(mat)
        return len(self.doc["materials"]) - 1

    def node(self, name, **kw):
        n = {"name": name}
        n.update(kw)
        self.doc["nodes"].append(n)
        return len(self.doc["nodes"]) - 1

    def add_skinned_mesh(self, name, prims_with_mat):
        primitives = []
        for mat_idx, pb in prims_with_mat:
            nverts = len(pb.pos) // 3
            pmin = [min(pb.pos[i::3]) for i in range(3)]
            pmax = [max(pb.pos[i::3]) for i in range(3)]
            attrs = {
                "POSITION": self.accessor(f32(pb.pos), FLOAT, nverts, "VEC3", pmin, pmax, ARRAY_BUFFER),
                "NORMAL": self.accessor(f32(pb.nrm), FLOAT, nverts, "VEC3", target=ARRAY_BUFFER),
                "TEXCOORD_0": self.accessor(f32(pb.uv), FLOAT, nverts, "VEC2", target=ARRAY_BUFFER),
                "JOINTS_0": self.accessor(u8(pb.joints), UBYTE, nverts, "VEC4", target=ARRAY_BUFFER),
                "WEIGHTS_0": self.accessor(f32(pb.weights), FLOAT, nverts, "VEC4", target=ARRAY_BUFFER),
            }
            idx_acc = self.accessor(u16(pb.idx), USHORT, len(pb.idx), "SCALAR", target=ELEMENT_ARRAY_BUFFER)
            primitives.append({"attributes": attrs, "indices": idx_acc, "material": mat_idx, "mode": 4})
        self.doc["meshes"].append({"name": name, "primitives": primitives})
        return len(self.doc["meshes"]) - 1

    def add_skin(self, joint_nodes, world_rest_positions, skeleton_root):
        ibms = []
        for wx, wy, wz in world_rest_positions:
            ibms.extend(translate_mat4(-wx, -wy, -wz))
        ibm_acc = self.accessor(f32(ibms), FLOAT, len(joint_nodes), "MAT4")
        self.doc["skins"].append(
            {"joints": joint_nodes, "inverseBindMatrices": ibm_acc, "skeleton": skeleton_root}
        )
        return len(self.doc["skins"]) - 1

    def add_clip(self, name, frame_count, channels_spec):
        """channels_spec: list of (node_idx, path 'translation'|'rotation', list_of_values)."""
        times = [k / FPS for k in range(frame_count)]
        time_acc = self.accessor(f32(times), FLOAT, frame_count, "SCALAR", [times[0]], [times[-1]])
        samplers = []
        channels = []
        for node_idx, path, values in channels_spec:
            flat = []
            for v in values:
                flat.extend(v)
            kind = "VEC3" if path == "translation" else "VEC4"
            out_acc = self.accessor(f32(flat), FLOAT, frame_count, kind)
            s_idx = len(samplers)
            samplers.append({"input": time_acc, "output": out_acc, "interpolation": "LINEAR"})
            channels.append({"sampler": s_idx, "target": {"node": node_idx, "path": path}})
        self.doc["animations"].append({"name": name, "samplers": samplers, "channels": channels})

    def write(self, out_path):
        buf = b"".join(self.blobs)
        self.doc["buffers"] = [
            {
                "byteLength": len(buf),
                "uri": "data:application/octet-stream;base64," + base64.b64encode(buf).decode("ascii"),
            }
        ]
        os.makedirs(os.path.dirname(out_path), exist_ok=True)
        with open(out_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(self.doc, f, indent=1)
            f.write("\n")


def build_platformer_hero(path):
    """Stylized 8-joint explorer bot/hero (feet at y=0, height ~1.72m)."""
    g = GltfBuilder()

    m_armor = g.material("HeroArmorCobalt", [0.16, 0.45, 0.92, 1.0], metallic=0.35, roughness=0.32)
    m_trim  = g.material("HeroTrimIvory",   [0.90, 0.93, 0.97, 1.0], metallic=0.12, roughness=0.38)
    m_joint = g.material("HeroJointDark",   [0.14, 0.16, 0.21, 1.0], metallic=0.65, roughness=0.35)
    m_visor = g.material("HeroVisorCyan",   [0.20, 0.90, 1.00, 1.0], metallic=0.10, roughness=0.15,
                         emissive=[0.18, 0.85, 1.00])

    # Joint world rest positions (parent-first order):
    # 0: root   (0, 0, 0)
    # 1: pelvis (0, 0.72, 0)         parent 0
    # 2: torso  (0, 0.96, 0)         parent 1
    # 3: head   (0, 1.44, 0)         parent 2
    # 4: arm_l  (-0.34, 1.30, 0)     parent 2
    # 5: arm_r  ( 0.34, 1.30, 0)     parent 2
    # 6: leg_l  (-0.15, 0.72, 0)     parent 1
    # 7: leg_r  ( 0.15, 0.72, 0)     parent 1
    world_pos = [
        (0.0, 0.0, 0.0),
        (0.0, 0.72, 0.0),
        (0.0, 0.96, 0.0),
        (0.0, 1.44, 0.0),
        (-0.34, 1.30, 0.0),
        (0.34, 1.30, 0.0),
        (-0.15, 0.72, 0.0),
        (0.15, 0.72, 0.0),
    ]

    p_armor = PrimitiveBuilder()
    p_trim  = PrimitiveBuilder()
    p_joint = PrimitiveBuilder()
    p_visor = PrimitiveBuilder()

    # Pelvis / hips + waist core (joint 1)
    p_joint.add_box(0.0, 0.78, 0.0, 0.42, 0.22, 0.28, 1)
    p_trim.add_box(0.0, 0.85, 0.0, 0.46, 0.08, 0.30, 1)

    # Torso + lower waist overlap + backpack (joint 2)
    p_joint.add_box(0.0, 0.90, 0.0, 0.36, 0.16, 0.24, 2)       # waist connector (zero gap!)
    p_armor.add_box(0.0, 1.13, 0.0, 0.50, 0.48, 0.31, 2)
    p_trim.add_box(0.0, 1.18, 0.165, 0.34, 0.24, 0.05, 2)      # chest plate
    p_trim.add_box(0.0, 1.15, -0.20, 0.34, 0.34, 0.16, 2)      # jetpack/backpack
    p_visor.add_box(0.0, 1.18, -0.29, 0.14, 0.12, 0.03, 2)     # backpack core glow

    # Head + visor + antenna (joint 3)
    p_trim.add_box(0.0, 1.56, 0.0, 0.38, 0.34, 0.36, 3)        # helmet
    p_armor.add_box(0.0, 1.74, -0.02, 0.10, 0.08, 0.32, 3)     # helmet crest
    p_visor.add_box(0.0, 1.57, 0.19, 0.30, 0.13, 0.04, 3)      # glowing visor (+Z front)
    p_joint.add_box(0.0, 1.40, 0.0, 0.14, 0.08, 0.14, 3)       # neck

    # Left & right arms (joints 4, 5)
    for j_idx, sx in ((4, -0.34), (5, 0.34)):
        p_armor.add_box(sx, 1.29, 0.0, 0.18, 0.16, 0.18, j_idx)  # shoulder pad
        p_joint.add_box(sx, 1.07, 0.0, 0.12, 0.32, 0.12, j_idx)  # arm shaft
        p_trim.add_box(sx, 0.88, 0.02, 0.14, 0.14, 0.15, j_idx)  # gauntlet/hand

    # Left & right legs + boots (joints 6, 7)
    for j_idx, sx in ((6, -0.15), (7, 0.15)):
        p_joint.add_box(sx, 0.44, 0.0, 0.15, 0.50, 0.16, j_idx)  # leg column
        p_armor.add_box(sx, 0.50, 0.02, 0.17, 0.22, 0.18, j_idx) # thigh/knee guard
        p_trim.add_box(sx, 0.10, 0.05, 0.18, 0.20, 0.28, j_idx)  # boot (bottom at y = 0.0!)

    mesh = g.add_skinned_mesh("PlatformerHero", [
        (m_armor, p_armor),
        (m_trim,  p_trim),
        (m_joint, p_joint),
        (m_visor, p_visor),
    ])

    # Build parent-first node hierarchy (indices 0..7 are joints, 8 is mesh node)
    # Create nodes in parent-first order, wiring children lists afterward
    n_root   = g.node("root",   translation=[0.0, 0.0, 0.0], children=[])
    n_pelvis = g.node("pelvis", translation=[0.0, 0.72, 0.0], children=[])
    n_torso  = g.node("torso",  translation=[0.0, 0.24, 0.0], children=[])
    n_head   = g.node("head",   translation=[0.0, 0.48, 0.0])
    n_arm_l  = g.node("arm_l",  translation=[-0.34, 0.34, 0.0])
    n_arm_r  = g.node("arm_r",  translation=[0.34, 0.34, 0.0])
    n_leg_l  = g.node("leg_l",  translation=[-0.15, 0.0, 0.0])
    n_leg_r  = g.node("leg_r",  translation=[0.15, 0.0, 0.0])

    g.doc["nodes"][n_root]["children"]   = [n_pelvis]
    g.doc["nodes"][n_pelvis]["children"] = [n_torso, n_leg_l, n_leg_r]
    g.doc["nodes"][n_torso]["children"]  = [n_head, n_arm_l, n_arm_r]

    joint_nodes = [n_root, n_pelvis, n_torso, n_head, n_arm_l, n_arm_r, n_leg_l, n_leg_r]
    skin = g.add_skin(joint_nodes, world_pos, n_root)
    n_mesh = g.node("HeroMesh", mesh=mesh, skin=skin)
    g.doc["scenes"][0]["nodes"] = [n_root, n_mesh]

    # --- Clip 1: idle (60 frames, 1.0s lively breathing + alert head scan) ---
    N = 60
    pelvis_t, torso_r, head_r, arm_l_r, arm_r_r = [], [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        bob = 0.04 * math.sin(ph)
        pelvis_t.append([0.0, 0.72 + bob, 0.0])
        torso_r.append(quat_euler_yxz(rx_deg=3.5 * math.sin(ph), ry_deg=4.0 * math.sin(ph)))
        head_r.append(quat_euler_yxz(ry_deg=18.0 * math.sin(ph), rx_deg=-3.5 * math.cos(ph)))
        arm_l_r.append(quat_euler_yxz(rx_deg=8.0 * math.sin(ph), rz_deg=-10.0 - 4.0 * math.sin(ph)))
        arm_r_r.append(quat_euler_yxz(rx_deg=-8.0 * math.sin(ph), rz_deg=10.0 + 4.0 * math.sin(ph)))
    g.add_clip("idle", N, [
        (n_pelvis, "translation", pelvis_t),
        (n_torso,  "rotation", torso_r),
        (n_head,   "rotation", head_r),
        (n_arm_l,  "rotation", arm_l_r),
        (n_arm_r,  "rotation", arm_r_r),
    ])

    # --- Clip 2: run (24 frames, 0.4s energetic stride cycle) ---
    N = 24
    pelvis_t, torso_r, head_r, arm_l_r, arm_r_r, leg_l_r, leg_r_r = [], [], [], [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        s = math.sin(ph)
        bounce = 0.06 * abs(math.cos(ph))
        pelvis_t.append([0.0, 0.70 + bounce, 0.0])
        torso_r.append(quat_euler_yxz(rx_deg=14.0, ry_deg=10.0 * s))
        head_r.append(quat_euler_yxz(rx_deg=-10.0, ry_deg=-6.0 * s))
        arm_l_r.append(quat_euler_yxz(rx_deg=-52.0 * s, rz_deg=-10.0))
        arm_r_r.append(quat_euler_yxz(rx_deg=52.0 * s, rz_deg=10.0))
        leg_l_r.append(quat_euler_yxz(rx_deg=48.0 * s))
        leg_r_r.append(quat_euler_yxz(rx_deg=-48.0 * s))
    g.add_clip("run", N, [
        (n_pelvis, "translation", pelvis_t),
        (n_torso,  "rotation", torso_r),
        (n_head,   "rotation", head_r),
        (n_arm_l,  "rotation", arm_l_r),
        (n_arm_r,  "rotation", arm_r_r),
        (n_leg_l,  "rotation", leg_l_r),
        (n_leg_r,  "rotation", leg_r_r),
    ])

    # --- Clip 3: jump (24 frames, heroic air tuck with arms raised) ---
    N = 24
    pelvis_t, torso_r, arm_l_r, arm_r_r, leg_l_r, leg_r_r = [], [], [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        w = 0.5 * math.sin(ph)
        pelvis_t.append([0.0, 0.78 + 0.03 * w, 0.0])
        torso_r.append(quat_euler_yxz(rx_deg=10.0 + 4.0 * w))
        arm_l_r.append(quat_euler_yxz(rx_deg=-130.0 + 8.0 * w, rz_deg=-24.0))
        arm_r_r.append(quat_euler_yxz(rx_deg=-120.0 - 8.0 * w, rz_deg=24.0))
        leg_l_r.append(quat_euler_yxz(rx_deg=-42.0 + 6.0 * w))
        leg_r_r.append(quat_euler_yxz(rx_deg=26.0 - 6.0 * w))
    g.add_clip("jump", N, [
        (n_pelvis, "translation", pelvis_t),
        (n_torso,  "rotation", torso_r),
        (n_arm_l,  "rotation", arm_l_r),
        (n_arm_r,  "rotation", arm_r_r),
        (n_leg_l,  "rotation", leg_l_r),
        (n_leg_r,  "rotation", leg_r_r),
    ])

    # --- Clip 4: celebrate (36 frames, victory hop & wave) ---
    N = 36
    pelvis_t, torso_r, head_r, arm_l_r, arm_r_r, leg_l_r, leg_r_r = [], [], [], [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        hop = max(0.0, math.sin(ph)) * 0.24
        pelvis_t.append([0.0, 0.72 + hop, 0.0])
        torso_r.append(quat_euler_yxz(rx_deg=-6.0 * math.sin(ph), ry_deg=14.0 * math.sin(ph)))
        head_r.append(quat_euler_yxz(ry_deg=-12.0 * math.sin(ph)))
        arm_l_r.append(quat_euler_yxz(rx_deg=-150.0, rz_deg=-25.0 - 18.0 * math.sin(2.0 * ph)))
        arm_r_r.append(quat_euler_yxz(rx_deg=-150.0, rz_deg=25.0 + 18.0 * math.sin(2.0 * ph)))
        leg_l_r.append(quat_euler_yxz(rx_deg=-18.0 * max(0.0, math.sin(ph))))
        leg_r_r.append(quat_euler_yxz(rx_deg=-18.0 * max(0.0, math.sin(ph))))
    g.add_clip("celebrate", N, [
        (n_pelvis, "translation", pelvis_t),
        (n_torso,  "rotation", torso_r),
        (n_head,   "rotation", head_r),
        (n_arm_l,  "rotation", arm_l_r),
        (n_arm_r,  "rotation", arm_r_r),
        (n_leg_l,  "rotation", leg_l_r),
        (n_leg_r,  "rotation", leg_r_r),
    ])

    g.write(path)
    print(f"Wrote {path}")


def build_platformer_enemy(path):
    """Stylized 7-joint patrolling sentinel bot (feet at y=0, height ~1.35m)."""
    g = GltfBuilder()

    m_dark    = g.material("EnemyChassisObsidian", [0.12, 0.13, 0.17, 1.0], metallic=0.72, roughness=0.28)
    m_crimson = g.material("EnemyArmorCrimson",    [0.86, 0.16, 0.22, 1.0], metallic=0.38, roughness=0.34)
    m_eye     = g.material("EnemyScannerRed",      [1.00, 0.18, 0.12, 1.0], metallic=0.10, roughness=0.15,
                           emissive=[2.40, 0.22, 0.14])

    # 0: root   (0, 0, 0)
    # 1: body   (0, 0.56, 0)         parent 0
    # 2: turret (0, 0.96, 0)         parent 1
    # 3: claw_l (-0.42, 0.62, 0.14)  parent 1
    # 4: claw_r ( 0.42, 0.62, 0.14)  parent 1
    # 5: leg_l  (-0.26, 0.44, 0.0)   parent 1
    # 6: leg_r  ( 0.26, 0.44, 0.0)   parent 1
    world_pos = [
        (0.0, 0.0, 0.0),
        (0.0, 0.56, 0.0),
        (0.0, 0.96, 0.0),
        (-0.42, 0.62, 0.14),
        (0.42, 0.62, 0.14),
        (-0.26, 0.44, 0.0),
        (0.26, 0.44, 0.0),
    ]

    p_dark    = PrimitiveBuilder()
    p_crimson = PrimitiveBuilder()
    p_eye     = PrimitiveBuilder()

    # Armored body shell (joint 1)
    p_dark.add_box(0.0, 0.62, 0.0, 0.66, 0.42, 0.56, 1)
    p_crimson.add_box(0.0, 0.74, 0.0, 0.74, 0.22, 0.62, 1)
    p_crimson.add_box(0.0, 0.56, -0.32, 0.40, 0.22, 0.12, 1) # rear thruster pack

    # Scanning turret head + glowing eye (joint 2)
    p_dark.add_box(0.0, 1.06, 0.0, 0.44, 0.28, 0.42, 2)
    p_crimson.add_box(0.0, 1.24, 0.0, 0.34, 0.10, 0.34, 2)
    p_eye.add_box(0.0, 1.08, 0.22, 0.32, 0.10, 0.05, 2)       # red visor eye (+Z front)

    # Pincer claws (joints 3, 4)
    for j_idx, sx in ((3, -0.42), (4, 0.42)):
        p_dark.add_box(sx, 0.62, 0.24, 0.14, 0.16, 0.34, j_idx)
        p_crimson.add_box(sx, 0.62, 0.48, 0.20, 0.18, 0.24, j_idx)

    # Heavy walker legs (joints 5, 6)
    for j_idx, sx in ((5, -0.26), (6, 0.26)):
        p_dark.add_box(sx, 0.26, 0.0, 0.18, 0.36, 0.22, j_idx)
        p_crimson.add_box(sx, 0.08, 0.04, 0.24, 0.16, 0.34, j_idx) # foot bottom at y = 0.0

    mesh = g.add_skinned_mesh("PlatformerEnemy", [
        (m_dark,    p_dark),
        (m_crimson, p_crimson),
        (m_eye,     p_eye),
    ])

    n_root   = g.node("root",   translation=[0.0, 0.0, 0.0], children=[])
    n_body   = g.node("body",   translation=[0.0, 0.56, 0.0], children=[])
    n_turret = g.node("turret", translation=[0.0, 0.40, 0.0])
    n_claw_l = g.node("claw_l", translation=[-0.42, 0.06, 0.14])
    n_claw_r = g.node("claw_r", translation=[0.42, 0.06, 0.14])
    n_leg_l  = g.node("leg_l",  translation=[-0.26, -0.12, 0.0])
    n_leg_r  = g.node("leg_r",  translation=[0.26, -0.12, 0.0])

    g.doc["nodes"][n_root]["children"] = [n_body]
    g.doc["nodes"][n_body]["children"] = [n_turret, n_claw_l, n_claw_r, n_leg_l, n_leg_r]

    joint_nodes = [n_root, n_body, n_turret, n_claw_l, n_claw_r, n_leg_l, n_leg_r]
    skin = g.add_skin(joint_nodes, world_pos, n_root)
    n_mesh = g.node("EnemyMesh", mesh=mesh, skin=skin)
    g.doc["scenes"][0]["nodes"] = [n_root, n_mesh]

    # --- Clip 1: patrol (30 frames, steady waddle + turret sweep) ---
    N = 30
    body_t, body_r, turret_r, claw_l_r, claw_r_r, leg_l_r, leg_r_r = [], [], [], [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        s = math.sin(ph)
        body_t.append([0.0, 0.56 + 0.04 * abs(s), 0.0])
        body_r.append(quat_euler_yxz(rz_deg=5.0 * s))
        turret_r.append(quat_euler_yxz(ry_deg=32.0 * s))
        claw_l_r.append(quat_euler_yxz(rx_deg=12.0 * s))
        claw_r_r.append(quat_euler_yxz(rx_deg=-12.0 * s))
        leg_l_r.append(quat_euler_yxz(rx_deg=30.0 * s))
        leg_r_r.append(quat_euler_yxz(rx_deg=-30.0 * s))
    g.add_clip("patrol", N, [
        (n_body,   "translation", body_t),
        (n_body,   "rotation", body_r),
        (n_turret, "rotation", turret_r),
        (n_claw_l, "rotation", claw_l_r),
        (n_claw_r, "rotation", claw_r_r),
        (n_leg_l,  "rotation", leg_l_r),
        (n_leg_r,  "rotation", leg_r_r),
    ])

    # --- Clip 2: chase (18 frames, aggressive rapid dash + snapping claws) ---
    N = 18
    body_t, body_r, turret_r, claw_l_r, claw_r_r, leg_l_r, leg_r_r = [], [], [], [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        s = math.sin(ph)
        body_t.append([0.0, 0.54 + 0.07 * abs(math.cos(ph)), 0.0])
        body_r.append(quat_euler_yxz(rx_deg=16.0, rz_deg=8.0 * s))
        turret_r.append(quat_euler_yxz(rx_deg=-10.0))
        claw_l_r.append(quat_euler_yxz(rx_deg=-32.0 + 25.0 * s, ry_deg=14.0 * s))
        claw_r_r.append(quat_euler_yxz(rx_deg=-32.0 - 25.0 * s, ry_deg=-14.0 * s))
        leg_l_r.append(quat_euler_yxz(rx_deg=52.0 * s))
        leg_r_r.append(quat_euler_yxz(rx_deg=-52.0 * s))
    g.add_clip("chase", N, [
        (n_body,   "translation", body_t),
        (n_body,   "rotation", body_r),
        (n_turret, "rotation", turret_r),
        (n_claw_l, "rotation", claw_l_r),
        (n_claw_r, "rotation", claw_r_r),
        (n_leg_l,  "rotation", leg_l_r),
        (n_leg_r,  "rotation", leg_r_r),
    ])

    # --- Clip 3: alert (24 frames, startled jump + raised pincers) ---
    N = 24
    body_t, body_r, claw_l_r, claw_r_r = [], [], [], []
    for k in range(N):
        ph = 2.0 * math.pi * k / N
        hop = max(0.0, math.sin(ph)) * 0.22
        body_t.append([0.0, 0.56 + hop, 0.0])
        body_r.append(quat_euler_yxz(rx_deg=-12.0 * math.sin(ph)))
        claw_l_r.append(quat_euler_yxz(rx_deg=-70.0 * max(0.0, math.sin(ph)), rz_deg=-25.0))
        claw_r_r.append(quat_euler_yxz(rx_deg=-70.0 * max(0.0, math.sin(ph)), rz_deg=25.0))
    g.add_clip("alert", N, [
        (n_body,   "translation", body_t),
        (n_body,   "rotation", body_r),
        (n_claw_l, "rotation", claw_l_r),
        (n_claw_r, "rotation", claw_r_r),
    ])

    g.write(path)
    print(f"Wrote {path}")


if __name__ == "__main__":
    build_platformer_hero(os.path.join(OUT_DIR, "platformer_hero.gltf"))
    build_platformer_enemy(os.path.join(OUT_DIR, "platformer_enemy.gltf"))
