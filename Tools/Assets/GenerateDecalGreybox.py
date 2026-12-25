# Copyright (c) 2026 DIVIDE-Studio
"""Writes the greybox decal content and the TestDecals decal nodes.

Textures and definitions go to Assets/Decals/. The decal nodes, two receiver spheres and the "Decals" group go to
Projects/Rendering Experiments/Scenes/TestDecals/. Rerunning replaces what an earlier run wrote and nothing else.
Everything is greybox: flat colours and simple shapes for validation, not final art. See
Docs/Decisions/0007-clustered-decals.md.

Usage: python Tools/Assets/GenerateDecalGreybox.py
Uses the Python standard library alone.
"""
import math
import random
import re
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DECALS = ROOT / "Assets" / "Decals"
TEXTURES = DECALS / "textures"
SCENE = ROOT / "Projects" / "Rendering Experiments" / "Scenes" / "TestDecals"
NODES = SCENE / "nodes"

COPYRIGHT_XML = "<!-- Copyright (c) 2026 DIVIDE-Studio -->"
# Match Config::Decals::COLOUR_ARRAY_SIZE, NORMAL_ARRAY_SIZE and SURFACE_ARRAY_SIZE, so layers load without a resize
COLOUR_SIZE = 1024
NORMAL_SIZE = 1024
SURFACE_SIZE = 512
DECAL_GROUP = "Decals"
GENERATED_SPHERES = ("Receiver_Curved", "Receiver_Masked")
MOVING_BOX = "Box_3"
MOVING_BOX_DECAL = "TopDecal"


# --------------------------------------------------------------------------------------------------------------------
# PNG output
# --------------------------------------------------------------------------------------------------------------------

def write_png(path, size, pixels):
    """pixels: bytearray of size * size RGBA texels, top row first."""
    stride = size * 4
    raw = bytearray()
    for row in range(size):
        raw.append(0)
        raw += pixels[row * stride:(row + 1) * stride]

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    path.write_bytes(png)


def to_byte(value):
    return max(0, min(255, int(round(value * 255.0))))


def linear_to_srgb(value):
    value = max(0.0, min(1.0, value))
    return value * 12.92 if value <= 0.0031308 else 1.055 * value ** (1.0 / 2.4) - 0.055


def smoothstep(edge0, edge1, x):
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def normals_from_height(size, height, strength):
    """Tangent-space normals (x right, y up in the image) from a height field, top row first."""
    normals = [(0.0, 0.0)] * (size * size)
    for row in range(size):
        up = max(row - 1, 0)
        down = min(row + 1, size - 1)
        for column in range(size):
            left = max(column - 1, 0)
            right = min(column + 1, size - 1)
            dx = (height[row * size + right] - height[row * size + left]) * strength
            # Rows run downwards and V upwards, so the image's up neighbour is the previous row
            dy = (height[up * size + column] - height[down * size + column]) * strength
            length = math.sqrt(dx * dx + dy * dy + 1.0)
            normals[row * size + column] = (-dx / length, -dy / length)
    return normals


# --------------------------------------------------------------------------------------------------------------------
# Sheets. A shape function maps cell coordinates (u right, v up, both 0..1) to a sample dictionary.
# --------------------------------------------------------------------------------------------------------------------

