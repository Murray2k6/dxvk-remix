"""Prepares the shaders of Snapdragon GSR for Vulkan. The files in third_party/gsr stay as they are.
usage: gsr_shaders.py convert|upscale IN.comp OUT.comp, or gsr_shaders.py gles IN.frag OUT.inc, or gsr_shaders.py function IN.frag OUT.glsl"""
import re, sys

# Vulkan has one list of bindings for everything, and OpenGL ES has one for each kind. These numbers are those in src/runtime/upscaler.cpp.
BINDINGS = { 'Params': 0, 'InputColor': 1, 'InputDepth': 2, 'InputVelocity': 3, 'PrevHistoryOutput': 7, 'MotionDepthClipAlphaBuffer': 8, 'YCoCgColor': 9,
             'write MotionDepthClipAlphaBuffer': 10, 'write YCoCgColor': 11, 'write SceneColorOutput': 12, 'write HistoryOutput': 13 }

def binding(match):
    kind, name = match.group(2) or '', match.group(3)
    key = ('write ' if 'writeonly' in match.group(0) else '') + name
    return f'layout(set = 1, binding = {BINDINGS[key]}{kind}) uniform{match.group(0).split("uniform", 1)[1]}'

mode, source, target = sys.argv[1:4]
text = open(source, encoding='utf-8').read().replace('\r\n', '\n')
if mode in ('convert', 'upscale'):
    text, found = re.subn(r'layout\(binding = (\d+)(, \w+)?\) uniform [\w ]*?(\w+)(?=;|\s*\{)', binding, text)
    if found != (6 if mode == 'convert' else 6):
        sys.exit(f'{source}: {found} bindings, another version?')
    text = text.replace('uniform readonly Params', 'uniform Params')
elif mode == 'gles':
    text = 'R"glsl(' + text.replace('#version 300 es', '#version 310 es') + ')glsl"\n'   # OpenGL ES 3.0 has no textureGather()
elif mode == 'function':
    # For a shader that keeps its picture in a buffer. It brings its own textureLod() and textureGather(), and calls sgsr1().
    for a, b in (('#version 300 es\n', ''), ('uniform highp vec4 ViewportInfo[1];\nuniform mediump sampler2D ps0;\n', ''), ('layout(location=0) in highp vec4 in_TEXCOORD0;\nlayout(location=0) out vec4 out_Target0;\n', ''), ('void main()', 'void sgsr1()')):
        if text.count(a) != 1:
            sys.exit(f'{source}: "{a.strip()}" is not there once, another version?')
        text = text.replace(a, b)
if mode in ('gles', 'function'):
    text = text.replace('\tint mode = OperationMode;', '\tconst int mode = OperationMode;')   # textureGather() takes only a constant
    text = re.sub(r'highp vec2\(', 'vec2(', text)                # a precision before a constructor is not GLSL, and not every compiler lets it pass
with open(target, 'w', encoding='utf-8', newline='\n') as f:
    f.write(text)
