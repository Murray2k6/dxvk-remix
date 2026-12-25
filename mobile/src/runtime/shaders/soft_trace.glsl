// Ray tracing without ray tracing hardware, behind the names that pathtrace.comp uses for the hardware's ray queries. It walks two levels
// of box trees that bvh.cpp builds: one over the instances, and one over the triangles of each mesh.
//
// A node is 16 words: the boxes of its two children (min and max of the first, then of the second), and two links. A link counts nodes from
// the start of its tree. With the top bit set it is a leaf: how many entries in bits 27 to 30, and the first one below that. NO_CHILD marks
// a missing child. An instance is 32 words: object to world, world to object, first surface, mask, flags, where the mesh's nodes and
// triangles begin, and the link to its first node.
const uint RAY_NONE = 0u, RAY_FIRST_HIT = 4u, RAY_CULL_BACK = 16u, RAY_NO_OPAQUE = 64u;
const uint NO_CHILD = 0xffffffffu, LEAF = 0x80000000u;
const uint INSTANCE_WORDS = 32u, INST_OPAQUE = 1u, INST_TWO_SIDED = 2u, INST_FLIPPED = 4u;

#define rayQueryEXT uint
#define rayQueryInitializeEXT(q, tlas, flags, mask, o, tmin, d, tmax) q = 0u; softBegin(flags, mask, o, d, tmax)
#define rayQueryProceedEXT(q) softNext()
#define rayQueryGetIntersectionTypeEXT(q, committed) softType(committed)
#define rayQueryConfirmIntersectionEXT(q) softCommit()
#define HIT_SURFACE(q, committed) softSurface(committed)
#define rayQueryGetIntersectionPrimitiveIndexEXT(q, committed) (committed ? softHit.prim : softTry.prim)
#define rayQueryGetIntersectionBarycentricsEXT(q, committed) (committed ? softHit.bary : softTry.bary)
#define rayQueryGetIntersectionTEXT(q, committed) (committed ? softHit.t : softTry.t)
#define rayQueryGetIntersectionObjectToWorldEXT(q, committed) softMatrix(committed ? softHit.inst : softTry.inst, 0u)
#define rayQueryGetIntersectionWorldToObjectEXT(q, committed) softMatrix(committed ? softHit.inst : softTry.inst, 12u)
const uint RAY_TRIANGLE = 0u, RAY_NOTHING = 1u;

struct SoftHit { float t; uint inst, prim, surface; vec2 bary; };
SoftHit softHit, softTry;
bool softFound;
uint softFlags, softMask, softInst, softInstFlags, softLeafAt, softLeafEnd, softNodes, softTriangles;
vec3 softO, softD, softInvD, softWorldO, softWorldD;
int softTop, softBase;                               // softBase: the stack's height where the current mesh began, or -1 between meshes
const int SOFT_STACK = 48;
uint softStack[SOFT_STACK];

vec3 softVec3(uint at) { return uintBitsToFloat(uvec3(scene[at], scene[at + 1u], scene[at + 2u])); }
mat4x3 softMatrix(uint inst, uint offset) {          // stored by rows
  uint at = F.tables.w + inst * INSTANCE_WORDS + offset;
  vec4 a = uintBitsToFloat(uvec4(scene[at], scene[at + 1u], scene[at + 2u], scene[at + 3u])), b = uintBitsToFloat(uvec4(scene[at + 4u], scene[at + 5u], scene[at + 6u], scene[at + 7u])),
       c = uintBitsToFloat(uvec4(scene[at + 8u], scene[at + 9u], scene[at + 10u], scene[at + 11u]));
  return transpose(mat3x4(a, b, c));
}
uint softSurface(bool committed) { return committed ? softHit.surface : softTry.surface; }
uint softType(bool committed) { return committed ? (softFound ? RAY_TRIANGLE : RAY_NOTHING) : RAY_TRIANGLE; }
void softCommit() { softHit = softTry; softFound = true; }

vec3 softInverse(vec3 d) { return 1.0 / mix(d, vec3(1e-20), lessThan(abs(d), vec3(1e-20))); }
void softRay(vec3 o, vec3 d) { softO = o; softD = d; softInvD = softInverse(d); }
void softPush(uint link) { if (softTop < SOFT_STACK) softStack[softTop++] = link; }

