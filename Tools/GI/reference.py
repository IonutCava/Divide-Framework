# Copyright (c) 2026 DIVIDE-Studio
"""Run with Blender 4.5 from the repo root. See README.md."""
import math
from pathlib import Path
import sys

import bpy
from mathutils import Vector

tracks = Path(__file__).parent
output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
assert not output.is_relative_to(Path.cwd())
output.mkdir(exist_ok=True, parents=True)


def xyz(v):
    x, y, z = v
    return Vector((x, -z, y))


def light(kind, power, direction, position=(0, 0, 0)):
    bpy.ops.object.light_add(type=kind, location=xyz(position))
    obj = bpy.context.object
    obj.rotation_euler = xyz(direction).to_track_quat('-Z', 'Y').to_euler()
    obj.data.energy = power
    return obj.data


def render(name):
    key = next(line.split() for line in (tracks / (name + '.camtrack')).read_text().splitlines()
               if line.startswith('key '))
    eye, target = [xyz(map(float, key[i:i+3])) for i in (3, 7)]
    bpy.ops.object.camera_add(location=eye)
    scene = bpy.context.scene
    cam = scene.camera = bpy.context.object
    cam.rotation_euler = (target - eye).to_track_quat('-Z', 'Y').to_euler()
    cam.data.sensor_fit = 'VERTICAL'
    cam.data.lens = cam.data.sensor_height / (2 * math.tan(math.radians(float(key[11])) / 2))
    scene.render.engine = 'CYCLES'
    scene.cycles.samples = 32
    scene.cycles.seed = 259
    scene.cycles.use_denoising = True
    scene.cycles.diffuse_bounces = 4
    scene.render.resolution_x, scene.render.resolution_y = 960, 540
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = 'Standard'
    scene.view_settings.exposure = 0
    scene.render.filepath = str(output / (name + '.png'))
    bpy.ops.render.render(write_still=True)
    bpy.data.objects.remove(cam, do_unlink=True)


def setup():
    scene = bpy.context.scene
    scene.world = bpy.data.worlds.new("Constant sky")
    scene.world.color = (0.18, 0.21, 0.25)
    light('SUN', 8, (0.25, -1, 0.16))


def box(name, center, size, color=(0.62, 0.62, 0.62), emission=0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=xyz(center))
    obj = bpy.context.object
    obj.name = name
    obj.dimensions = tuple(map(abs, xyz(size)))
    mat = bpy.data.materials.get(str(color))
    if mat is None:
        mat = bpy.data.materials.new(str(color))
        mat.use_nodes = True
        inputs = mat.node_tree.nodes['Principled BSDF'].inputs
        inputs['Base Color'].default_value = (*color, 1)
        inputs['Roughness'].default_value = 0.9
        inputs['Emission Color'].default_value = (*color, 1)
        inputs['Emission Strength'].default_value = emission
    obj.data.materials.append(mat)


def greybox():
    box('Floor', (0, -0.1, 1), (30, 0.2, 18))
    # Camera on the centreline. A full-height return screens the right witness.
    box('Receiver', (0, 1.5, -4), (6, 3, 0.1))
    box('Ceiling', (0, 3.05, -1.75), (6, 0.1, 4.5))
    for x in (-3, 3):
        box('Corridor', (x, 1.5, -0.5), (0.1, 3, 7))
    box('Baffle', (0, 1.5, -2.2), (0.06, 3, 3.6))
    box('Control seal', (1.1, 1.5, 0.15), (3.8, 3, 0.1), (0.01, 0.01, 0.01))
    box('Red reflector', (-1.5, 1.5, 2.95), (3, 3, 0.1), (0.85, 0.04, 0.02))
    box('Courtyard', (0, 1.5, 9), (12, 3, 0.1))
    # Cornell box, open towards +Z.
    box('Cornell back', (-8, 2, -4), (6, 4, 0.1))
    box('Red', (-11, 2, -1), (0.1, 4, 6), (0.75, 0.03, 0.02))
    box('Green', (-5, 2, -1), (0.1, 4, 6), (0.03, 0.65, 0.04))
    box('Roof', (-8, 4, -1), (6, 0.1, 6))
    box('Panel', (-8, 3.9, -1), (2, 0.05, 2), (1, 0.85, 0.6), 4)
    box('Tall', (-9, 1.1, -2), (1.4, 2.2, 1.4))
    box('Short', (-7, 0.5, 0), (1.3, 1, 1.3))
    # Window aperture on the courtyard side.
    box('Back', (8, 2, -6), (6, 4, 0.1))
    for x in (5, 11):
        box('Side', (x, 2, -4), (0.1, 4, 4))
    box('Roof', (8, 4, -4), (6, 0.1, 4))
    for x in (6, 10):
        box('Jamb', (x, 2, -2), (2, 4, 0.1))
    for y in (0.5, 3.5):
        box('Spandrel', (8, y, -2), (2, 1, 0.1))
    box('Trunk', (8, 1.7, 2), (0.45, 3.4, 0.45), (0.21, 0.09, 0.04))
    box('Canopy', (8, 4, 2), (5, 1.8, 4), (0.06, 0.32, 0.04))


bpy.ops.wm.read_factory_settings(use_empty=True)
greybox()
if '--export' in sys.argv:
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.join()
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    bpy.context.object.name = 'GI Greybox'
    bpy.ops.export_scene.gltf(filepath=str(Path.cwd() / 'assets/models/GIGreybox.glb'),
                              export_format='GLB', export_yup=True)
else:
    setup()
    light('POINT', 180, (0, -1, 0), (-8, 3.5, -1))
    for view in ('cornell', 'canopy', 'window', 'control'):
        render(view)
    spot = light('SPOT', 350, (0, 0, 1), (-1.5, 1.5, 0.9))
    spot.spot_size = math.radians(64)
    spot.spot_blend = 0.25
    render('cold')
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=str(Path.cwd() / 'assets/models/glTF-Sample-Assets/Models/Sponza/glTF/Sponza.gltf'))
    setup()
    for view, project in [('atrium', 'Rendering Experiments/TestGLTF'), ('war', 'Games/WarScene')]:
        import xml.etree.ElementTree as ET
        group, scene = project.split('/')
        node = Path('Projects') / group / 'Scenes' / scene / 'nodes/ROOT_Sponza.xml'
        transform = ET.fromstring('<root>' + node.read_text().split('?>', 1)[1] + '</root>').find('TRANSFORM/Transform')
        for obj in bpy.context.scene.objects:
            if obj.type == 'MESH' and not obj.parent:
                obj.location = xyz(float(transform.find('position').get(k)) for k in 'xyz')
                obj.rotation_mode = 'XYZ'
                obj.rotation_euler.z = math.radians(float(transform.find('orientation').get('y')))
                obj.scale = (float(transform.find('scale').get('x')),) * 3
        render(view)