def render_sheet(size, columns, rows, cell_shapes):
    """Samples every texel once. cell_shapes[index] is the shape of the cell numbered left to right from the top row."""
    samples = [None] * (size * size)
    cell_width = size // columns
    cell_height = size // rows
    for row in range(size):
        cell_row = min(row // cell_height, rows - 1)
        v = 1.0 - ((row - cell_row * cell_height) + 0.5) / cell_height
        for column in range(size):
            cell_column = min(column // cell_width, columns - 1)
            u = ((column - cell_column * cell_width) + 0.5) / cell_width
            samples[row * size + column] = cell_shapes[cell_row * columns + cell_column](u, v)
    return samples


def bake_layers(name, size, samples, normal_strength, surface_samples=None, surface_size=None, carved=False):
    colour = bytearray(size * size * 4)
    normal = bytearray(size * size * 4)
    height = [sample["height"] for sample in samples]
    normals = normals_from_height(size, height, normal_strength)
    for index, sample in enumerate(samples):
        r, g, b = sample["albedo"]
        colour[index * 4:index * 4 + 4] = bytes((to_byte(linear_to_srgb(r)), to_byte(linear_to_srgb(g)), to_byte(linear_to_srgb(b)), to_byte(sample["alpha"])))
        nx, ny = normals[index]
        # Carved relief starts at the undamaged surface. Raised lips contribute normals only.
        alpha = min(1.0, 1.0 + sample["height"]) if carved else sample["height"] * 0.5 + 0.5
        normal[index * 4:index * 4 + 4] = bytes((to_byte(nx * 0.5 + 0.5), to_byte(ny * 0.5 + 0.5), to_byte(sample["roughness"]), to_byte(alpha)))
    write_png(TEXTURES / f"{name}_colour.png", size, colour)
    write_png(TEXTURES / f"{name}_normal.png", size, normal)
    if surface_samples is not None:
        surface = bytearray(surface_size * surface_size * 4)
        for index, sample in enumerate(surface_samples):
            surface[index * 4:index * 4 + 4] = bytes((to_byte(sample["occlusion"]), to_byte(sample["metalness"]), 0, 255))
        write_png(TEXTURES / f"{name}_surface.png", surface_size, surface)


def bullet_hole_shape(seed):
    rng = random.Random(seed)
    centre_u = 0.5 + rng.uniform(-0.04, 0.04)
    centre_v = 0.5 + rng.uniform(-0.04, 0.04)
    hole = rng.uniform(0.07, 0.1)
    rim = hole * 2.0
    soot = hole * rng.uniform(3.6, 4.4)
    # Shapes stay inside their cell, so no sheet cell shows a neighbour's edge
    cracks = [(rng.uniform(0.0, math.tau), min(rng.uniform(0.6, 1.1) * soot, 0.44)) for _ in range(rng.randint(3, 6))]

    def shape(u, v):
        du = u - centre_u
        dv = v - centre_v
        distance = math.sqrt(du * du + dv * dv)
        angle = math.atan2(dv, du)
        sample = {"albedo": (0.05, 0.05, 0.05), "alpha": 0.0, "height": 0.0, "roughness": 0.6, "occlusion": 1.0, "metalness": 0.0}
        if distance < hole:
            depth = 1.0 - (distance / hole) ** 2
            sample.update(albedo=(0.01, 0.01, 0.01), alpha=1.0, height=-0.6 - 0.4 * depth, roughness=0.9, occlusion=0.25 + 0.3 * (1.0 - depth))
            return sample
        if distance < rim:
            lip = math.sin(math.pi * (distance - hole) / (rim - hole))
            sample.update(albedo=(0.12, 0.11, 0.1), alpha=1.0, height=0.35 * lip, roughness=0.75, occlusion=0.75 + 0.2 * lip)
            return sample
        alpha = 0.0
        if distance < soot:
            alpha = 0.85 * (1.0 - (distance - rim) / (soot - rim)) ** 2
        for crack_angle, crack_length in cracks:
            offset = math.atan2(math.sin(angle - crack_angle), math.cos(angle - crack_angle))
            width = 0.012 * (1.0 - distance / crack_length) if distance < crack_length else 0.0
            if width > 0.0 and abs(offset) * distance < width:
                alpha = max(alpha, 0.9)
                sample["height"] = -0.25
        sample.update(albedo=(0.03, 0.03, 0.03), alpha=alpha, roughness=0.85, occlusion=1.0 - 0.3 * alpha)
        return sample

    return shape


def blood_shape(seed):
    rng = random.Random(seed)
    radius = rng.uniform(0.2, 0.26)
    lobes = [(rng.randint(2, 7), rng.uniform(0.0, math.tau), rng.uniform(0.04, 0.12)) for _ in range(4)]
    droplets = []
    for _ in range(rng.randint(12, 24)):
        angle = rng.uniform(0.0, math.tau)
        distance = rng.uniform(radius * 1.05, 0.46)
        droplets.append((0.5 + math.cos(angle) * distance, 0.5 + math.sin(angle) * distance, rng.uniform(0.008, 0.03) * (0.5 - distance + 0.2) / 0.5))

    def shape(u, v):
        du = u - 0.5
        dv = v - 0.5
        distance = math.sqrt(du * du + dv * dv)
        angle = math.atan2(dv, du)
        edge = radius * (1.0 + sum(amplitude * math.sin(count * angle + phase) for count, phase, amplitude in lobes))
        coverage = 1.0 - smoothstep(edge - 0.01, edge + 0.004, distance)
        bulge = coverage * smoothstep(0.0, 0.05, edge - distance)
        for x, y, size in droplets:
            droplet = math.sqrt((u - x) ** 2 + (v - y) ** 2)
            if droplet < size + 0.004:
                cover = 1.0 - smoothstep(size - 0.004, size + 0.004, droplet)
                coverage = max(coverage, cover)
                bulge = max(bulge, cover * (1.0 - (droplet / size) ** 2 if droplet < size else 0.0))
        darkness = 0.6 + 0.4 * smoothstep(0.0, edge, distance)
        return {"albedo": (0.18 * darkness, 0.004, 0.006), "alpha": 0.97 * coverage, "height": 0.2 * bulge, "roughness": 0.12,
                "occlusion": 1.0, "metalness": 0.0}

    return shape


def checker_shape(u, v):
    """8 x 8 squares of glossy metal and rough dark paint, under an orange F that shows mirroring and rotation."""
    in_f = (0.35 <= u <= 0.43 and 0.25 <= v <= 0.75) or (0.35 <= u <= 0.65 and 0.67 <= v <= 0.75) or (0.35 <= u <= 0.58 and 0.47 <= v <= 0.55)
    if in_f:
        return {"albedo": (1.0, 0.3, 0.02), "alpha": 1.0, "height": 0.0, "roughness": 0.5, "occlusion": 1.0, "metalness": 0.0}
    if u < 0.01 or u > 0.99 or v < 0.01 or v > 0.99:
        return {"albedo": (0.9, 0.9, 0.9), "alpha": 1.0, "height": 0.0, "roughness": 0.6, "occlusion": 1.0, "metalness": 0.0}
    metal = (int(u * 8.0) + int(v * 8.0)) % 2 == 0
    if metal:
        return {"albedo": (0.85, 0.85, 0.88), "alpha": 1.0, "height": 0.0, "roughness": 0.12, "occlusion": 1.0, "metalness": 1.0}
    return {"albedo": (0.05, 0.05, 0.05), "alpha": 1.0, "height": 0.0, "roughness": 0.9, "occlusion": 1.0, "metalness": 0.0}


def square_shape(u, v):
    border = u < 0.05 or u > 0.95 or v < 0.05 or v > 0.95
    return {"albedo": (0.08, 0.08, 0.08) if border else (0.9, 0.9, 0.9), "alpha": 1.0}


def paving_shape(u, v):
    # Running bond with bevelled stone edges and recessed mortar.
    row = int(v * 8)
    column = u * 6 + 0.5 * (row % 2)
    x = abs(column % 1 - 0.5)
    y = abs(v * 8 % 1 - 0.5)
    edge = min(0.48 - x, (0.47 - y) * 0.5, (0.87 - x - y) * 0.5)
    stone = smoothstep(0.0, 0.035, edge)
    shade = 0.27 + 0.08 * math.sin(row * 17 + int(column) * 31)
    tone = 0.035 + shade * stone
    return {"albedo": (tone, tone * 0.78, tone * 0.58), "alpha": 1.0,
            "height": stone * 1.8 - 0.8, "roughness": 0.85}


def write_paving():
    bake_layers("greybox_paving", COLOUR_SIZE, render_sheet(COLOUR_SIZE, 1, 1, [paving_shape]), 1.5)


def write_textures():
    TEXTURES.mkdir(parents=True, exist_ok=True)

    write_paving()
    holes = [bullet_hole_shape(1000 + index) for index in range(16)]
    bake_layers("greybox_bullet_holes", COLOUR_SIZE, render_sheet(COLOUR_SIZE, 4, 4, holes), 24.0,
                render_sheet(SURFACE_SIZE, 4, 4, holes), SURFACE_SIZE, carved=True)

    blood = [blood_shape(2000 + index) for index in range(4)]
    bake_layers("greybox_blood", COLOUR_SIZE, render_sheet(COLOUR_SIZE, 2, 2, blood), 12.0)

    bake_layers("greybox_checker", COLOUR_SIZE, render_sheet(COLOUR_SIZE, 1, 1, [checker_shape]), 1.0,
                render_sheet(SURFACE_SIZE, 1, 1, [checker_shape]), SURFACE_SIZE)

    square = bytearray(COLOUR_SIZE * COLOUR_SIZE * 4)
    for index, sample in enumerate(render_sheet(COLOUR_SIZE, 1, 1, [square_shape])):
        r, g, b = sample["albedo"]
        square[index * 4:index * 4 + 4] = bytes((to_byte(linear_to_srgb(r)), to_byte(linear_to_srgb(g)), to_byte(linear_to_srgb(b)), 255))
    write_png(TEXTURES / "greybox_square_colour.png", COLOUR_SIZE, square)

    # Full occlusion and no metalness, so blood and the priority squares read as paint over metal receivers too
    dielectric = bytearray(bytes((255, 0, 0, 255)) * (SURFACE_SIZE * SURFACE_SIZE))
    write_png(TEXTURES / "greybox_dielectric_surface.png", SURFACE_SIZE, dielectric)


# --------------------------------------------------------------------------------------------------------------------
# Definitions
# --------------------------------------------------------------------------------------------------------------------

def definition_xml(colour, normal, surface, columns, rows, sort_priority, occlusion=1.0, scale=0, cutoff=0, shadow=False):
    shadow_attr = 'selfShadow="true" ' if shadow else ''
    return f"""<?xml version="1.0" encoding="utf-8"?>
{COPYRIGHT_XML}
<!-- Greybox decal for validation scenes; generated by Tools/Assets/GenerateDecalGreybox.py -->
<version>1</version>
<textures colour="{colour}" normal="{normal}" surface="{surface}"/>
<sheet columns="{columns}" rows="{rows}"/>
<channels>
    <albedo strength="1" blend="ALPHA"/>
    <normal strength="1" blend="ALPHA"/>
    <roughness strength="1" blend="ALPHA"/>
    <metalness strength="1" blend="ALPHA"/>
    <occlusion strength="{occlusion:g}" blend="ALPHA"/>
    <emissive strength="0" blend="ALPHA"/>
</channels>
<angleFade start="60" end="80"/>
<distanceFade start="0" end="0"/>
<parallax {shadow_attr}scale="{scale}" distance="{cutoff}" minSteps="8" maxSteps="32"/>
<sortPriority>{sort_priority}</sortPriority>
<projectsOnto>1</projectsOnto>
"""


def write_definitions():
    DECALS.mkdir(parents=True, exist_ok=True)
    definitions = {
        "greybox_paving": definition_xml("greybox_paving_colour.png", "greybox_paving_normal.png", "", 1, 1, 0, scale=0.025, shadow=True),
        "greybox_relief_impact": definition_xml("greybox_bullet_holes_colour.png", "greybox_bullet_holes_normal.png", "greybox_bullet_holes_surface.png", 4, 4, 1, scale=0.065, shadow=True),
        # Holes sort above blood, so a hole on a splat stays visible when a cluster overflows
        "greybox_bullet_holes": definition_xml("greybox_bullet_holes_colour.png", "greybox_bullet_holes_normal.png", "greybox_bullet_holes_surface.png", 4, 4, 1),
        "greybox_bullet_relief": definition_xml("greybox_bullet_holes_colour.png", "greybox_bullet_holes_normal.png",
                                                "greybox_bullet_holes_surface.png", 4, 4, 1, scale=0.065, cutoff=20),
        "greybox_blood": definition_xml("greybox_blood_colour.png", "greybox_blood_normal.png", "greybox_dielectric_surface.png", 2, 2, 0, occlusion=0.0),
        "greybox_checker": definition_xml("greybox_checker_colour.png", "greybox_checker_normal.png", "greybox_checker_surface.png", 1, 1, 0),
        # One texture, three priorities: the scene tints each and overlaps them against their registration order
        "greybox_priority_low": definition_xml("greybox_square_colour.png", "", "greybox_dielectric_surface.png", 1, 1, 2, occlusion=0.0),
        "greybox_priority_mid": definition_xml("greybox_square_colour.png", "", "greybox_dielectric_surface.png", 1, 1, 3, occlusion=0.0),
        "greybox_priority_high": definition_xml("greybox_square_colour.png", "", "greybox_dielectric_surface.png", 1, 1, 4, occlusion=0.0),
    }
    for name, text in definitions.items():
        (DECALS / f"{name}.xml").write_text(text, encoding="utf-8", newline="\n")


# --------------------------------------------------------------------------------------------------------------------
# TestDecals scene nodes
# --------------------------------------------------------------------------------------------------------------------

class Decal:
    def __init__(self, name, definition, position, pitch, yaw, size, variant=0, tint=(1.0, 1.0, 1.0), static=True):
        self.name = name
        self.definition = definition
        self.position = position
        self.pitch = pitch
        self.yaw = yaw
        self.size = size
        self.variant = variant
        self.tint = tint
        self.static = static


def number(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return "0" if text in ("-0", "") else text


GENERATED_MARKER = "<!-- Generated by Tools/Assets/GenerateDecalGreybox.py -->"


def is_generator_owned(path):
    """Missing files are free to claim; existing files need this generator's stamp."""
    if not path.exists():
        return True
    return GENERATED_MARKER in path.read_text(encoding="utf-8")


def write_generated_node(path, text):
    """Overwrite only missing or previously generated node files. False when skipped."""
    if not is_generator_owned(path):
        print(f"Keeping author-owned {path.name}")
        return False
    path.write_text(text, encoding="utf-8", newline="\n")
    return True


def extract_decal_group_children(body):
    """Top-level Decals children as (name, original entry text), including nested XML."""
    tag_re = re.compile(r'<node\b([^>]*)>|</node\s*>')
    name_re = re.compile(r'\bname\s*=\s*(?:"([^"]+)"|\'([^\']+)\')')
    entries = []
    depth = 0
    entry_start = 0
    entry_name = None

    for match in tag_re.finditer(body):
        token = match.group(0)
        if token.startswith("</"):
            if depth > 0:
                depth -= 1
                if depth == 0 and entry_name is not None:
                    entries.append((entry_name, body[entry_start:match.end()]))
                    entry_name = None
            continue

        attrs = match.group(1)
        self_closing = attrs.rstrip().endswith("/")
        if depth == 0:
            line_start = body.rfind("\n", 0, match.start())
            entry_start = line_start if line_start >= 0 else match.start()
            name_match = name_re.search(attrs)
            entry_name = (name_match.group(1) or name_match.group(2)) if name_match else None
            if self_closing:
                if entry_name is not None:
                    entries.append((entry_name, body[entry_start:match.end()]))
                    entry_name = None
            else:
                depth = 1
        elif not self_closing:
            depth += 1

    return entries


def find_decal_group(assets):
    """Locate the top-level Decals group under ROOT with balanced <node> nesting."""
    tag_re = re.compile(r'<node\b([^>]*)>|</node\s*>')
    name_re = re.compile(r'\bname\s*=\s*(?:"([^"]+)"|\'([^\']+)\')')
    depth = 0
    group_start = None
    open_tag = None
    body_start = None

    for match in tag_re.finditer(assets):
        token = match.group(0)
        if token.startswith("</"):
            if depth > 0:
                depth -= 1
                if group_start is not None and depth == 1:
                    close_start = assets.rfind("\n", body_start, match.start())
                    if close_start < body_start:
                        close_start = match.start()
                    return (
                        group_start,
                        match.end(),
                        open_tag,
                        assets[body_start:close_start],
                        assets[close_start:match.end()],
                    )
            continue

        attrs = match.group(1)
        self_closing = attrs.rstrip().endswith("/")
        if group_start is None and depth == 1:
            name_match = name_re.search(attrs)
            name = (name_match.group(1) or name_match.group(2)) if name_match else None
            if name == DECAL_GROUP:
                if self_closing:
                    open_no_slash = f"<node{attrs.rstrip()[:-1].rstrip()}>"
                    return match.start(), match.end(), open_no_slash, "", "\n        </node>"
                group_start = match.start()
                open_tag = token
                body_start = match.end()
                depth += 1
                continue

        if not self_closing:
            depth += 1

    return None


def rewrite_decal_group(assets, preserved_names, generated_names):
    """Rewrite only the Decals group. Keep author-owned child XML verbatim; refresh generated leaves."""
    preserved = set(preserved_names)
    generated = [name for name in generated_names if name not in preserved]

    def build_body(old_body):
        kept = []
        seen = set()
        for name, entry in extract_decal_group_children(old_body):
            if name in preserved and name not in seen:
                kept.append(entry)
                seen.add(name)
        for name in preserved_names:
            if name not in seen:
                kept.append(f'\n            <node name="{name}" type="TRANSFORM"/>')
                seen.add(name)
        for name in generated:
            kept.append(f'\n            <node name="{name}" type="TRANSFORM"/>')
        return "".join(kept)

    found = find_decal_group(assets)
    if found is not None:
        start, end, open_tag, old_body, close_tag = found
        filled = open_tag + build_body(old_body) + close_tag
        return assets[:start] + filled + assets[end:]

    body = build_body("")
    filled = f'<node name="{DECAL_GROUP}" type="TRANSFORM">' + body + "\n        </node>"
    group = f"\n        {filled}"
    root_end = "\n    </node>\n</entities>"
    assert root_end in assets, "TestDecals assets.xml has an unexpected layout"
    return assets.replace(root_end, group + root_end, 1)


def decal_node_xml(decal):
    x, y, z = decal.position
    sx, sy, sz = decal.size
    r, g, b = decal.tint
    return f"""<?xml version="1.0" encoding="utf-8"?>
{COPYRIGHT_XML}
{GENERATED_MARKER}
<static>{"true" if decal.static else "false"}</static>
<TRANSFORM>
    <Transform>
        <position x="{number(x)}" y="{number(y)}" z="{number(z)}"/>
        <orientation x="{number(decal.pitch)}" y="{number(decal.yaw)}" z="0"/>
        <scale x="1" y="1" z="1"/>
    </Transform>
</TRANSFORM>
<NETWORKING/>
<DECAL>
    <Definition>{decal.definition}</Definition>
    <Size x="{number(sx)}" y="{number(sy)}" z="{number(sz)}"/>
    <Tint r="{number(r)}" g="{number(g)}" b="{number(b)}"/>
    <Opacity>1</Opacity>
    <Variant>{decal.variant}</Variant>
</DECAL>
"""


def read_wall(box):
    """Position, yaw and full size of a wall box from its node file.
    The size lives in the box's halfExtent at scale 1: scene XML loads scale as uniform, so a scaled box is a cube."""
    text = (NODES / f"Boxes_{box}.xml").read_text(encoding="utf-8")

    def vector(tag):
        match = re.search(rf'<{tag} x="([^"]*)" y="([^"]*)" z="([^"]*)"/>', text)
        assert match, f"{box} has no <{tag}>"
        return tuple(float(value) for value in match.groups())

    assert vector("scale") == (1.0, 1.0, 1.0), f"{box} must set its size through halfExtent at scale 1"
    pitch, yaw, roll = vector("orientation")
    assert pitch == 0.0 and roll == 0.0, f"{box} must stand upright"
    return vector("position"), yaw, tuple(2.0 * value for value in vector("halfExtent"))


def wall_decals(prefix, box):
    """5 x 2 grid on the wall face the default camera sees, plus one decal across the left edge onto the side face.
    The decal's +Z is the face's outward normal, so its yaw is the wall's plus 180 degrees."""
    centre, yaw, size = read_wall(box)
    radians = math.radians(yaw)
    normal = (-math.sin(radians), 0.0, -math.cos(radians))
    along = (math.cos(radians), 0.0, -math.sin(radians))
    width, height, depth = size
    face = tuple(centre[i] + normal[i] * depth * 0.5 for i in range(3))
    decals = []
    for row in range(2):
        for column in range(5):
            x = (column + 0.5) * width / 5.0 - width * 0.5
            y = (row + 0.5) * height / 2.0 - height * 0.5
            position = tuple(face[i] + along[i] * x for i in range(3))
            position = (position[0], position[1] + y, position[2])
            index = row * 5 + column
            if index % 2 == 0:
                definition = "greybox_bullet_relief" if prefix == "Wall1" else "greybox_bullet_holes"
                size = (1.6, 1.2, 0.6) if prefix == "Wall1" and index == 2 else (1.2, 1.2, 0.6)
                decals.append(Decal(f"{prefix}_{index:02d}", definition, position, 0.0, yaw + 180.0, size, variant=index))
            else:
                decals.append(Decal(f"{prefix}_{index:02d}", "greybox_blood", position, 0.0, yaw + 180.0, (1.6, 1.6, 0.6), variant=index))
    # Across the edge with a deep box: the side face is side-on to the decal, so it must fade out rather than stretch
    edge = tuple(face[i] - along[i] * width * 0.5 for i in range(3))
    decals.append(Decal(f"{prefix}_Edge", "greybox_checker", edge, 0.0, yaw + 180.0, (1.6, 1.6, 1.6)))
    return decals


def scene_decals():
    decals = []
    decals += wall_decals("Wall1", "Box_1")
    decals += wall_decals("Wall2", "Box_2")

    # Floor decals look up (pitch -90); yaw 180 turns their top away from the default camera so they read upright
    definitions = ("greybox_checker", "greybox_blood", "greybox_bullet_holes")
    for row in range(4):
        for column in range(6):
            position = (38.0 + (column - 2.5) * 1.5, 0.0, 26.0 + (row - 1.5) * 1.5)
            index = row * 6 + column
            decals.append(Decal(f"Floor_{index:02d}", definitions[(row + column) % 3], position, -90.0, 180.0, (1.2, 1.2, 0.6), variant=index))

    # More than Config::Decals::MAX_DECALS_PER_CLUSTER on one spot, so the heat map shows the overflow colour there.
    # Each turns a little further, so the blend order of the stack shows in its outline.
    for index in range(40):
        definition = "greybox_blood" if index % 2 == 0 else "greybox_bullet_holes"
        decals.append(Decal(f"Stack_{index:02d}", definition, (31.0, 0.0, 24.0), -90.0, 180.0 + index * 9.0, (2.0, 2.0, 0.6), variant=index))

    # Registration follows the path, so A registers first and C last; priority must still put A on top and C below
    decals.append(Decal("Priority_A_High", "greybox_priority_high", (44.1, 0.0, 25.4), -90.0, 180.0, (1.2, 1.2, 0.6), tint=(1.0, 0.15, 0.15)))
    decals.append(Decal("Priority_B_Mid", "greybox_priority_mid", (44.5, 0.0, 25.0), -90.0, 180.0, (1.2, 1.2, 0.6), tint=(0.15, 1.0, 0.15)))
    decals.append(Decal("Priority_C_Low", "greybox_priority_low", (44.9, 0.0, 24.6), -90.0, 180.0, (1.2, 1.2, 0.6), tint=(0.2, 0.35, 1.0)))

    # Wraps the front of an unmasked sphere and fades where the surface turns side-on
    decals.append(Decal("Receiver_Curved_Checker", "greybox_checker", (33.5, 1.0, 30.5), 0.0, 180.0, (2.2, 2.2, 2.2)))
    # Projects down over a masked sphere: the floor around it takes the decal, the sphere stays clean
    decals.append(Decal("Receiver_Masked_Checker", "greybox_checker", (42.5, 1.0, 30.5), -90.0, 180.0, (3.0, 3.0, 2.4)))

    # Outside the default view, on the camera-facing side of Sphere_1
    decals.append(Decal("Offscreen_Sphere", "greybox_blood", (-44.0, 3.0, -38.0), 0.0, 0.0, (2.0, 2.0, 0.6)))
    return decals


def receiver_sphere_xml(template, position, masked):
    text = re.sub(r'<position x="[^"]*" y="[^"]*" z="[^"]*"/>', f'<position x="{number(position[0])}" y="{number(position[1])}" z="{number(position[2])}"/>', template, count=1)
    text = re.sub(r'<scale x="[^"]*" y="[^"]*" z="[^"]*"/>', '<scale x="1" y="1" z="1"/>', text, count=1)
    if masked:
        text = text.replace("        <isRefractive>false</isRefractive>\n", "        <isRefractive>false</isRefractive>\n        <decalLayerMask>0</decalLayerMask>\n", 1)
        assert "<decalLayerMask>0</decalLayerMask>" in text, "Sphere template lost its <isRefractive> element"
    return text


def write_scene(decals):
    preserved_names = []
    for path in sorted(NODES.glob(f"{DECAL_GROUP}_*.xml")):
        text = path.read_text(encoding="utf-8")
        if GENERATED_MARKER in text:
            path.unlink()
        else:
            preserved_names.append(path.stem[len(DECAL_GROUP) + 1 :])

    (NODES / f"ROOT_{DECAL_GROUP}.xml").write_text(f"""<?xml version="1.0" encoding="utf-8"?>
{COPYRIGHT_XML}
<static>true</static>
<TRANSFORM>
    <Transform>
        <position x="0" y="0" z="0"/>
        <orientation x="0" y="0" z="0"/>
        <scale x="1" y="1" z="1"/>
    </Transform>
</TRANSFORM>
<NETWORKING/>
""", encoding="utf-8", newline="\n")

    written_names = []
    for decal in decals:
        if write_generated_node(NODES / f"{DECAL_GROUP}_{decal.name}.xml", decal_node_xml(decal)):
            written_names.append(decal.name)

    # Follows the moving box as its child: half a unit up is the top face, and the box's scale of 1.5 applies to the size
    top = Decal(MOVING_BOX_DECAL, "greybox_checker", (0.0, 0.5, 0.0), -90.0, 0.0, (0.8, 0.8, 0.4), static=False)
    write_generated_node(NODES / f"{MOVING_BOX}_{MOVING_BOX_DECAL}.xml", decal_node_xml(top))

    template = (NODES / "Spheres_Sphere_3.xml").read_text(encoding="utf-8")
    (NODES / "Spheres_Receiver_Curved.xml").write_text(receiver_sphere_xml(template, (33.5, 1.0, 30.5), False), encoding="utf-8", newline="\n")
    (NODES / "Spheres_Receiver_Masked.xml").write_text(receiver_sphere_xml(template, (42.5, 1.0, 30.5), True), encoding="utf-8", newline="\n")

    assets_path = SCENE / "assets.xml"
    assets = assets_path.read_text(encoding="utf-8")
    for sphere in GENERATED_SPHERES:
        assets = assets.replace(f'\n            <node name="{sphere}" type="SPHERE_3D"/>', "")
    assets = re.sub(rf'<node name="{MOVING_BOX}" type="BOX_3D">\s*<node name="{MOVING_BOX_DECAL}" type="TRANSFORM"/>\s*</node>',
                    f'<node name="{MOVING_BOX}" type="BOX_3D"/>', assets)

    assets = assets.replace(f'<node name="{MOVING_BOX}" type="BOX_3D"/>',
                            f'<node name="{MOVING_BOX}" type="BOX_3D">\n                <node name="{MOVING_BOX_DECAL}" type="TRANSFORM"/>\n            </node>', 1)
    spheres_anchor = '            <node name="Sphere_3" type="SPHERE_3D"/>'
    assert spheres_anchor in assets, "TestDecals assets.xml lost Sphere_3"
    assets = assets.replace(spheres_anchor, spheres_anchor + "".join(f'\n            <node name="{sphere}" type="SPHERE_3D"/>' for sphere in GENERATED_SPHERES), 1)

    # Rewrite only the Decals group: keep author-owned child XML as-is, refresh generated leaves.
    assets = rewrite_decal_group(assets, preserved_names, written_names)
    assets_path.write_text(assets, encoding="utf-8", newline="\n")


def main():
    write_textures()
    write_definitions()
    decals = scene_decals()
    write_scene(decals)
    print(f"Wrote {len(decals) + 1} decal nodes, 9 definitions and 12 textures")


if __name__ == "__main__":
    main()
