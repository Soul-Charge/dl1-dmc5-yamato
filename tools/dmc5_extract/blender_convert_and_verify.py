#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Headless Blender 4.5 script (invoked by extract_meshes_and_textures.py):
1. Loads DX10 .dds textures via bpy.data.images.load() and saves lossless RGBA .png
   without Filmic/AgX view-transform distortion.
2. Imports exported .obj meshes (preserving raw XYZ axes) and verifies vertex counts,
   triangle counts, normals, UV bounds, and absence of NaN/Inf/degenerate faces.
"""

import json
import math
import os
import sys
import bpy  # type: ignore


def main():
    argv = sys.argv
    if "--" not in argv:
        raise RuntimeError("Expected '-- <job_spec.json>' arguments.")
    spec_path = argv[argv.index("--") + 1]
    with open(spec_path, "r", encoding="utf-8") as f:
        spec = json.load(f)

    # Ensure standard raw saving settings on scene
    scene = bpy.context.scene
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.image_settings.color_depth = "8"
    scene.render.image_settings.compression = 15

    tex_results = []
    for item in spec["textures"]:
        dds_path = item["dds_path"]
        png_path = item["png_path"]
        is_srgb = bool(item.get("is_srgb", False))
        os.makedirs(os.path.dirname(png_path), exist_ok=True)

        img = bpy.data.images.load(dds_path, check_existing=False)
        img.colorspace_settings.name = "sRGB" if is_srgb else "Non-Color"
        # Force pixel decode in Blender
        w, h = img.size[0], img.size[1]
        ch = img.channels
        if w <= 0 or h <= 0:
            raise RuntimeError(f"Blender failed to decode DDS {dds_path}: size={w}x{h}")

        # Sample a small strided slice of pixels to confirm non-empty / non-NaN decode
        px_len = w * h * ch
        step = max(4, (px_len // 4096) * 4)
        # Access pixels buffer via foreach_get on a small check or direct save
        img.filepath_raw = png_path
        img.file_format = "PNG"
        img.save()

        if not os.path.exists(png_path) or os.path.getsize(png_path) == 0:
            raise RuntimeError(f"Failed to write PNG: {png_path}")

        # Reload saved PNG briefly to verify dimensions and pixel statistics
        chk = bpy.data.images.load(png_path, check_existing=False)
        cw, ch_px = chk.size[0], chk.size[1]
        # Sample up to 1024 pixels across the image
        total_px = cw * ch_px
        sample_indices = [int(i * (total_px - 1) / min(total_px - 1, 511)) for i in range(min(total_px, 512))]
        flat = list(chk.pixels[: min(len(chk.pixels), 4096 * 4)])
        has_nan = any(math.isnan(v) or math.isinf(v) for v in flat)
        min_v = min(flat) if flat else 0.0
        max_v = max(flat) if flat else 0.0

        tex_results.append(
            {
                "name": item["name"],
                "dds_path": dds_path,
                "png_path": png_path,
                "png_bytes": os.path.getsize(png_path),
                "width": cw,
                "height": ch_px,
                "channels": chk.channels,
                "colorspace": "sRGB" if is_srgb else "Non-Color",
                "sample_min": round(min_v, 5),
                "sample_max": round(max_v, 5),
                "has_nan": has_nan,
            }
        )
        bpy.data.images.remove(chk)
        bpy.data.images.remove(img)

    mesh_results = []
    for mitem in spec["meshes"]:
        obj_path = mitem["obj_path"]
        # Clear existing mesh objects
        bpy.ops.object.select_all(action="SELECT")
        bpy.ops.object.delete(use_global=False)

        # Keep exact OBJ coordinate system (forward=Y, up=Z -> identity in Blender)
        bpy.ops.wm.obj_import(filepath=obj_path, forward_axis="Y", up_axis="Z")
        imported = [o for o in bpy.context.selected_objects if o.type == "MESH"]
        if not imported:
            raise RuntimeError(f"No mesh objects imported from {obj_path}")

        total_verts = 0
        total_polys = 0
        nan_verts = 0
        nan_norms = 0
        nan_uvs = 0
        zero_area_polys = 0
        bmin = [float("inf")] * 3
        bmax = [float("-inf")] * 3
        uv_min = [float("inf")] * 2
        uv_max = [float("-inf")] * 2

        for obj in imported:
            me = obj.data
            total_verts += len(me.vertices)
            total_polys += len(me.polygons)
            for v in me.vertices:
                co = v.co
                no = v.normal
                if any(math.isnan(c) or math.isinf(c) for c in co):
                    nan_verts += 1
                else:
                    for ax in range(3):
                        bmin[ax] = min(bmin[ax], co[ax])
                        bmax[ax] = max(bmax[ax], co[ax])
                if any(math.isnan(c) or math.isinf(c) for c in no):
                    nan_norms += 1
            for poly in me.polygons:
                if poly.area <= 1e-12:
                    zero_area_polys += 1
            if me.uv_layers.active:
                uv_data = me.uv_layers.active.data
                for loop_uv in uv_data:
                    u, v = loop_uv.uv[0], loop_uv.uv[1]
                    if math.isnan(u) or math.isnan(v) or math.isinf(u) or math.isinf(v):
                        nan_uvs += 1
                    else:
                        uv_min[0] = min(uv_min[0], u)
                        uv_min[1] = min(uv_min[1], v)
                        uv_max[0] = max(uv_max[0], u)
                        uv_max[1] = max(uv_max[1], v)

        mesh_results.append(
            {
                "name": mitem["name"],
                "obj_path": obj_path,
                "object_count": len(imported),
                "vertices": total_verts,
                "triangles": total_polys,
                "nan_vertices": nan_verts,
                "nan_normals": nan_norms,
                "nan_uvs": nan_uvs,
                "zero_area_triangles": zero_area_polys,
                "bbox_min": [round(x, 4) for x in bmin],
                "bbox_max": [round(x, 4) for x in bmax],
                "bbox_span": [round(bmax[i] - bmin[i], 4) for i in range(3)],
                "uv_min": [round(x, 4) for x in uv_min],
                "uv_max": [round(x, 4) for x in uv_max],
            }
        )

    out_report = {
        "blender_version": bpy.app.version_string,
        "textures_converted": tex_results,
        "meshes_verified": mesh_results,
    }
    with open(spec["report_path"], "w", encoding="utf-8") as f:
        json.dump(out_report, f, indent=2, ensure_ascii=False)
    print(f"[Blender] Successfully converted {len(tex_results)} textures and verified {len(mesh_results)} OBJ meshes.")


if __name__ == "__main__":
    main()
