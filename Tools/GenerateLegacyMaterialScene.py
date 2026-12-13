# Copyright (c) 2026 DIVIDE-Studio
"""Writes the TestLegacyMaterials scene: generated OBJ and Collada content with Blinn-Phong materials,
next to metallic-roughness and specular-glossiness reference spheres, plus existing repository models as a sanity check.

Usage: python Tools/GenerateLegacyMaterialScene.py
Uses the Python standard library alone. The contract is in docs/architecture/rendering.md
(TestLegacyMaterials test scene) and docs/decisions/0013-legacy-material-conversion.md.
"""
import math
import shutil
import struct
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODELS = ROOT / "assets" / "models" / "legacymaterials"
TEXTURES = ROOT / "assets" / "textures" / "legacymaterials"
SCENES = ROOT / "Projects" / "Rendering Experiments" / "Scenes"
SCENE = SCENES / "TestLegacyMaterials"
NODES = SCENE / "nodes"
TEST_PBR_NODES = SCENES / "TestPBR" / "nodes"

COPYRIGHT_XML = "<!-- Copyright (c) 2026 DIVIDE-Studio -->"
EXPONENTS = [1, 5, 20, 60, 150, 400, 1000]
BASE_COLOUR = (0.6, 0.02, 0.02)
GOLD = (1.0, 0.71, 0.29)
GOLD_ROUGHNESS = 0.3
RADIUS = 0.42
SEGMENTS = 32
RINGS = 16
CHECKER_TEXTURE = "legacy_checker.png"
SPECULAR_TEXTURE = "legacy_specular_stripes.png"
CHECKER_EXPONENT = 60
DIM_SPECULAR = 0.25
DIM_EXPONENT = 60
SPECULAR_TEXTURE_MEAN = 0.5

# Row centre heights, top to bottom (see the scene contract).
ROW_OBJ, ROW_REFERENCE, ROW_DAE, ROW_SPEC_GLOSS, ROW_EDGE, ROW_TEXTURES = 5.9, 4.9, 3.9, 2.9, 1.9, 0.9


def column_x(column):
    return float(column - 3)


def roughness_for(exponent):
    """LegacyMaterial::BlinnPhongExponentToRoughness."""
    return (2.0 / (max(exponent, 0.0) + 2.0)) ** 0.25


def effective_exponent(intensity, exponent):
    """LegacyMaterial::EffectiveExponent for a grey specular colour."""
    return max(intensity * (max(exponent, 0.0) + 8.0) - 8.0, 0.0)


def fmt(value):
    text = f"{value:.4f}".rstrip("0").rstrip(".")
    return "0" if text in ("-0", "") else text


def sphere():
    """Unit sphere rings from the top pole down. Returns positions/normals, uvs and counter-clockwise faces."""
    points, uvs = [], []
    for ring in range(RINGS + 1):
        theta = math.pi * ring / RINGS
        for segment in range(SEGMENTS + 1):
            phi = 2.0 * math.pi * segment / SEGMENTS
            points.append((math.sin(theta) * math.cos(phi), math.cos(theta), -math.sin(theta) * math.sin(phi)))
            uvs.append((segment / SEGMENTS, 1.0 - ring / RINGS))

    def index(ring, segment):
        return ring * (SEGMENTS + 1) + segment

    faces = []
    for ring in range(RINGS):
        for segment in range(SEGMENTS):
            a, b = index(ring, segment), index(ring + 1, segment)
            c, d = index(ring + 1, segment + 1), index(ring, segment + 1)
            if ring == 0:
                faces.append((a, b, c))
            elif ring == RINGS - 1:
                faces.append((a, b, d))
            else:
                faces.append((a, b, c, d))
    return points, uvs, faces


