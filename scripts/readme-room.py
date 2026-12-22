"""The living room in the README video, rendered with Blender (5.x, Cycles on a GPU).

  blender -b -P readme-room.py -- <shot A|B> <still frame|0 = all> <samples> <percent>
  shot A: into the TV, ends exactly on the picture. Shot B: starts on the picture and backs out into the room.

In B (below): screenA.mp4 and screenB.mp4 from "scripts/readme-media.sh clips", and assets/<name>/ from polyhaven.com (CC0):
modern_wooden_cabinet, potted_plant_04, pachira_aquatica_01, ceramic_vase_03 and decorative_book_set_01 (.blend with
textures), herringbone_parquet and painted_plaster_wall (Diffuse, Rough and nor_gl as .jpg). Used in the video:
"A 0 64 100" and "B 0 64 100", with GPU=<part of the name> to choose a card. Then for each: ffmpeg -framerate 30 -i out<shot>/f%04d.png -crf 10 shot<shot>.mp4
"""
import bpy, math, os, sys
from mathutils import Vector
shot, still, samples, pct = sys.argv[sys.argv.index("--") + 1:][:4]
still, samples, pct = int(still), int(samples), int(pct)
B = "/tmp/notatv-render/"
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
W, H, SZ = 1.44, 0.81, 1.36            # the picture on the TV, and the height of its middle
WALL = 0.0

def mat(name, col=(.5, .5, .5), rough=.5, metal=0.0, emit=None, power=1.0):
    m = bpy.data.materials.new(name); m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*col, 1); b.inputs["Roughness"].default_value = rough; b.inputs["Metallic"].default_value = metal
    if emit: b.inputs["Emission Color"].default_value = (*emit, 1); b.inputs["Emission Strength"].default_value = power
    return m
def tex(name, folder, scale, tint=None, rough=None, bump=1.0):
    m = mat(name); t = m.node_tree; b = t.nodes["Principled BSDF"]
    co = t.nodes.new("ShaderNodeTexCoord"); mp = t.nodes.new("ShaderNodeMapping"); mp.inputs["Scale"].default_value = (scale,) * 3
    t.links.new(co.outputs["Object"], mp.inputs["Vector"])
    def im(f, data):
        n = t.nodes.new("ShaderNodeTexImage"); n.image = bpy.data.images.load(B + f"assets/{folder}/{f}.jpg")
        n.projection = "BOX"; n.projection_blend = .1
        if data: n.image.colorspace_settings.name = "Non-Color"
        t.links.new(mp.outputs["Vector"], n.inputs["Vector"]); return n
    d = im("Diffuse", False); out = d.outputs["Color"]
    if tint:
        x = t.nodes.new("ShaderNodeMix"); x.data_type = "RGBA"; x.blend_type = "MULTIPLY"; x.inputs["Factor"].default_value = 1
        t.links.new(out, x.inputs["A"]); x.inputs["B"].default_value = (*tint, 1); out = x.outputs["Result"]
    t.links.new(out, b.inputs["Base Color"])
    if rough is None: t.links.new(im("Rough", True).outputs["Color"], b.inputs["Roughness"])
    else: b.inputs["Roughness"].default_value = rough
    n = t.nodes.new("ShaderNodeNormalMap"); n.inputs["Strength"].default_value = bump
    t.links.new(im("nor_gl", True).outputs["Color"], n.inputs["Color"]); t.links.new(n.outputs["Normal"], b.inputs["Normal"])
    return m
def box(name, size, loc, m, bevel=0.0):
    bpy.ops.mesh.primitive_cube_add(size=1, location=loc); o = bpy.context.object; o.name = name; o.scale = size
    bpy.ops.object.transform_apply(scale=True); o.data.materials.append(m)
    if bevel:
        k = o.modifiers.new("b", "BEVEL"); k.width = bevel; k.segments = 4
        for p in o.data.polygons: p.use_smooth = True
    return o
