#!/usr/bin/env python3
"""Writes docs/Parity.md: which of the desktop's settings mobile has. --check fails when the file is out of date."""
import importlib.util
import re
import sys
from collections import OrderedDict
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
GROUPS = OrderedDict([  # the desktop's group: what mobile has in its place, or why there is nothing
    ("rtx.atmosphere", "The Numos sky, with its settings on the Sky page."),
    ("rtx.displacement", "Not there. Parallax occlusion needs height maps, and many reads of them for every ray."),
    ("rtx.restirGI", "Not there. The light cache and the noise filter do its work."),
    ("rtx.di", "Not there. Each surface asks one light of each kind, chosen at random."),
    ("rtx.neeCache", "Not there. Glowing surfaces give light when a ray happens to meet them."),
    ("rtx.neuralRadianceCache", "NVIDIA only. The light cache (`rtx.sharc.indirectFromCache`) takes its place."),
    ("rtx.sharc", "An own light cache with the same idea. Settings that have no meaning in it are left out."),
    ("rtx.rayreconstruction", "NVIDIA only. The own noise filter takes its place: `mobile.denoisePasses` and `mobile.maxHistory`."),
    ("rtx.dlss", "NVIDIA only. Remix Plus SR and Snapdragon GSR take its place, with the quality modes of `rtx.qualityDLSS`."),
    ("rtx.xess", "Intel only, see DLSS."),
    ("rtx.fsr", "Not there, see DLSS."),
    ("rtx.dlfg", "NVIDIA only. `rtx.frameGenerationType` switches on frames that the wrapper makes itself."),
    ("rtx.fsrfg", "See rtx.dlfg."),
    ("rtx.neuralUplift", "NVIDIA only."),
    ("rtx.opacityMicromap", "Phones have none. The solid parts of cutouts are made solid for the hardware instead."),
    ("rtx.alphaBake", "See rtx.opacityMicromap."),
    ("rtx.terrainBaker", "Terrain is not baked. Tagged layers are painted onto what lies under them, with the baker's roughness and metal."),
    ("rtx.vramBudget", "The driver shares the memory with the game. Meshes and textures go after some time without use, and `mobile.replacementMemoryMB` limits mods."),
    ("rtx.texturemanager", "See rtx.vramBudget."),
    ("rtx.worldSpaceCapture", "For games with their own shaders on Direct3D. The wrapper reads the shaders of OpenGL ES and Vulkan games in its own way, see `mobile.matrix.*`."),
    ("rtx.vertexColorLights", "Not there."),
    ("rtx.shaderLights", "The wrapper has `mobile.gameLights` for that."),
    ("rtx.graph", "Remix Logic is not there."),
    ("rtx.weather", "The presets of the Numos sky are there. Files with own presets are not."),
    ("rtx.subsurface", "Not there."),
    ("rtx.eye", "For textures that are marked as eyes. Direct3D's texture generation, by which the desktop finds them, does not exist in OpenGL ES."),
    ("rtx.ntsc", "Not there."),
    ("rtx.nsight", "NVIDIA only."),
    ("rtx.present", "For Windows. `rtx.frameRateLimit` and `rtx.reflexMode` have replacements."),
    ("rtx.io", "RTX IO is NVIDIA only. Mods load on a thread in the background."),
    ("rtx.d3d9v2", "For Direct3D."),
    ("rtx.hostImport", "For Direct3D."),
    ("rtx.hostCalibration", "For Direct3D."),
    ("rtx.accel", "The wrapper builds its trees in its own way."),
    ("rtx.sparseRendering", "Not there."),
    ("rtx.ptPerformance", "The load control of mobile takes its place: `mobile.autoResolution`."),
    ("rtx.debugView", "100 of the desktop's views, see DebugViews.md. The value of a pixel is not printed."),
])


def main():
    api = (HERE / "src/runtime/remix_api.cpp").read_text()
    here = set(re.findall(r'RPM_OPT\("(rtx\.[^"]+)"', api))
    preset = set(re.findall(r'\{ "(\w+)", &', (HERE / "src/runtime/particles.cpp").read_text()))
    tags = set(re.findall(r'"(rtx\.[\w.]+)"', api)) | set(re.findall(r'"(rtx\.[\w.]+)"', (HERE / "src/menu/menu.cpp").read_text()))
    desktop = [line.split("|")[1] for line in (HERE.parent / "RtxOptions.md").read_text().splitlines() if line.startswith("|rtx.")]
    # The settings of the Numos sky come from its own table, which the runtime reads as a whole.
    spec = importlib.util.spec_from_file_location("options", HERE.parent / "scripts/gen_rtx_options_md.py")
    options = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(options)
    here |= {o["name"] for o in options.parse_numos_options()}
    groups = OrderedDict()
    for name in desktop:
        parts = name.split(".")
        group = ".".join(parts[:2]) if len(parts) > 2 else "rtx"
        have = name in here or (name in tags and (name.endswith("Textures") or name in ("rtx.lightConverter", "rtx.ignoreLights"))) or name.startswith("rtx.particles.globalPreset.")
        groups.setdefault(group, ([], []))[0 if have else 1].append(name)
    total = sum(len(a) for a, b in groups.values())
    out = ["# What mobile has of the desktop's settings", "", "Made by `tools/parity.py` from `RtxOptions.md` and the mobile runtime. Do not edit it by hand.", "",
           f"The desktop has {len(desktop)} settings. {total} of them act on mobile, with the same names. Many of the others belong to parts that only exist on Windows, on NVIDIA's GPUs or in Direct3D 9.", "",
           "| Group | On mobile | Notes |", "| :-- | :-- | :-- |"]
    for group, (have, miss) in sorted(groups.items(), key=lambda g: (-len(g[1][0]), g[0])):
        if have or group in GROUPS:
            out.append(f"| `{group}` | {len(have)} of {len(have) + len(miss)} | {GROUPS.get(group, '')} |")
    out += ["", "No group of settings that is missing above acts on mobile: " + ", ".join(f"`{g}`" for g, (have, miss) in sorted(groups.items()) if not have and g not in GROUPS) + ".", "",
            "## Large parts that are not there yet", "", "- Remix Logic (graphs in mods) and RemixFX (effect files).", "- ReSTIR for direct and indirect light.", "- Baking of terrain, displacement, subsurface scattering and thin films.", "- Files with own weather presets, and gamepads and screenshots for the free camera.",
            "- Frame generation and low latency in Vulkan games.", "", "## The settings that act", ""]
    for group, (have, miss) in sorted(groups.items()):
        if have:
            out.append(f"- **{group}:** " + ", ".join(f"`{h[len(group) + 1:]}`" for h in have))
    text = "\n".join(out) + "\n"
    path = HERE / "docs/Parity.md"
    if "--check" in sys.argv:
        if path.read_text() != text:
            sys.exit("docs/Parity.md is out of date. Run tools/parity.py.")
        return
    path.write_text(text)
    print(f"{total} of {len(desktop)}")


main()
