import bpy, os

for n in ("Reimu", "Cirno"):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.wm.obj_import(
        filepath=os.path.abspath(n + ".obj"), forward_axis="Y", up_axis="Z"
    )
    obj = bpy.context.selected_objects[0]
    import bmesh

    mesh = obj.data
    bm = bmesh.new()
    bm.from_mesh(mesh)
    last = len(mesh.materials) - 1
    assert last == (28 if n == "Reimu" else 22), (
        "EDA material order changed; check substrate and silk"
    )
    bmesh.ops.delete(
        bm, geom=[f for f in bm.faces if f.material_index == last - 1], context="FACES"
    )
    uv = bm.loops.layers.uv.verify()
    for side in ["T", "B"]:
        mat = bpy.data.materials.new(side)
        mat.use_nodes = True
        tree = mat.node_tree
        t = tree.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(os.path.abspath(n + side + ".png"))
        tree.links.new(t.outputs[0], tree.nodes.get("Principled BSDF").inputs[0])
        mesh.materials.append(mat)
    for f in bm.faces:
        if f.material_index == last and abs(f.normal.z) > 0.9:
            f.material_index = last + (1 if f.calc_center_median().z > -1 else 2)
            for l in f.loops:
                x, y, z = l.vert.co
                l[uv].uv = (
                    (x + (55 if n == "Reimu" else 27)) / 110,
                    (y + (55 if n == "Reimu" else 5)) / 110,
                )
    bm.to_mesh(mesh)
    bm.free()
    bpy.ops.export_scene.gltf(
        filepath=os.path.abspath(n + ".glb"),
        export_yup=False,
        export_image_format="AUTO",
    )