def load(a, loc, rot=0, scale=1.0, only=None):
    with bpy.data.libraries.load(B + f"assets/{a}/{a}.blend") as (s, d): d.objects = list(s.objects)
    os_ = [o for o in d.objects if o and o.type == "MESH" and (not only or only in o.name)]
    e = bpy.data.objects.new(a, None); sc.collection.objects.link(e)
    for o in os_:
        o.animation_data_clear()
        if o.name not in sc.collection.objects: sc.collection.objects.link(o)
        if o.parent not in os_: o.parent = e
    bpy.context.view_layer.update()
    pts = [o.matrix_world @ Vector(c) for o in os_ for c in o.bound_box]
    lo = Vector([min(p[i] for p in pts) for i in range(3)]); hi = Vector([max(p[i] for p in pts) for i in range(3)])
    print("ASSET", a, [o.name for o in os_][:6], "size", [round(x, 2) for x in hi - lo], flush=True)
    c = Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z))
    for o in os_:
        if o.parent == e: o.location -= c
    e.location = loc; e.rotation_euler.z = math.radians(rot); e.scale = (scale,) * 3
    return e, (hi - lo) * scale

wall = tex("wall", "painted_plaster_wall", .45, (.36, .22, .22), .92, .5)
floor = tex("floor", "herringbone_parquet", .55, (.62, .46, .38), None, .7)
box("wall", (12, .1, 4), (0, WALL + .05, 2), wall)
box("side", (.1, 9, 4), (-3.4, -4, 2), wall)
box("floor", (12, 10, .1), (0, -4.5, -.05), floor)
box("skirting", (12, .02, .09), (0, WALL - .01, .045), mat("skirt", (.05, .03, .03), .6), .004)

cab, size = load("modern_wooden_cabinet", (0, WALL - .27, 0)); top = size.z
if size.y > size.x: cab.rotation_euler.z = math.radians(90)
# the TV: a thin black frame on the wall
dark = mat("frame", (.006, .006, .007), .32, .4)
box("tv", (W + .022, .035, H + .022), (0, WALL - .045, SZ), dark, .006)
bpy.ops.mesh.primitive_plane_add(size=1, location=(0, WALL - .0635, SZ), rotation=(math.pi / 2, 0, 0)); scr = bpy.context.object
scr.scale = (W, H, 1); m = bpy.data.materials.new("screen"); m.use_nodes = True; t = m.node_tree; t.nodes.clear()
o = t.nodes.new("ShaderNodeOutputMaterial"); e = t.nodes.new("ShaderNodeEmission"); i = t.nodes.new("ShaderNodeTexImage")
i.image = bpy.data.images.load(B + f"screen{shot}.mp4"); i.image_user.frame_duration = 2000; i.image_user.use_auto_refresh = True; i.image_user.frame_start = 1
i.extension = "EXTEND"
# what the picture throws into the room is stronger than what the camera sees
lp = t.nodes.new("ShaderNodeLightPath"); mr = t.nodes.new("ShaderNodeMapRange"); mr.inputs["To Min"].default_value = 4.0; mr.inputs["To Max"].default_value = 1.0
t.links.new(lp.outputs["Is Camera Ray"], mr.inputs["Value"]); t.links.new(mr.outputs["Result"], e.inputs["Strength"])
t.links.new(i.outputs["Color"], e.inputs["Color"]); t.links.new(e.outputs["Emission"], o.inputs["Surface"]); scr.data.materials.append(m)

# the box itself: a Raspberry Pi in a small case with a green light, next to books and plants
box("pi", (.098, .068, .028), (.44, WALL - .30, top + .014), mat("case", (.02, .015, .016), .45), .006)
bpy.ops.mesh.primitive_uv_sphere_add(radius=.0022, location=(.478, WALL - .335, top + .014)); bpy.context.object.data.materials.append(mat("led", emit=(.1, 1, .25), power=14))
load("potted_plant_04", (-.84, WALL - .26, top), 20, 1.15)
load("ceramic_vase_03", (.86, WALL - .24, top), 15, .62)
load("pachira_aquatica_01", (-1.72, WALL - .5, .36), 30, 1.0, "_d")
box("pot", (.36, .36, .38), (-1.72, WALL - .5, .19), mat("pot", (.10, .06, .055), .7), .05)
load("decorative_book_set_01", (.12, WALL - .30, .40), 0, 1.0)
# a paper lamp on the floor at the right
bpy.ops.mesh.primitive_uv_sphere_add(radius=.21, segments=64, ring_count=32, location=(1.62, WALL - .52, .60)); g = bpy.context.object; bpy.ops.object.shade_smooth()
g.data.materials.append(mat("paper", (1, .82, .62), .9, emit=(1, .62, .34), power=.95))
bpy.ops.mesh.primitive_cylinder_add(radius=.012, depth=.42, location=(1.62, WALL - .52, .21)); bpy.context.object.data.materials.append(dark)
bpy.ops.mesh.primitive_cylinder_add(radius=.13, depth=.02, location=(1.62, WALL - .52, .01)); bpy.context.object.data.materials.append(dark)
bpy.context.view_layer.update()
for ob in [o for o in sc.objects if "magazine" in o.name or "book" in o.name]:   # only what stands inside the cabinet
    if ob.type == "MESH" and not -1.1 < sum((ob.matrix_world @ Vector(c)).x for c in ob.bound_box) / 8 < 1.13: ob.hide_render = True