def check_winding(points, faces):
    a, b, c = (points[i] for i in faces[len(faces) // 2][:3])
    edge0 = [b[k] - a[k] for k in range(3)]
    edge1 = [c[k] - a[k] for k in range(3)]
    normal = (edge0[1] * edge1[2] - edge0[2] * edge1[1],
              edge0[2] * edge1[0] - edge0[0] * edge1[2],
              edge0[0] * edge1[1] - edge0[1] * edge1[0])
    assert sum(normal[k] * a[k] for k in range(3)) > 0.0, "sphere faces must wind counter-clockwise seen from outside"


def write_png(path, width, height, pixel):
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            rows.extend(pixel(x, y))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def write_textures():
    TEXTURES.mkdir(parents=True, exist_ok=True)
    write_png(TEXTURES / CHECKER_TEXTURE, 256, 256,
              lambda x, y: (230, 230, 230) if ((x // 32) + (y // 32)) % 2 == 0 else (40, 60, 160))
    # Half the pixels are white, so conversion scales the specular intensity by 0.5. Were the map ever bound,
    # the highlight would show these stripes.
    write_png(TEXTURES / SPECULAR_TEXTURE, 256, 256,
              lambda x, y: (255, 255, 255) if (y // 16) % 2 == 0 else (0, 0, 0))


def obj_objects():
    """(name, centre, Kd, Ks, Ns, map_Kd, map_Ks) in mesh index order."""
    objects = []
    for column, exponent in enumerate(EXPONENTS):
        objects.append((f"Legacy_Ns{exponent}", (column_x(column), ROW_OBJ), BASE_COLOUR, (1, 1, 1), exponent, None, None))
    for column, exponent in enumerate((10, 100, 1000)):
        objects.append((f"Legacy_Black_Ns{exponent}", (column_x(column), ROW_EDGE), BASE_COLOUR, (0, 0, 0), exponent, None, None))
    objects.append((f"Legacy_Checker_Ks_Ns{CHECKER_EXPONENT}", (column_x(6), ROW_EDGE), (1, 1, 1), (1, 1, 1), CHECKER_EXPONENT, CHECKER_TEXTURE, SPECULAR_TEXTURE))
    objects.append((f"Legacy_Checker_Ns{CHECKER_EXPONENT}", (column_x(6), ROW_TEXTURES), (1, 1, 1), (1, 1, 1), CHECKER_EXPONENT, CHECKER_TEXTURE, None))
    objects.append((f"Legacy_Dim_Ns{DIM_EXPONENT}", (column_x(0), ROW_TEXTURES), BASE_COLOUR, (DIM_SPECULAR,) * 3, DIM_EXPONENT, None, None))
    return objects


def write_obj(points, uvs, faces):
    MODELS.mkdir(parents=True, exist_ok=True)
    objects = obj_objects()

    mtl = ["# Copyright (c) 2026 DIVIDE-Studio", "# Generated by Tools/GenerateLegacyMaterialScene.py. Do not edit.", ""]
    for name, _, kd, ks, ns, map_kd, map_ks in objects:
        mtl += [f"newmtl {name}", "illum 2",
                f"Kd {' '.join(fmt(v) for v in kd)}", f"Ks {' '.join(fmt(v) for v in ks)}", "Ka 0 0 0", f"Ns {ns}"]
        if map_kd:
            mtl.append(f"map_Kd {map_kd}")
        if map_ks:
            mtl.append(f"map_Ks {map_ks}")
        mtl.append("")
    (MODELS / "LegacySpheres.mtl").write_text("\n".join(mtl), encoding="utf-8", newline="\n")

    obj = ["# Copyright (c) 2026 DIVIDE-Studio", "# Generated by Tools/GenerateLegacyMaterialScene.py. Do not edit.",
           "mtllib LegacySpheres.mtl"]
    obj += [f"vt {fmt(u)} {fmt(v)}" for u, v in uvs]
    obj += [f"vn {fmt(x)} {fmt(y)} {fmt(z)}" for x, y, z in points]
    for number, (name, (x0, y0), *_rest) in enumerate(objects):
        offset = number * len(points)
        obj += [f"o {name}"]
        obj += [f"v {fmt(x0 + RADIUS * x)} {fmt(y0 + RADIUS * y)} {fmt(RADIUS * z)}" for x, y, z in points]
        obj += [f"usemtl {name}"]
        for face in faces:
            obj.append("f " + " ".join(f"{offset + i + 1}/{i + 1}/{i + 1}" for i in face))
    (MODELS / "LegacySpheres.obj").write_text("\n".join(obj) + "\n", encoding="utf-8", newline="\n")
    return objects


def dae_objects():
    return [(f"Phong_Ns{exponent}", (column_x(column), ROW_DAE), exponent) for column, exponent in enumerate(EXPONENTS)]


def write_dae(points, uvs, faces):
    objects = dae_objects()
    triangles = []
    for face in faces:
        triangles.append(face[:3])
        if len(face) == 4:
            triangles.append((face[0], face[2], face[3]))
    flat_points = " ".join(fmt(RADIUS * v) for p in points for v in p)
    flat_normals = " ".join(fmt(v) for p in points for v in p)
    flat_uvs = " ".join(fmt(v) for uv in uvs for v in uv)
    indices = " ".join(f"{i} {i} {i}" for t in triangles for i in t)

    out = ['<?xml version="1.0" encoding="utf-8"?>', COPYRIGHT_XML,
           "<!-- Generated by Tools/GenerateLegacyMaterialScene.py. Do not edit. -->",
           '<COLLADA xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1">',
           "  <asset>",
           "    <contributor><authoring_tool>GenerateLegacyMaterialScene.py</authoring_tool></contributor>",
           "    <created>2026-12-09T00:00:00</created>",
           "    <modified>2026-12-09T00:00:00</modified>",
           '    <unit name="meter" meter="1"/>',
           "    <up_axis>Y_UP</up_axis>",
           "  </asset>",
           "  <library_effects>"]
    for name, _, exponent in objects:
        out += [f'    <effect id="{name}-effect">',
                "      <profile_COMMON>",
                '        <technique sid="common">',
                "          <phong>",
                f'            <diffuse><color sid="diffuse">{" ".join(fmt(v) for v in BASE_COLOUR)} 1</color></diffuse>',
                '            <specular><color sid="specular">1 1 1 1</color></specular>',
                f'            <shininess><float sid="shininess">{exponent}</float></shininess>',
                "          </phong>",
                "        </technique>",
                "      </profile_COMMON>",
                "    </effect>"]
    out += ["  </library_effects>", "  <library_materials>"]
    for name, _, _ in objects:
        out.append(f'    <material id="{name}-material" name="{name}"><instance_effect url="#{name}-effect"/></material>')
    out += ["  </library_materials>",
            "  <library_geometries>",
            '    <geometry id="sphere-mesh" name="sphere">',
            "      <mesh>",
            '        <source id="sphere-positions">',
            f'          <float_array id="sphere-positions-array" count="{len(points) * 3}">{flat_points}</float_array>',
            '          <technique_common><accessor source="#sphere-positions-array" count="%d" stride="3">'
            '<param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/></accessor></technique_common>' % len(points),
            "        </source>",
            '        <source id="sphere-normals">',
            f'          <float_array id="sphere-normals-array" count="{len(points) * 3}">{flat_normals}</float_array>',
            '          <technique_common><accessor source="#sphere-normals-array" count="%d" stride="3">'
            '<param name="X" type="float"/><param name="Y" type="float"/><param name="Z" type="float"/></accessor></technique_common>' % len(points),
            "        </source>",
            '        <source id="sphere-uvs">',
            f'          <float_array id="sphere-uvs-array" count="{len(uvs) * 2}">{flat_uvs}</float_array>',
            '          <technique_common><accessor source="#sphere-uvs-array" count="%d" stride="2">'
            '<param name="S" type="float"/><param name="T" type="float"/></accessor></technique_common>' % len(uvs),
            "        </source>",
            '        <vertices id="sphere-vertices"><input semantic="POSITION" source="#sphere-positions"/></vertices>',
            f'        <triangles material="surface" count="{len(triangles)}">',
            '          <input semantic="VERTEX" source="#sphere-vertices" offset="0"/>',
            '          <input semantic="NORMAL" source="#sphere-normals" offset="1"/>',
            '          <input semantic="TEXCOORD" source="#sphere-uvs" offset="2" set="0"/>',
            f"          <p>{indices}</p>",
            "        </triangles>",
            "      </mesh>",
            "    </geometry>",
            "  </library_geometries>",
            "  <library_visual_scenes>",
            '    <visual_scene id="Scene" name="Scene">']
    for name, (x, y), _ in objects:
        out += [f'      <node id="{name}" name="{name}" type="NODE">',
                f'        <translate sid="location">{fmt(x)} {fmt(y)} 0</translate>',
                '        <instance_geometry url="#sphere-mesh"><bind_material><technique_common>'
                f'<instance_material symbol="surface" target="#{name}-material"/></technique_common></bind_material></instance_geometry>',
                "      </node>"]
    out += ["    </visual_scene>", "  </library_visual_scenes>",
            '  <scene><instance_visual_scene url="#Scene"/></scene>', "</COLLADA>", ""]
    (MODELS / "LegacySpheres.dae").write_text("\n".join(out), encoding="utf-8", newline="\n")
    return objects


def transform(x, y):
    return ["<TRANSFORM>", "    <Transform>", f'        <position x="{fmt(x)}" y="{fmt(y)}" z="0" />',
            '        <orientation x="0" y="0" z="0" />', '        <scale x="1" y="1" z="1" />', "    </Transform>", "</TRANSFORM>"]


def write_node(name, lines):
    text = ['<?xml version="1.0" encoding="utf-8"?>', COPYRIGHT_XML] + lines
    (NODES / f"{name}.xml").write_text("\n".join(text) + "\n", encoding="utf-8", newline="\n")


def sphere_node(name, x, y, material):
    write_node(f"ROOT_{name}", ["<static>true</static>", f"<radius>{fmt(RADIUS)}</radius>", "<resolution>48</resolution>",
                                "<model>SPHERE_3D</model>", "<SPHERE_3D />"] + transform(x, y) +
               ["<BOUNDS />", "<RENDERING>", "    <World__AO__Participation>2</World__AO__Participation>", "    <Material>",
                "        <version>1</version>"] + [f"        {line}" for line in material] +
               ["        <emissive r=\"0\" g=\"0\" b=\"0\" />", "        <ambient r=\"0\" g=\"0\" b=\"0\" />",
                "        <doubleSided>false</doubleSided>", "        <receivesShadows>true</receivesShadows>",
                "        <bumpMethod>NONE</bumpMethod>", "        <transparencyEnabled>false</transparencyEnabled>",
                "        <useAlphaDiscard>false</useAlphaDiscard>", "    </Material>", "</RENDERING>"])


def colour(rgb):
    return f'<colour r="{fmt(rgb[0])}" g="{fmt(rgb[1])}" b="{fmt(rgb[2])}" a="1" />'


def metallic_roughness(rgb, metallic, roughness):
    return ["<shadingMode>PBR_MR</shadingMode>", colour(rgb), f"<metallic>{fmt(metallic)}</metallic>", f"<roughness>{fmt(roughness)}</roughness>"]


def specular_glossiness(rgb, specular, glossiness):
    return ["<shadingMode>PBR_SG</shadingMode>", colour(rgb),
            f'<specular r="{fmt(specular[0])}" g="{fmt(specular[1])}" b="{fmt(specular[2])}" />',
            "<specular_factor>1</specular_factor>", f"<glossiness_factor>{fmt(glossiness)}</glossiness_factor>"]


def mesh_nodes(name, model, submesh_count):
    write_node(f"ROOT_{name}", ["<static>true</static>", f"<model>legacymaterials/{model}</model>", "<MESH />"] + transform(0, 0) + ["<BOUNDS />"])
    for index in range(submesh_count):
        # Submesh XML carries no material, so the imported (converted) material is what renders.
        write_node(f"{name}_{name}_{index}", ["<static>true</static>", "<SUBMESH />", "<RENDERING>",
                                              "    <World__AO__Participation>2</World__AO__Participation>", "</RENDERING>"])


# Existing repository models with legacy materials, on the floor beside the sphere wall:
# (node, model, animated, position, yaw degrees, uniform scale). dwarf.x and Bob.md5mesh scale through their import sidecars,
# which also turn them away from this camera.
EXISTING_MODELS = [
    ("Dwarf", "dwarf.x", True, (-5.0, 0.0, 1.0), 180.0, 1.0),
    ("Bob", "Bob.md5mesh", True, (-7.0, 0.0, 1.0), 180.0, 1.0),
    ("Teapot", "teapot.obj", False, (4.8, 0.0, 1.0), 0.0, 0.008),
    ("RifleObj", "rifle.obj", False, (6.6, 0.22, 2.0), 90.0, 0.01),
    ("RifleAse", "Rifle2.ase", False, (6.6, 0.22, 0.5), 90.0, 0.01),
]


def existing_model_node(name, model, animated, position, yaw, scale):
    x, y, z = position
    write_node(f"ROOT_{name}", [f"<static>{'false' if animated else 'true'}</static>", f"<model>{model}</model>", "<MESH />",
                                "<TRANSFORM>", "    <Transform>", f'        <position x="{fmt(x)}" y="{fmt(y)}" z="{fmt(z)}" />',
                                f'        <orientation x="0" y="{fmt(yaw)}" z="0" />',
                                f'        <scale x="{fmt(scale)}" y="{fmt(scale)}" z="{fmt(scale)}" />', "    </Transform>",
                                "</TRANSFORM>", "<BOUNDS />"])


def write_scene(obj_count, dae_count):
    if NODES.exists():
        shutil.rmtree(NODES)
    NODES.mkdir(parents=True)
    for shared in ("ROOT_DefaultSky.xml", "ROOT_DefaultLight.xml", "ROOT_Floor.xml"):
        shutil.copyfile(TEST_PBR_NODES / shared, NODES / shared)

    spheres = []
    for column, exponent in enumerate(EXPONENTS):
        roughness = roughness_for(exponent)
        spheres.append((f"Ref_MR_{column}", column_x(column), ROW_REFERENCE, metallic_roughness(BASE_COLOUR, 0.0, roughness)))
        spheres.append((f"SG_{column}", column_x(column), ROW_SPEC_GLOSS, specular_glossiness(BASE_COLOUR, (0.04, 0.04, 0.04), 1.0 - roughness)))
    spheres.append(("Ref_MR_Matte", column_x(3), ROW_EDGE, metallic_roughness(BASE_COLOUR, 0.0, 1.0)))
    spheres.append(("SG_Gold", column_x(4), ROW_EDGE, specular_glossiness((0, 0, 0), GOLD, 1.0 - GOLD_ROUGHNESS)))
    spheres.append(("MR_Gold", column_x(5), ROW_EDGE, metallic_roughness(GOLD, 1.0, GOLD_ROUGHNESS)))
    spheres.append(("Ref_MR_Dim", column_x(1), ROW_TEXTURES,
                    metallic_roughness(BASE_COLOUR, 0.0, roughness_for(effective_exponent(DIM_SPECULAR, DIM_EXPONENT)))))
    spheres.append(("Ref_MR_SpecularMap", column_x(5), ROW_TEXTURES,
                    metallic_roughness(BASE_COLOUR, 0.0, roughness_for(effective_exponent(SPECULAR_TEXTURE_MEAN, CHECKER_EXPONENT)))))
    for name, x, y, material in spheres:
        sphere_node(name, x, y, material)

    mesh_nodes("LegacyObj", "LegacySpheres.obj", obj_count)
    mesh_nodes("LegacyDae", "LegacySpheres.dae", dae_count)
    for model in EXISTING_MODELS:
        existing_model_node(*model)

    assets = ['<?xml version="1.0" encoding="utf-8"?>', COPYRIGHT_XML, "<version>1</version>", "<entities>",
              '    <node name="ROOT" type="TRANSFORM">',
              '        <node name="DefaultSky" type="SKY" />',
              '        <node name="DefaultLight" type="TRANSFORM" />',
              '        <node name="Floor" type="BOX_3D" />']
    for mesh, count in (("LegacyObj", obj_count), ("LegacyDae", dae_count)):
        assets.append(f'        <node name="{mesh}" type="MESH">')
        assets += [f'            <node name="{mesh}_{index}" type="SUBMESH" />' for index in range(count)]
        assets.append("        </node>")
    assets += [f'        <node name="{name}" type="SPHERE_3D" />' for name, *_ in spheres]
    # No SUBMESH children: the imported, converted materials render unchanged.
    assets += [f'        <node name="{name}" type="MESH" />' for name, *_ in EXISTING_MODELS]
    assets += ["    </node>", "</entities>", ""]
    (SCENE / "assets.xml").write_text("\n".join(assets), encoding="utf-8", newline="\n")

    scene = (SCENES / "TestPBR.xml").read_text(encoding="utf-8")
    eye = '<eye x="0" y="3.9" z="17.5" />'
    assert eye in scene, "TestPBR.xml camera changed; update the generator"
    (SCENES / "TestLegacyMaterials.xml").write_text(scene.replace(eye, '<eye x="0" y="3.4" z="17.5" />'), encoding="utf-8", newline="\n")


def main():
    points, uvs, faces = sphere()
    check_winding(points, faces)
    write_textures()
    obj_count = len(write_obj(points, uvs, faces))
    dae_count = len(write_dae(points, uvs, faces))
    write_scene(obj_count, dae_count)


if __name__ == "__main__":
    main()
