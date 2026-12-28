#!/usr/bin/env python3
"""Checks that an export opens in the RTX Remix Toolkit. usage: toolkit_check.py CAPTURE.usda

It does what the Toolkit does with a capture (lightspeed.trex.capture.core.shared in github.com/NVIDIAGameWorks/toolkit-remix), with the
official USD library (pip install usd-core)."""
import re
import sys
from pathlib import Path

from pxr import Sdf, Usd, UsdGeom, UsdLux, UsdShade

path = Path(sys.argv[1])
problems = []


def check(ok, what):
    if not ok:
        problems.append(what)


check(path.parent.name in {"capture", "captures"}, "the folder has to be called captures")
layer = Sdf.Layer.OpenAsAnonymous(str(path), metadataOnly=True)
check(layer and layer.customLayerData.get("lightspeed_layer_type") == "capture", "the Toolkit does not see that it is a capture")
check(any((path.parent / "thumbs" / (name + ".dds")).exists() for name in (path.name, path.stem)), "no thumbnail")

layer = Sdf.Layer.FindOrOpen(str(path))
hashes = {}
for root in ("/RootNode/Looks", "/RootNode/meshes", "/RootNode/lights"):
    prim = layer.GetObjectAtPath(root)
    check(prim is not None, root + " is missing")
    for child in prim.nameChildren if prim else []:
        hashes[str(child.path)[-16:]] = child.path
        if root.endswith("meshes"):
            materials = child.relationships["material:binding"].targetPathList.explicitItems
            check(len(materials) == 1, f"{child.path} has no material")
for key in hashes:
    check(re.fullmatch("[A-Z0-9]{16}", key), f"{key} is no hash")

stage = Usd.Stage.Open(str(path))
check(not stage.GetCompositionErrors(), f"composition: {stage.GetCompositionErrors()[:3]}")
settings = stage.GetPrimAtPath("/remix_settings").GetAttribute("remix:remix_config").Get()
check(settings and any(line.startswith("rtx.zUp = ") for line in settings), "the settings of the renderer are missing")
check(stage.GetPrimAtPath("/RootNode/cameras/Camera").IsA(UsdGeom.Camera), "no camera")
meshes = triangles = textures = lights = instances = 0
for prim in stage.Traverse(Usd.TraverseInstanceProxies()):
    if prim.IsA(UsdGeom.Mesh):
        mesh = UsdGeom.Mesh(prim)
        points, counts, indices = mesh.GetPointsAttr().Get(), mesh.GetFaceVertexCountsAttr().Get(), mesh.GetFaceVertexIndicesAttr().Get()
        valid, why = UsdGeom.Mesh.ValidateTopology(indices, counts, len(points))
        check(valid, f"{prim.GetPath()}: {why}")
        st = UsdGeom.PrimvarsAPI(prim).GetPrimvar("st").Get()
        check(st and len(st) == len(points), f"{prim.GetPath()} has no texture coordinates")
        material, _ = UsdShade.MaterialBindingAPI(prim).ComputeBoundMaterial()
        check(bool(material), f"{prim.GetPath()} finds no material")
        meshes += 1
        triangles += len(counts)
    if prim.IsA(UsdShade.Shader):
        shader = UsdShade.Shader(prim)
        check(prim.GetAttribute("info:mdl:sourceAsset:subIdentifier").Get() == "AperturePBR_Opacity", f"{prim.GetPath()} is no Remix material")
        texture = shader.GetInput("diffuse_texture")
        if texture and texture.Get():
            check(bool(texture.Get().resolvedPath), f"{texture.Get().path} is missing")
            textures += 1
    if prim.HasAPI(UsdLux.LightAPI):
        lights += 1
    instances += prim.GetPath().GetParentPath() == Sdf.Path("/RootNode/instances")
for problem in problems[:20]:
    print("WRONG  " + problem)
print(f"toolkit: {instances} instances, {meshes} meshes with {triangles} triangles, {textures} textures and {lights} lights open as they should" if not problems else f"{len(problems)} problems")
sys.exit(bool(problems))