def light(kind, loc, power, col, size=1, look=None):
    l = bpy.data.lights.new("l", kind); l.energy = power; l.color = col
    if kind == "AREA": l.size = size
    else: l.shadow_soft_size = size
    ob = bpy.data.objects.new("l", l); sc.collection.objects.link(ob); ob.location = loc
    if look: ob.rotation_euler = (Vector(look) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
light("POINT", (1.62, WALL - .52, .60), 30, (1, .56, .30), .22)
g.visible_shadow = False
light("AREA", (0, WALL - .02, SZ), 0, (1, .5, .3), 1)
light("AREA", (-3.2, -3.2, 2.6), 75, (.42, .46, .85), 1.6, (0, -.5, .8))   # evening from a window at the left
light("AREA", (2.6, -5.2, 2.8), 60, (1, .66, .46), 2.4, (0, -1, .4))
w = bpy.data.worlds.new("w"); sc.world = w; w.use_nodes = True; w.node_tree.nodes["Background"].inputs[0].default_value = (.030, .022, .030, 1)

cam = bpy.data.cameras.new("cam"); co = bpy.data.objects.new("cam", cam); sc.collection.objects.link(co); sc.camera = co
cam.lens = 35; cam.sensor_width = 36; fill = W * 35 / 36
FACE = WALL - .0635
def smooth(x): x = max(0, min(1, x)); return x * x * x * (x * (6 * x - 15) + 10)
N = 170 if shot == "A" else 210
near = Vector((0, FACE - fill, SZ)); far = Vector((1.55, -4.55, 1.12)) if shot == "A" else Vector((-1.35, -4.9, 1.05))
aim_far = Vector((.12, WALL, 1.02)) if shot == "A" else Vector((-.75, WALL, 1.12))
for f in range(1, N + 1):
    u = (f - 1) / (N - 1)
    k = smooth((u - .10) / .90) if shot == "A" else 1 - smooth(u / .82)
    drift = (Vector((-.16, .10, .0)) * (u if shot == "A" else (1 - u) * -1)) * (1 - k)
    p = far.lerp(near, k) + drift; a = aim_far.lerp(Vector((0, FACE, SZ)), smooth(k * 1.25))
    co.location = p; co.rotation_mode = "QUATERNION"; co.rotation_quaternion = (a - p).to_track_quat("-Z", "Y")
    co.keyframe_insert("location", frame=f); co.keyframe_insert("rotation_quaternion", frame=f)
cam.dof.use_dof = True; cam.dof.focus_object = scr; cam.dof.aperture_fstop = 2.8
sc.frame_start, sc.frame_end = 1, N
r = sc.render; r.engine = "CYCLES"; r.fps = 30; r.resolution_x, r.resolution_y, r.resolution_percentage = 1920, 1080, pct
pr = bpy.context.preferences.addons["cycles"].preferences; pr.compute_device_type = "OPTIX"; pr.get_devices()
for d in pr.devices: d.use = os.environ.get("GPU", "") in d.name and d.type == "OPTIX"
c = sc.cycles; c.device = "GPU"; c.samples = samples; c.use_adaptive_sampling = True; c.adaptive_threshold = .02
c.use_denoising = True; c.denoiser = "OPENIMAGEDENOISE"; c.denoising_use_gpu = True; c.max_bounces = 6; c.sample_clamp_indirect = 4; c.caustics_reflective = c.caustics_refractive = False
r.use_persistent_data = True; r.use_motion_blur = False
sc.view_settings.view_transform = "Standard"; sc.view_settings.look = "None"
r.image_settings.file_format = "PNG"
os.makedirs(B + "out" + shot, exist_ok=True)
import time
if still:
    sc.frame_set(still); r.filepath = B + f"still{shot}{still}.png"; t0 = time.time(); bpy.ops.render.render(write_still=True); print("TIME", round(time.time() - t0, 1), flush=True)
else:
    r.filepath = B + f"out{shot}/f"; r.use_overwrite = False; bpy.ops.render.render(animation=True); print("DONE", flush=True)