void softBegin(uint flags, uint mask, vec3 o, vec3 d, float tmax) {
  softFlags = flags; softMask = mask; softWorldO = o; softWorldD = d; softRay(o, d);
  softHit.t = tmax; softHit.inst = 0u; softHit.prim = 0u; softHit.surface = 0u; softHit.bary = vec2(0.0); softFound = false; softTop = 0; softBase = -1; softLeafAt = softLeafEnd = 0u;
  if (F.soft.x != NO_CHILD) softPush(F.soft.x);
}

// Goes on to the next triangle that is not solid and lies in front of what is confirmed. Solid ones are confirmed on the way.
bool softNext() {
  if (softFound && (softFlags & RAY_FIRST_HIT) != 0u) return false;
  for (uint guard = 0u; guard < 4096u; ++guard) {
    while (softLeafAt < softLeafEnd) {               // 12 words each: a corner and two edges, then the surface and the triangle's number
      uint at = softLeafAt; softLeafAt += 12u;
      vec3 a = softVec3(at), e1 = softVec3(at + 3u), e2 = softVec3(at + 6u);
      vec3 p = cross(softD, e2); float det = dot(e1, p);
      if ((softFlags & RAY_CULL_BACK) != 0u && (softInstFlags & INST_TWO_SIDED) == 0u && (det > 0.0) != ((softInstFlags & INST_FLIPPED) == 0u)) continue;
      if (abs(det) < 1e-30) continue;
      float inv = 1.0 / det; vec3 s = softO - a; float u = dot(s, p) * inv; if (u < 0.0 || u > 1.0) continue;
      vec3 q = cross(s, e1); float v = dot(softD, q) * inv; if (v < 0.0 || u + v > 1.0) continue;
      float t = dot(e2, q) * inv; if (t <= 0.0 || t >= softHit.t) continue;
      softTry.t = t; softTry.inst = softInst; softTry.surface = scene[F.tables.w + softInst * INSTANCE_WORDS + 24u] + scene[at + 9u]; softTry.prim = scene[at + 10u]; softTry.bary = vec2(u, v);
      if ((softInstFlags & INST_OPAQUE) == 0u || (softFlags & RAY_NO_OPAQUE) != 0u) return true;
      softCommit(); if ((softFlags & RAY_FIRST_HIT) != 0u) return false;
    }
    if (softTop == softBase) { softBase = -1; softRay(softWorldO, softWorldD); }
    if (softTop == 0) return false;
    uint link = softStack[--softTop];
    if ((link & LEAF) != 0u) {
      uint first = link & 0x07ffffffu, count = (link >> 27u) & 15u;
      if (softBase >= 0) { softLeafAt = softTriangles + first * 12u; softLeafEnd = softLeafAt + count * 12u; continue; }
      uint at = F.tables.w + first * INSTANCE_WORDS;  // a leaf of the upper tree holds one instance
      if ((scene[at + 25u] & softMask) == 0u) continue;
      softInst = first; softInstFlags = scene[at + 26u]; softNodes = scene[at + 27u]; softTriangles = scene[at + 28u];
      mat4x3 m = softMatrix(first, 12u); softRay(m * vec4(softWorldO, 1.0), mat3(m) * softWorldD);
      softBase = softTop; softPush(scene[at + 29u]); continue;
    }
    uint at = (softBase >= 0 ? softNodes : F.soft.y) + link * 16u;
    vec3 lo0 = (softVec3(at) - softO) * softInvD, hi0 = (softVec3(at + 3u) - softO) * softInvD, lo1 = (softVec3(at + 6u) - softO) * softInvD, hi1 = (softVec3(at + 9u) - softO) * softInvD;
    vec3 n0 = min(lo0, hi0), f0 = max(lo0, hi0), n1 = min(lo1, hi1), f1 = max(lo1, hi1);
    float near0 = max(max(n0.x, n0.y), max(n0.z, 0.0)), far0 = min(min(f0.x, f0.y), min(f0.z, softHit.t)), near1 = max(max(n1.x, n1.y), max(n1.z, 0.0)), far1 = min(min(f1.x, f1.y), min(f1.z, softHit.t));
    uint a = scene[at + 12u], b = scene[at + 13u]; bool in0 = a != NO_CHILD && near0 <= far0 * 1.0000005, in1 = b != NO_CHILD && near1 <= far1 * 1.0000005;
    if (in0 && in1) { if (near0 < near1) { softPush(b); softPush(a); } else { softPush(a); softPush(b); } }
    else if (in0) softPush(a); else if (in1) softPush(b);
  }
  return false;
}
