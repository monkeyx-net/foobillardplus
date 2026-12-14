/* glcompat.c
**
**    OpenGL ES 2.0 back-end for Foobillard++
**
**    A compact re-implementation of the parts of the OpenGL 1.x fixed-function
**    pipeline that Foobillard++ uses, written on top of OpenGL ES 2.0:
**
**      - modelview / projection / texture matrix stacks
**      - client vertex arrays (with buffer objects shadowed in RAM)
**      - immediate mode (glBegin/glEnd)
**      - display lists, compiled into static VBOs; consecutive draws with the
**        same vertex layout are merged into a single indexed triangle batch,
**        so the thousands of tiny strips in the furniture models become a few
**        draw calls (important on Mali-G31 class GPUs)
**      - per-vertex lighting (2 lights, materials, color material)
**      - linear fog, texture environments MODULATE/REPLACE
**      - texgen: sphere map, reflection map, object linear, eye linear
**      - 2D and cube map textures on two texture units
**
**    Shaders are generated per state combination and cached.
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#define FGL_IMPLEMENTATION
#include "glcompat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GL_DOUBLE
#define GL_DOUBLE 0x140A
#endif
#ifndef GL_INT
#define GL_INT 0x1404
#endif
#ifndef GL_UNSIGNED_INT
#define GL_UNSIGNED_INT 0x1405
#endif
#define GL_QUAD_STRIP 0x0008

/* ====================================================================== */
/*  Small helpers                                                          */
/* ====================================================================== */

static void *xrealloc(void *p, size_t n)
{
    void *r = realloc(p, n ? n : 1);
    if (!r) {
        fprintf(stderr, "glcompat: out of memory (%lu bytes)\n", (unsigned long)n);
        abort();
    }
    return r;
}

#define GROW(ptr, cap, need)                                                   \
    do {                                                                       \
        if ((size_t)(need) > (size_t)(cap)) {                                  \
            size_t nc_ = (cap) ? (size_t)(cap) : 16;                           \
            while (nc_ < (size_t)(need)) nc_ *= 2;                             \
            (ptr) = xrealloc((ptr), nc_ * sizeof(*(ptr)));                     \
            (cap) = nc_;                                                       \
        }                                                                      \
    } while (0)

typedef struct { GLfloat m[16]; } Mat4;

static void mat_identity(GLfloat *m)
{
    memset(m, 0, 16 * sizeof(GLfloat));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

/* r = a * b (column major, like OpenGL) */
static void mat_mul(GLfloat *r, const GLfloat *a, const GLfloat *b)
{
    GLfloat t[16];
    int i, j;
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++)
            t[j * 4 + i] = a[0 * 4 + i] * b[j * 4 + 0] + a[1 * 4 + i] * b[j * 4 + 1] +
                           a[2 * 4 + i] * b[j * 4 + 2] + a[3 * 4 + i] * b[j * 4 + 3];
    memcpy(r, t, sizeof(t));
}

static void mat_xform(const GLfloat *m, const GLfloat *v, GLfloat *out)
{
    GLfloat r[4];
    int i;
    for (i = 0; i < 4; i++)
        r[i] = m[i] * v[0] + m[4 + i] * v[1] + m[8 + i] * v[2] + m[12 + i] * v[3];
    memcpy(out, r, sizeof(r));
}

/* inverse transpose of the upper 3x3 (the GL "normal matrix") */
static void mat_normal(const GLfloat *m, GLfloat *n)
{
    GLfloat a = m[0], b = m[4], c = m[8];
    GLfloat d = m[1], e = m[5], f = m[9];
    GLfloat g = m[2], h = m[6], i = m[10];
    GLfloat A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    GLfloat D = -(b * i - c * h), E = a * i - c * g, F = -(a * h - b * g);
    GLfloat G = b * f - c * e, H = -(a * f - c * d), I = a * e - b * d;
    GLfloat det = a * A + b * B + c * C;
    if (fabsf(det) < 1e-30f) {
        memset(n, 0, 9 * sizeof(GLfloat));
        n[0] = n[4] = n[8] = 1.0f;
        return;
    }
    det = 1.0f / det;
    /* inverse = adj^T / det ; we want transpose(inverse) = adj / det,
       stored column major */
    n[0] = A * det; n[3] = B * det; n[6] = C * det;
    n[1] = D * det; n[4] = E * det; n[7] = F * det;
    n[2] = G * det; n[5] = H * det; n[8] = I * det;
}

/* ====================================================================== */
/*  State                                                                  */
/* ====================================================================== */

enum { A_POS = 0, A_NORMAL, A_COLOR, A_TEX0, A_TEX1, A_COUNT };

#define LAYOUT_NORMAL 1
#define LAYOUT_COLOR  2
#define LAYOUT_TEX0   4
#define LAYOUT_TEX1   8

typedef struct {
    GLint size;
    GLenum type;
    GLsizei stride;
    const void *ptr;
    GLuint buffer;
    int enabled;
} ClientArray;

/* resolved vertex source for one attribute */
typedef struct {
    const void *ptr;
    GLint size;
    GLenum type;
    GLsizei stride;
    GLboolean normalized;
    int present;
} Src;

#define STACK_MV   48
#define STACK_PRJ  8
#define STACK_TEX  8

typedef struct {
    int enabled2D, enabledCube;
    GLuint bound2D, boundCube;
    GLenum env;
    int gen[4];
    GLenum genMode[4];
    GLfloat objPlane[4][4];
    GLfloat eyePlane[4][4];
    Mat4 stack[STACK_TEX];
    int depth;
} TexUnit;

typedef struct {
    int enabled;
    GLfloat amb[4], diff[4], spec[4], pos[4];
} Light;

typedef struct {
    GLfloat amb[4], diff[4], spec[4], emi[4];
    GLfloat shin;
} Material;

typedef struct {
    GLfloat color[4];
    GLfloat normal[3];
    GLfloat tex[4];
} CurrentAttr;

/* shadowed buffer objects */
typedef struct {
    void *data;
    GLsizeiptr size;
    int used;
} ShadowBuf;

struct List;

static struct {
    int inited;

    /* matrices */
    GLenum matrixMode;
    Mat4 mv[STACK_MV]; int mvDepth;
    Mat4 prj[STACK_PRJ]; int prjDepth;
    GLfloat normalMat[9];
    int normalDirty;

    /* client arrays */
    ClientArray arr[A_COUNT];
    int clientUnit;
    GLuint boundArrayBuf, boundElemBuf;
    ShadowBuf *bufs; int nbufs, capbufs;

    /* fixed function */
    int lighting, colorMaterial, fog, normalize;
    GLenum colorMaterialMode;
    Light light[2];
    GLfloat sceneAmb[4];
    Material mat;
    CurrentAttr cur;
    GLfloat fogStart, fogEnd, fogDensity, fogColor[4];
    GLenum fogMode;

    TexUnit unit[2];
    int activeUnit;
    int realActiveUnit;

    GLenum polyFront, polyBack;
    GLint viewport[4];

    /* per-texture base format and emulated GL_TEXTURE_BASE_LEVEL */
    GLenum *texFormat; int capTexFormat;
    unsigned char *texBase; int capTexBase;

    /* change serials (uniform upload tracking) */
    unsigned serMV, serPrj, serTex, serLight, serMat, serFog, serTexgen;

    /* attrib arrays enabled on the real GL side */
    int realAttribEnabled[A_COUNT];
    GLuint realArrayBuf, realElemBuf;

    /* extensions */
    int extUint, extAniso;
    GLfloat lineWidthRange[2];
    char extString[512];

    /* push attrib */
    CurrentAttr attrStack[8]; int attrDepth;

    /* display lists */
    struct List **lists; int capLists;
    GLuint nextList;
    struct List *compiling;
    GLenum compileMode;
    int callDepth;

    /* immediate mode */
    int inBegin;
    GLenum beginMode;
    GLfloat *imm; int immCount, immCap;   /* 16 floats / vertex */
    int immLayout;
} S;

#define IMM_STRIDE 16  /* pos 4, normal 3, color 4, tex 4, pad 1 */

/* ====================================================================== */
/*  Display list storage                                                   */
/* ====================================================================== */

enum {
    OP_ENABLE, OP_DISABLE, OP_ACTIVETEX,
    OP_MATRIXMODE, OP_LOADIDENTITY, OP_LOADMATRIX, OP_MULTMATRIX,
    OP_PUSHMATRIX, OP_POPMATRIX, OP_TRANSLATE, OP_ROTATE, OP_SCALE,
    OP_FRUSTUM, OP_ORTHO,
    OP_COLOR, OP_NORMAL, OP_TEXCOORD,
    OP_MATERIAL, OP_COLORMATERIAL, OP_LIGHT, OP_LIGHTMODEL, OP_FOG,
    OP_TEXENV, OP_TEXGENI, OP_TEXGENFV, OP_BINDTEXTURE, OP_TEXPARAMI, OP_TEXPARAMF,
    OP_BLENDFUNC, OP_DEPTHMASK, OP_DEPTHFUNC, OP_CULLFACE, OP_FRONTFACE,
    OP_POLYMODE, OP_POLYOFFSET, OP_LINEWIDTH, OP_COLORMASK, OP_CLEAR,
    OP_CLEARCOLOR, OP_VIEWPORT, OP_CALLLIST, OP_PUSHATTRIB, OP_POPATTRIB,
    OP_BATCH
};

#define PRIM_TRIS  0
#define PRIM_LINES 1

typedef struct Batch {
    int layout, prim;
    GLfloat *vdata; int vcount, vcap;   /* floats per vertex = stride */
    GLushort *idx; int icount, icap;
    GLuint vbo, ibo, lineIbo;
    int lineCount;
    int finalized;
} Batch;

typedef struct {
    int op;
    GLenum e[4];
    GLfloat f[16];
    Batch *batch;
} Cmd;

typedef struct List {
    Cmd *cmds; int ncmds, capcmds;
} List;

static int layout_floats(int layout)
{
    int n = 3;
    if (layout & LAYOUT_NORMAL) n += 3;
    if (layout & LAYOUT_COLOR) n += 4;
    if (layout & LAYOUT_TEX0) n += 2;
    if (layout & LAYOUT_TEX1) n += 2;
    return n;
}

static Cmd *rec(int op)
{
    List *l = S.compiling;
    Cmd *c;
    GROW(l->cmds, l->capcmds, l->ncmds + 1);
    c = &l->cmds[l->ncmds++];
    memset(c, 0, sizeof(*c));
    c->op = op;
    return c;
}

/* record if compiling; returns 1 if the caller must not execute */
#define RECORD_ONLY() (S.compiling && S.compileMode == GL_COMPILE)

/* ====================================================================== */
/*  Shader management                                                      */
/* ====================================================================== */

#define GEN_NONE   0
#define GEN_SPHERE 1
#define GEN_REFL   2
#define GEN_OBJ    3
#define GEN_EYE    4

#define TEXMODE_NONE 0
#define TEXMODE_2D   1
#define TEXMODE_CUBE 2

typedef struct {
    unsigned key;
    GLuint prog;
    GLint uMVP, uMV, uNM, uTexMat0, uTexMat1;
    GLint uLightPos, uLightAmb, uLightDiff, uLightSpec;
    GLint uSceneAmb, uMatAmb, uMatDiff, uMatSpec, uMatEmi, uShin;
    GLint uFog, uFogColor;
    GLint uPlanes0, uPlanes1;
    GLint uTexMask0, uTexMask1;
    unsigned serMV, serPrj, serTex, serLight, serMat, serFog, serTexgen;
    int used;
} Program;

#define MAX_PROGRAMS 128
static Program programs[MAX_PROGRAMS];
static int nprograms;
static Program *curProg;
static unsigned curTexMask[2][4];  /* bit pattern check for masks */

static const char *vs_body =
"attribute vec4 aPos;\n"
"attribute vec3 aNormal;\n"
"attribute vec4 aColor;\n"
"attribute vec4 aTex0;\n"
"attribute vec4 aTex1;\n"
"uniform mat4 uMVP;\n"
"uniform mat4 uMV;\n"
"uniform mat3 uNM;\n"
"varying vec4 vColor;\n"
"#if TEX0\n"
"uniform mat4 uTexMat0;\n"
"varying vec4 vTex0;\n"
"#endif\n"
"#if TEX1\n"
"uniform mat4 uTexMat1;\n"
"varying vec4 vTex1;\n"
"#endif\n"
"#if TEX0 && (GEN0 == 3 || GEN0 == 4)\n"
"uniform vec4 uPlanes0[2];\n"
"#endif\n"
"#if TEX1 && (GEN1 == 3 || GEN1 == 4)\n"
"uniform vec4 uPlanes1[2];\n"
"#endif\n"
"#if FOG\n"
"uniform vec2 uFog;\n"
"varying float vFog;\n"
"#endif\n"
"#if LIGHTING\n"
"uniform vec4 uLightPos[2];\n"
"uniform vec4 uLightAmb[2];\n"
"uniform vec4 uLightDiff[2];\n"
"uniform vec4 uLightSpec[2];\n"
"uniform vec4 uSceneAmb;\n"
"uniform vec4 uMatAmb;\n"
"uniform vec4 uMatDiff;\n"
"uniform vec4 uMatSpec;\n"
"uniform vec4 uMatEmi;\n"
"uniform float uShin;\n"
"vec4 doLight(vec4 lp, vec4 la, vec4 ld, vec4 ls, vec3 V, vec3 n, vec4 amb, vec4 dif) {\n"
"  vec3 L = normalize(lp.xyz - V * lp.w);\n"
"  float nl = dot(n, L);\n"
"  vec4 c = amb * la;\n"
"  if (nl > 0.0) {\n"
"    c += nl * dif * ld;\n"
"    vec3 H = normalize(L + vec3(0.0, 0.0, 1.0));\n"
"    float nh = max(dot(n, H), 1e-4);\n"
"    c += pow(nh, uShin) * uMatSpec * ls;\n"
"  }\n"
"  return c;\n"
"}\n"
"#endif\n"
"vec4 sphereMap(vec3 u, vec3 n) {\n"
"  vec3 r = u - 2.0 * n * dot(n, u);\n"
"  float m = 2.0 * sqrt(r.x * r.x + r.y * r.y + (r.z + 1.0) * (r.z + 1.0));\n"
"  return vec4(r.x / m + 0.5, r.y / m + 0.5, 0.0, 1.0);\n"
"}\n"
"void main() {\n"
"  gl_Position = uMVP * aPos;\n"
"  vec4 ec = uMV * aPos;\n"
"  vec3 n = uNM * aNormal;\n"
"  vec3 u = normalize(ec.xyz);\n"
"#if LIGHTING\n"
"#if COLORMAT\n"
"  vec4 amb = aColor; vec4 dif = aColor;\n"
"#else\n"
"  vec4 amb = uMatAmb; vec4 dif = uMatDiff;\n"
"#endif\n"
"  vec4 c = uMatEmi + amb * uSceneAmb;\n"
"#if LIGHT0\n"
"  c += doLight(uLightPos[0], uLightAmb[0], uLightDiff[0], uLightSpec[0], ec.xyz, n, amb, dif);\n"
"#endif\n"
"#if LIGHT1\n"
"  c += doLight(uLightPos[1], uLightAmb[1], uLightDiff[1], uLightSpec[1], ec.xyz, n, amb, dif);\n"
"#endif\n"
"  vColor = vec4(clamp(c.rgb, 0.0, 1.0), clamp(dif.a, 0.0, 1.0));\n"
"#else\n"
"  vColor = clamp(aColor, 0.0, 1.0);\n"
"#endif\n"
"#if TEX0\n"
"#if GEN0 == 1\n"
"  vec4 t0 = sphereMap(u, n);\n"
"#elif GEN0 == 2\n"
"  vec4 t0 = vec4(u - 2.0 * n * dot(n, u), 1.0);\n"
"#elif GEN0 == 3\n"
"  vec4 t0 = vec4(dot(uPlanes0[0], aPos), dot(uPlanes0[1], aPos), 0.0, 1.0);\n"
"#elif GEN0 == 4\n"
"  vec4 t0 = vec4(dot(uPlanes0[0], ec), dot(uPlanes0[1], ec), 0.0, 1.0);\n"
"#else\n"
"  vec4 t0 = aTex0;\n"
"#endif\n"
"  vTex0 = uTexMat0 * t0;\n"
"#endif\n"
"#if TEX1\n"
"#if GEN1 == 1\n"
"  vec4 t1 = sphereMap(u, n);\n"
"#elif GEN1 == 2\n"
"  vec4 t1 = vec4(u - 2.0 * n * dot(n, u), 1.0);\n"
"#elif GEN1 == 3\n"
"  vec4 t1 = vec4(dot(uPlanes1[0], aPos), dot(uPlanes1[1], aPos), 0.0, 1.0);\n"
"#elif GEN1 == 4\n"
"  vec4 t1 = vec4(dot(uPlanes1[0], ec), dot(uPlanes1[1], ec), 0.0, 1.0);\n"
"#else\n"
"  vec4 t1 = aTex1;\n"
"#endif\n"
"  vTex1 = uTexMat1 * t1;\n"
"#endif\n"
"#if FOG\n"
"  vFog = clamp((uFog.x - abs(ec.z)) * uFog.y, 0.0, 1.0);\n"
"#endif\n"
"}\n";

static const char *fs_body =
"varying vec4 vColor;\n"
"#if TEX0\n"
"varying vec4 vTex0;\n"
"uniform vec4 uTexMask0;\n"
"#if TEX0 == 2\n"
"uniform samplerCube uCube0;\n"
"#else\n"
"uniform sampler2D uTex0;\n"
"#endif\n"
"#endif\n"
"#if TEX1\n"
"varying vec4 vTex1;\n"
"uniform vec4 uTexMask1;\n"
"uniform sampler2D uTex1;\n"
"#endif\n"
"#if FOG\n"
"varying float vFog;\n"
"uniform vec4 uFogColor;\n"
"#endif\n"
"void main() {\n"
"  vec4 c = vColor;\n"
"#if TEX0\n"
"#if TEX0 == 2\n"
"  vec4 t0 = textureCube(uCube0, vTex0.xyz);\n"
"#else\n"
"  vec4 t0 = texture2D(uTex0, vTex0.st);\n"
"#endif\n"
"#if ENV0\n"
"  c = mix(c, t0, uTexMask0);\n"
"#else\n"
"  c = c * mix(vec4(1.0), t0, uTexMask0);\n"
"#endif\n"
"#endif\n"
"#if TEX1\n"
"  vec4 t1 = texture2D(uTex1, vTex1.st);\n"
"#if ENV1\n"
"  c = mix(c, t1, uTexMask1);\n"
"#else\n"
"  c = c * mix(vec4(1.0), t1, uTexMask1);\n"
"#endif\n"
"#endif\n"
"#if FOG\n"
"  c.rgb = mix(uFogColor.rgb, c.rgb, vFog);\n"
"#endif\n"
"  gl_FragColor = c;\n"
"}\n";

/* key layout */
#define K_LIGHTING   (1u << 0)
#define K_LIGHT0     (1u << 1)
#define K_LIGHT1     (1u << 2)
#define K_COLORMAT   (1u << 3)
#define K_FOG        (1u << 4)
#define K_TEX0_SHIFT 5   /* 2 bits */
#define K_GEN0_SHIFT 7   /* 3 bits */
#define K_ENV0       (1u << 10)
#define K_TEX1       (1u << 11)
#define K_GEN1_SHIFT 12  /* 3 bits */
#define K_ENV1       (1u << 15)

static GLuint compile_shader(GLenum type, const char *defs, const char *body)
{
    const char *src[3];
    GLuint sh = glCreateShader(type);
    GLint ok = 0;
    src[0] = (type == GL_FRAGMENT_SHADER)
                 ? "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"
                 : "precision highp float;\n";
    src[1] = defs;
    src[2] = body;
    glShaderSource(sh, 3, src, NULL);
    glCompileShader(sh);
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        fprintf(stderr, "glcompat: shader compile failed:\n%s\n%s\n", defs, log);
    }
    return sh;
}

static Program *get_program(unsigned key)
{
    int i;
    char defs[512];
    GLuint vs, fs, prog;
    GLint ok = 0;
    Program *p;

    if (curProg && curProg->key == key) return curProg;
    for (i = 0; i < nprograms; i++)
        if (programs[i].key == key) return &programs[i];

    if (nprograms >= MAX_PROGRAMS) {
        /* should never happen; recycle the last slot */
        nprograms = MAX_PROGRAMS - 1;
        glDeleteProgram(programs[nprograms].prog);
    }

    snprintf(defs, sizeof(defs),
             "#define LIGHTING %d\n#define LIGHT0 %d\n#define LIGHT1 %d\n#define COLORMAT %d\n"
             "#define FOG %d\n#define TEX0 %d\n#define GEN0 %d\n#define ENV0 %d\n"
             "#define TEX1 %d\n#define GEN1 %d\n#define ENV1 %d\n",
             !!(key & K_LIGHTING), !!(key & K_LIGHT0), !!(key & K_LIGHT1), !!(key & K_COLORMAT),
             !!(key & K_FOG), (key >> K_TEX0_SHIFT) & 3, (key >> K_GEN0_SHIFT) & 7, !!(key & K_ENV0),
             !!(key & K_TEX1), (key >> K_GEN1_SHIFT) & 7, !!(key & K_ENV1));

    vs = compile_shader(GL_VERTEX_SHADER, defs, vs_body);
    fs = compile_shader(GL_FRAGMENT_SHADER, defs, fs_body);
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, A_POS, "aPos");
    glBindAttribLocation(prog, A_NORMAL, "aNormal");
    glBindAttribLocation(prog, A_COLOR, "aColor");
    glBindAttribLocation(prog, A_TEX0, "aTex0");
    glBindAttribLocation(prog, A_TEX1, "aTex1");
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        fprintf(stderr, "glcompat: program link failed:\n%s\n%s\n", defs, log);
    }

    p = &programs[nprograms++];
    memset(p, 0, sizeof(*p));
    p->key = key;
    p->prog = prog;
    p->uMVP = glGetUniformLocation(prog, "uMVP");
    p->uMV = glGetUniformLocation(prog, "uMV");
    p->uNM = glGetUniformLocation(prog, "uNM");
    p->uTexMat0 = glGetUniformLocation(prog, "uTexMat0");
    p->uTexMat1 = glGetUniformLocation(prog, "uTexMat1");
    p->uLightPos = glGetUniformLocation(prog, "uLightPos");
    p->uLightAmb = glGetUniformLocation(prog, "uLightAmb");
    p->uLightDiff = glGetUniformLocation(prog, "uLightDiff");
    p->uLightSpec = glGetUniformLocation(prog, "uLightSpec");
    p->uSceneAmb = glGetUniformLocation(prog, "uSceneAmb");
    p->uMatAmb = glGetUniformLocation(prog, "uMatAmb");
    p->uMatDiff = glGetUniformLocation(prog, "uMatDiff");
    p->uMatSpec = glGetUniformLocation(prog, "uMatSpec");
    p->uMatEmi = glGetUniformLocation(prog, "uMatEmi");
    p->uShin = glGetUniformLocation(prog, "uShin");
    p->uFog = glGetUniformLocation(prog, "uFog");
    p->uFogColor = glGetUniformLocation(prog, "uFogColor");
    p->uPlanes0 = glGetUniformLocation(prog, "uPlanes0");
    p->uPlanes1 = glGetUniformLocation(prog, "uPlanes1");
    p->uTexMask0 = glGetUniformLocation(prog, "uTexMask0");
    p->uTexMask1 = glGetUniformLocation(prog, "uTexMask1");
    /* serials start "stale" */
    p->serMV = p->serPrj = p->serTex = p->serLight = p->serMat = p->serFog = p->serTexgen = ~0u;

    glUseProgram(prog);
    {
        GLint loc;
        if ((loc = glGetUniformLocation(prog, "uTex0")) >= 0) glUniform1i(loc, 0);
        if ((loc = glGetUniformLocation(prog, "uTex1")) >= 0) glUniform1i(loc, 1);
        if ((loc = glGetUniformLocation(prog, "uCube0")) >= 0) glUniform1i(loc, 2);
    }
    curProg = p;
    return p;
}

/* ====================================================================== */
/*  Texture helpers                                                        */
/* ====================================================================== */

static int phys_unit(GLenum target, int unit)
{
    if (target == GL_TEXTURE_2D) return unit;
    return 2 + unit;   /* cube maps live on units 2/3 */
}

static void real_active(int phys)
{
    if (S.realActiveUnit != phys) {
        glActiveTexture(GL_TEXTURE0 + phys);
        S.realActiveUnit = phys;
    }
}

static int is_cube_target(GLenum t)
{
    return t == GL_TEXTURE_CUBE_MAP || (t >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && t <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z);
}

static void set_tex_format(GLuint id, GLenum fmt)
{
    if (!id) return;
    if (id >= (GLuint)S.capTexFormat) {
        if (!fmt || id > (1u << 20)) return;   /* nothing to clear / bogus id */
        int old = S.capTexFormat;
        GROW(S.texFormat, S.capTexFormat, (size_t)id + 1);
        memset(S.texFormat + old, 0, (S.capTexFormat - old) * sizeof(GLenum));
    }
    S.texFormat[id] = fmt;
}

static void set_tex_base(GLuint id, int level)
{
    if (!id || id > (1u << 20)) return;
    if (id >= (GLuint)S.capTexBase) {
        int old = S.capTexBase;
        if (!level) return;
        GROW(S.texBase, S.capTexBase, (size_t)id + 1);
        memset(S.texBase + old, 0, (S.capTexBase - old));
    }
    S.texBase[id] = (unsigned char)(level < 0 ? 0 : level > 15 ? 15 : level);
}

static int get_tex_base(GLuint id)
{
    if (id && id < (GLuint)S.capTexBase) return S.texBase[id];
    return 0;
}

static GLenum get_tex_format(GLuint id)
{
    if (id && (int)id < S.capTexFormat && S.texFormat[id]) return S.texFormat[id];
    return GL_RGBA;
}

static void tex_mask(GLenum fmt, GLfloat *m)
{
    switch (fmt) {
    case GL_RGB:
    case GL_LUMINANCE: m[0] = m[1] = m[2] = 1.0f; m[3] = 0.0f; break;
    case GL_ALPHA: m[0] = m[1] = m[2] = 0.0f; m[3] = 1.0f; break;
    default: m[0] = m[1] = m[2] = m[3] = 1.0f; break;
    }
}

/* ====================================================================== */
/*  Draw preparation                                                       */
/* ====================================================================== */

static int unit_texmode(int u)
{
    TexUnit *t = &S.unit[u];
    if (t->enabledCube && t->boundCube) return TEXMODE_CUBE;
    if (t->enabled2D && t->bound2D) return TEXMODE_2D;
    return TEXMODE_NONE;
}

static int unit_gen(int u)
{
    TexUnit *t = &S.unit[u];
    if (!t->gen[0] && !t->gen[1]) return GEN_NONE;
    switch (t->genMode[0]) {
    case GL_SPHERE_MAP: return GEN_SPHERE;
    case GL_REFLECTION_MAP: return GEN_REFL;
    case GL_NORMAL_MAP: return GEN_REFL;
    case GL_OBJECT_LINEAR: return GEN_OBJ;
    default: return GEN_EYE;
    }
}

static void update_normal_matrix(void)
{
    if (S.normalDirty) {
        mat_normal(S.mv[S.mvDepth].m, S.normalMat);
        S.normalDirty = 0;
    }
}

static void prepare_program(void)
{
    unsigned key = 0;
    int tm0 = unit_texmode(0), tm1 = unit_texmode(1);
    Program *p;

    if (S.lighting) {
        key |= K_LIGHTING;
        if (S.light[0].enabled) key |= K_LIGHT0;
        if (S.light[1].enabled) key |= K_LIGHT1;
        if (S.colorMaterial) key |= K_COLORMAT;
    }
    if (S.fog) key |= K_FOG;
    if (tm0) {
        key |= (unsigned)tm0 << K_TEX0_SHIFT;
        key |= (unsigned)unit_gen(0) << K_GEN0_SHIFT;
        if (S.unit[0].env == GL_REPLACE) key |= K_ENV0;
    }
    if (tm1 == TEXMODE_2D) {
        key |= K_TEX1;
        key |= (unsigned)unit_gen(1) << K_GEN1_SHIFT;
        if (S.unit[1].env == GL_REPLACE) key |= K_ENV1;
    }

    p = get_program(key);
    if (curProg != p) {
        glUseProgram(p->prog);
        curProg = p;
    } else if (!p->used) {
        glUseProgram(p->prog);
    }
    p->used = 1;

    if (p->serMV != S.serMV || p->serPrj != S.serPrj) {
        GLfloat mvp[16];
        mat_mul(mvp, S.prj[S.prjDepth].m, S.mv[S.mvDepth].m);
        glUniformMatrix4fv(p->uMVP, 1, GL_FALSE, mvp);
        if (p->serMV != S.serMV) {
            if (p->uMV >= 0) glUniformMatrix4fv(p->uMV, 1, GL_FALSE, S.mv[S.mvDepth].m);
            if (p->uNM >= 0) {
                update_normal_matrix();
                glUniformMatrix3fv(p->uNM, 1, GL_FALSE, S.normalMat);
            }
        }
        p->serMV = S.serMV;
        p->serPrj = S.serPrj;
    }
    if (p->serTex != S.serTex) {
        if (p->uTexMat0 >= 0) glUniformMatrix4fv(p->uTexMat0, 1, GL_FALSE, S.unit[0].stack[S.unit[0].depth].m);
        if (p->uTexMat1 >= 0) glUniformMatrix4fv(p->uTexMat1, 1, GL_FALSE, S.unit[1].stack[S.unit[1].depth].m);
        p->serTex = S.serTex;
    }
    if ((key & K_LIGHTING) && p->serLight != S.serLight) {
        GLfloat v[8];
        int i;
        for (i = 0; i < 2; i++) memcpy(v + 4 * i, S.light[i].pos, 16);
        glUniform4fv(p->uLightPos, 2, v);
        for (i = 0; i < 2; i++) memcpy(v + 4 * i, S.light[i].amb, 16);
        glUniform4fv(p->uLightAmb, 2, v);
        for (i = 0; i < 2; i++) memcpy(v + 4 * i, S.light[i].diff, 16);
        glUniform4fv(p->uLightDiff, 2, v);
        for (i = 0; i < 2; i++) memcpy(v + 4 * i, S.light[i].spec, 16);
        glUniform4fv(p->uLightSpec, 2, v);
        glUniform4fv(p->uSceneAmb, 1, S.sceneAmb);
        p->serLight = S.serLight;
    }
    if ((key & K_LIGHTING) && p->serMat != S.serMat) {
        if (p->uMatAmb >= 0) glUniform4fv(p->uMatAmb, 1, S.mat.amb);
        if (p->uMatDiff >= 0) glUniform4fv(p->uMatDiff, 1, S.mat.diff);
        glUniform4fv(p->uMatSpec, 1, S.mat.spec);
        glUniform4fv(p->uMatEmi, 1, S.mat.emi);
        glUniform1f(p->uShin, S.mat.shin);
        p->serMat = S.serMat;
    }
    if ((key & K_FOG) && p->serFog != S.serFog) {
        GLfloat d = S.fogEnd - S.fogStart;
        GLfloat f[2];
        f[0] = S.fogEnd;
        f[1] = (fabsf(d) > 1e-6f) ? 1.0f / d : 1e6f;
        glUniform2fv(p->uFog, 1, f);
        glUniform4fv(p->uFogColor, 1, S.fogColor);
        p->serFog = S.serFog;
    }
    if (p->serTexgen != S.serTexgen) {
        GLfloat pl[8];
        int u;
        for (u = 0; u < 2; u++) {
            GLint loc = u ? p->uPlanes1 : p->uPlanes0;
            if (loc < 0) continue;
            if (unit_gen(u) == GEN_OBJ) {
                memcpy(pl, S.unit[u].objPlane[0], 16);
                memcpy(pl + 4, S.unit[u].objPlane[1], 16);
            } else {
                memcpy(pl, S.unit[u].eyePlane[0], 16);
                memcpy(pl + 4, S.unit[u].eyePlane[1], 16);
            }
            glUniform4fv(loc, 2, pl);
        }
        p->serTexgen = S.serTexgen;
    }
    /* texture masks depend on the bound textures: cheap, upload always */
    if (p->uTexMask0 >= 0) {
        GLfloat m[4];
        tex_mask(get_tex_format(tm0 == TEXMODE_CUBE ? S.unit[0].boundCube : S.unit[0].bound2D), m);
        glUniform4fv(p->uTexMask0, 1, m);
    }
    if (p->uTexMask1 >= 0) {
        GLfloat m[4];
        tex_mask(get_tex_format(S.unit[1].bound2D), m);
        glUniform4fv(p->uTexMask1, 1, m);
    }
    (void)curTexMask;
}

static void real_bind_array_buffer(GLuint b)
{
    if (S.realArrayBuf != b) {
        glBindBuffer(GL_ARRAY_BUFFER, b);
        S.realArrayBuf = b;
    }
}

static void real_bind_elem_buffer(GLuint b)
{
    if (S.realElemBuf != b) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b);
        S.realElemBuf = b;
    }
}

static void attrib_enable(int a, int on)
{
    if (S.realAttribEnabled[a] != on) {
        if (on) glEnableVertexAttribArray(a);
        else glDisableVertexAttribArray(a);
        S.realAttribEnabled[a] = on;
    }
}

static void set_current_attrib(int a)
{
    attrib_enable(a, 0);
    switch (a) {
    case A_NORMAL: glVertexAttrib3fv(A_NORMAL, S.cur.normal); break;
    case A_COLOR: glVertexAttrib4fv(A_COLOR, S.cur.color); break;
    case A_TEX0: glVertexAttrib4fv(A_TEX0, S.cur.tex); break;
    case A_TEX1: glVertexAttrib4f(A_TEX1, 0.0f, 0.0f, 0.0f, 1.0f); break;
    default: break;
    }
}

/* ====================================================================== */
/*  Vertex source helpers                                                  */
/* ====================================================================== */

static GLsizei type_size(GLenum t)
{
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: case GL_FIXED: return 4;
    case GL_DOUBLE: return 8;
    default: return 4;
    }
}

static const void *resolve_ptr(GLuint buffer, const void *ptr)
{
    if (buffer) {
        if ((int)buffer < S.nbufs && S.bufs[buffer].data)
            return (const char *)S.bufs[buffer].data + (size_t)ptr;
        return NULL;
    }
    return ptr;
}

static void build_sources(Src *src)
{
    static const int map[A_COUNT] = { A_POS, A_NORMAL, A_COLOR, A_TEX0, A_TEX1 };
    int i;
    for (i = 0; i < A_COUNT; i++) {
        ClientArray *ca = &S.arr[map[i]];
        Src *s = &src[i];
        memset(s, 0, sizeof(*s));
        if (!ca->enabled) continue;
        s->ptr = resolve_ptr(ca->buffer, ca->ptr);
        if (!s->ptr) continue;
        s->present = 1;
        s->size = (i == A_NORMAL) ? 3 : ca->size;
        s->type = ca->type;
        s->stride = ca->stride ? ca->stride : s->size * type_size(ca->type);
        s->normalized = (i == A_NORMAL || i == A_COLOR) && ca->type != GL_FLOAT && ca->type != GL_DOUBLE;
    }
}

static GLfloat norm_val(GLenum type, double v)
{
    switch (type) {
    case GL_BYTE: return (GLfloat)((2.0 * v + 1.0) / 255.0);
    case GL_UNSIGNED_BYTE: return (GLfloat)(v / 255.0);
    case GL_SHORT: return (GLfloat)((2.0 * v + 1.0) / 65535.0);
    case GL_UNSIGNED_SHORT: return (GLfloat)(v / 65535.0);
    case GL_INT: return (GLfloat)((2.0 * v + 1.0) / 4294967295.0);
    case GL_UNSIGNED_INT: return (GLfloat)(v / 4294967295.0);
    default: return (GLfloat)v;
    }
}

static void read_attr(const Src *s, GLuint index, GLfloat *out, int n)
{
    const char *p = (const char *)s->ptr + (size_t)index * s->stride;
    int i;
    for (i = 0; i < n; i++) {
        double v = 0.0;
        if (i < s->size) {
            switch (s->type) {
            case GL_FLOAT: v = ((const GLfloat *)p)[i]; break;
            case GL_DOUBLE: v = ((const double *)p)[i]; break;
            case GL_SHORT: v = ((const GLshort *)p)[i]; break;
            case GL_UNSIGNED_SHORT: v = ((const GLushort *)p)[i]; break;
            case GL_BYTE: v = ((const GLbyte *)p)[i]; break;
            case GL_UNSIGNED_BYTE: v = ((const GLubyte *)p)[i]; break;
            case GL_INT: v = ((const GLint *)p)[i]; break;
            case GL_UNSIGNED_INT: v = ((const GLuint *)p)[i]; break;
            default: break;
            }
            out[i] = s->normalized ? norm_val(s->type, v) : (GLfloat)v;
        } else {
            out[i] = (i == 3) ? 1.0f : 0.0f;
        }
    }
}

static GLuint get_index(GLenum type, const void *indices, int i)
{
    if (!indices) return (GLuint)i;
    switch (type) {
    case GL_UNSIGNED_BYTE: return ((const GLubyte *)indices)[i];
    case GL_UNSIGNED_SHORT: return ((const GLushort *)indices)[i];
    default: return ((const GLuint *)indices)[i];
    }
}

/* Convert any primitive into a triangle list or line list of source indices.
   Returns number of indices written to *out (allocated). prim gets PRIM_TRIS
   or PRIM_LINES, -1 if unsupported. */
static int to_prim_list(GLenum mode, int count, GLint first, GLenum itype, const void *indices,
                        GLuint **out, int *prim)
{
    static GLuint *buf;
    static int cap;
    int n = 0, k;
#define IDX(i) (get_index(itype, indices, (i)) + (GLuint)first)

    switch (mode) {
    case GL_TRIANGLES:
        *prim = PRIM_TRIS;
        count -= count % 3;
        GROW(buf, cap, count);
        for (k = 0; k < count; k++) buf[n++] = IDX(k);
        break;
    case GL_TRIANGLE_STRIP:
        *prim = PRIM_TRIS;
        GROW(buf, cap, count > 2 ? (count - 2) * 3 : 1);
        for (k = 0; k + 2 < count; k++) {
            if (k & 1) { buf[n++] = IDX(k + 1); buf[n++] = IDX(k); }
            else { buf[n++] = IDX(k); buf[n++] = IDX(k + 1); }
            buf[n++] = IDX(k + 2);
        }
        break;
    case GL_TRIANGLE_FAN:
    case GL_POLYGON:
        *prim = PRIM_TRIS;
        GROW(buf, cap, count > 2 ? (count - 2) * 3 : 1);
        for (k = 1; k + 1 < count; k++) {
            buf[n++] = IDX(0); buf[n++] = IDX(k); buf[n++] = IDX(k + 1);
        }
        break;
    case GL_QUADS:
        *prim = PRIM_TRIS;
        GROW(buf, cap, (count / 4) * 6 + 1);
        for (k = 0; k + 3 < count; k += 4) {
            buf[n++] = IDX(k); buf[n++] = IDX(k + 1); buf[n++] = IDX(k + 2);
            buf[n++] = IDX(k); buf[n++] = IDX(k + 2); buf[n++] = IDX(k + 3);
        }
        break;
    case GL_QUAD_STRIP:
        *prim = PRIM_TRIS;
        GROW(buf, cap, count * 3 + 1);
        for (k = 0; k + 3 < count; k += 2) {
            buf[n++] = IDX(k); buf[n++] = IDX(k + 1); buf[n++] = IDX(k + 3);
            buf[n++] = IDX(k); buf[n++] = IDX(k + 3); buf[n++] = IDX(k + 2);
        }
        break;
    case GL_LINES:
        *prim = PRIM_LINES;
        count -= count % 2;
        GROW(buf, cap, count + 1);
        for (k = 0; k < count; k++) buf[n++] = IDX(k);
        break;
    case GL_LINE_STRIP:
    case GL_LINE_LOOP:
        *prim = PRIM_LINES;
        GROW(buf, cap, count * 2 + 2);
        for (k = 0; k + 1 < count; k++) { buf[n++] = IDX(k); buf[n++] = IDX(k + 1); }
        if (mode == GL_LINE_LOOP && count > 2) { buf[n++] = IDX(count - 1); buf[n++] = IDX(0); }
        break;
    default:
        *prim = -1;
        return 0;
    }
#undef IDX
    *out = buf;
    return n;
}

/* triangle list -> line list (wireframe for glPolygonMode GL_LINE) */
static int tris_to_lines(const GLuint *tri, int n, GLuint **out)
{
    static GLuint *buf;
    static int cap;
    int k, m = 0;
    GROW(buf, cap, (n / 3) * 6 + 1);
    for (k = 0; k + 2 < n; k += 3) {
        buf[m++] = tri[k]; buf[m++] = tri[k + 1];
        buf[m++] = tri[k + 1]; buf[m++] = tri[k + 2];
        buf[m++] = tri[k + 2]; buf[m++] = tri[k];
    }
    *out = buf;
    return m;
}

/* ====================================================================== */
/*  Immediate (non display list) drawing                                   */
/* ====================================================================== */

static int native_type(GLenum t)
{
    return t == GL_FLOAT || t == GL_SHORT || t == GL_UNSIGNED_SHORT || t == GL_BYTE || t == GL_UNSIGNED_BYTE;
}

static void bind_sources(const Src *src, GLuint lo, GLuint hi)
{
    static GLfloat *conv[A_COUNT];
    static int convCap[A_COUNT];
    int a;

    real_bind_array_buffer(0);
    for (a = 0; a < A_COUNT; a++) {
        const Src *s = &src[a];
        if (!s->present) {
            set_current_attrib(a);
            continue;
        }
        attrib_enable(a, 1);
        if (native_type(s->type)) {
            glVertexAttribPointer(a, s->size, s->type, s->normalized, s->stride, s->ptr);
        } else {
            /* convert unsupported types (GL_INT, GL_DOUBLE...) to float */
            GLuint i;
            int n = s->size;
            GROW(conv[a], convCap[a], (size_t)(hi + 1) * n);
            for (i = lo; i <= hi; i++) read_attr(s, i, conv[a] + (size_t)i * n, n);
            glVertexAttribPointer(a, n, GL_FLOAT, GL_FALSE, 0, conv[a]);
        }
    }
}

static int polygon_line_mode(void)
{
    /* with back face culling only the front mode matters */
    return S.polyFront == GL_LINE;
}

static int is_tri_mode(GLenum m)
{
    return m == GL_TRIANGLES || m == GL_TRIANGLE_STRIP || m == GL_TRIANGLE_FAN || m == GL_QUADS ||
           m == GL_QUAD_STRIP || m == GL_POLYGON;
}

static void draw_index_list(GLenum glmode, const GLuint *idx, int n, GLuint maxIdx)
{
    static GLushort *s16;
    static int cap16;
    int k;
    if (n <= 0) return;
    real_bind_elem_buffer(0);
    if (maxIdx < 65536) {
        GROW(s16, cap16, n);
        for (k = 0; k < n; k++) s16[k] = (GLushort)idx[k];
        glDrawElements(glmode, n, GL_UNSIGNED_SHORT, s16);
    } else if (S.extUint) {
        glDrawElements(glmode, n, GL_UNSIGNED_INT, idx);
    } else {
        fprintf(stderr, "glcompat: index range too large (%u)\n", maxIdx);
    }
}

static void immediate_draw(GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices,
                           const Src *src)
{
    GLuint lo = 0, hi = 0;
    int k;

    if (count <= 0 || !src[A_POS].present) return;

    if (indices) {
        lo = 0xFFFFFFFFu;
        for (k = 0; k < count; k++) {
            GLuint v = get_index(itype, indices, k);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
    } else {
        lo = (GLuint)first;
        hi = (GLuint)(first + count - 1);
    }

    prepare_program();
    bind_sources(src, lo, hi);

    if (mode == GL_POINTS) {
        if (indices) return;
        glDrawArrays(GL_POINTS, first, count);
        return;
    }

    if ((is_tri_mode(mode) && polygon_line_mode()) || mode == GL_QUADS || mode == GL_QUAD_STRIP ||
        mode == GL_POLYGON || (indices && itype == GL_UNSIGNED_INT && (!S.extUint || hi < 65536))) {
        GLuint *list;
        int prim;
        int n = to_prim_list(mode, count, indices ? 0 : first, itype, indices, &list, &prim);
        if (prim < 0) return;
        if (prim == PRIM_TRIS && polygon_line_mode()) {
            n = tris_to_lines(list, n, &list);
            prim = PRIM_LINES;
        }
        draw_index_list(prim == PRIM_TRIS ? GL_TRIANGLES : GL_LINES, list, n, hi);
        return;
    }

    if (indices) {
        real_bind_elem_buffer(0);
        glDrawElements(mode, count, itype, indices);
    } else {
        glDrawArrays(mode, first, count);
    }
}

/* ====================================================================== */
/*  Display list capture                                                   */
/* ====================================================================== */

static Batch *batch_for(int layout, int prim, int nverts)
{
    List *l = S.compiling;
    Batch *b;
    Cmd *c;
    if (l->ncmds > 0) {
        c = &l->cmds[l->ncmds - 1];
        if (c->op == OP_BATCH && c->batch->layout == layout && c->batch->prim == prim &&
            c->batch->vcount + nverts <= 65535)
            return c->batch;
    }
    c = rec(OP_BATCH);
    b = calloc(1, sizeof(Batch));
    if (!b) abort();
    b->layout = layout;
    b->prim = prim;
    c->batch = b;
    return b;
}

static void batch_add_vertex(Batch *b, const Src *src, GLuint i)
{
    int stride = layout_floats(b->layout);
    GLfloat *v, tmp[4];
    GROW(b->vdata, b->vcap, (size_t)(b->vcount + 1) * stride);
    v = b->vdata + (size_t)b->vcount * stride;
    read_attr(&src[A_POS], i, tmp, 3);
    v[0] = tmp[0]; v[1] = tmp[1]; v[2] = tmp[2]; v += 3;
    if (b->layout & LAYOUT_NORMAL) { read_attr(&src[A_NORMAL], i, v, 3); v += 3; }
    if (b->layout & LAYOUT_COLOR) {
        read_attr(&src[A_COLOR], i, v, 4);
        if (src[A_COLOR].size < 4) v[3] = 1.0f;
        v += 4;
    }
    if (b->layout & LAYOUT_TEX0) { read_attr(&src[A_TEX0], i, v, 2); v += 2; }
    if (b->layout & LAYOUT_TEX1) { read_attr(&src[A_TEX1], i, v, 2); v += 2; }
    b->vcount++;
}

static void capture_draw(GLenum mode, GLint first, GLsizei count, GLenum itype, const void *indices,
                         const Src *src)
{
    GLuint *list;
    int prim, n, k, layout = 0;
    GLuint lo = 0xFFFFFFFFu, hi = 0;
    Batch *b;

    if (count <= 0 || !src[A_POS].present) return;
    n = to_prim_list(mode, count, indices ? 0 : first, itype, indices, &list, &prim);
    if (prim < 0 || n == 0) return;

    if (src[A_NORMAL].present) layout |= LAYOUT_NORMAL;
    if (src[A_COLOR].present) layout |= LAYOUT_COLOR;
    if (src[A_TEX0].present) layout |= LAYOUT_TEX0;
    if (src[A_TEX1].present) layout |= LAYOUT_TEX1;

    for (k = 0; k < n; k++) {
        if (list[k] < lo) lo = list[k];
        if (list[k] > hi) hi = list[k];
    }

    if (hi - lo + 1 <= 60000) {
        GLuint base;
        GLuint i;
        b = batch_for(layout, prim, (int)(hi - lo + 1));
        base = (GLuint)b->vcount;
        for (i = lo; i <= hi; i++) batch_add_vertex(b, src, i);
        GROW(b->idx, b->icap, b->icount + n);
        for (k = 0; k < n; k++) b->idx[b->icount++] = (GLushort)(list[k] - lo + base);
    } else {
        /* huge index range: de-index, primitive by primitive */
        int per = (prim == PRIM_TRIS) ? 3 : 2;
        for (k = 0; k + per <= n; k += per) {
            int j;
            b = batch_for(layout, prim, per);
            GROW(b->idx, b->icap, b->icount + per);
            for (j = 0; j < per; j++) {
                b->idx[b->icount++] = (GLushort)b->vcount;
                batch_add_vertex(b, src, list[k + j]);
            }
        }
    }
}

static void batch_finalize(Batch *b)
{
    int stride = layout_floats(b->layout) * (int)sizeof(GLfloat);
    if (b->finalized) return;
    glGenBuffers(1, &b->vbo);
    glGenBuffers(1, &b->ibo);
    real_bind_array_buffer(b->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)b->vcount * stride, b->vdata, GL_STATIC_DRAW);
    real_bind_elem_buffer(b->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)b->icount * sizeof(GLushort), b->idx, GL_STATIC_DRAW);
    real_bind_array_buffer(0);
    real_bind_elem_buffer(0);
    free(b->vdata);
    b->vdata = NULL;
    b->vcap = 0;
    if (b->prim == PRIM_LINES) {
        free(b->idx);
        b->idx = NULL;
        b->icap = 0;
    }
    b->finalized = 1;
}

static void batch_free(Batch *b)
{
    if (!b) return;
    if (b->vbo) glDeleteBuffers(1, &b->vbo);
    if (b->ibo) glDeleteBuffers(1, &b->ibo);
    if (b->lineIbo) glDeleteBuffers(1, &b->lineIbo);
    if (S.realArrayBuf == b->vbo) S.realArrayBuf = 0;
    if (S.realElemBuf == b->ibo || S.realElemBuf == b->lineIbo) S.realElemBuf = 0;
    free(b->vdata);
    free(b->idx);
    free(b);
}

static void batch_draw(Batch *b)
{
    int stride = layout_floats(b->layout) * (int)sizeof(GLfloat);
    size_t off = 3 * sizeof(GLfloat);
    GLenum mode = b->prim == PRIM_TRIS ? GL_TRIANGLES : GL_LINES;
    GLuint ibo = b->ibo;
    int count = b->icount;

    if (!b->finalized) batch_finalize(b);
    if (count <= 0) return;

    if (b->prim == PRIM_TRIS && polygon_line_mode()) {
        if (!b->lineIbo) {
            GLushort *lines = malloc((size_t)(b->icount / 3) * 6 * sizeof(GLushort) + 2);
            int k, m = 0;
            if (!lines) return;
            for (k = 0; k + 2 < b->icount; k += 3) {
                lines[m++] = b->idx[k]; lines[m++] = b->idx[k + 1];
                lines[m++] = b->idx[k + 1]; lines[m++] = b->idx[k + 2];
                lines[m++] = b->idx[k + 2]; lines[m++] = b->idx[k];
            }
            glGenBuffers(1, &b->lineIbo);
            real_bind_elem_buffer(b->lineIbo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)m * sizeof(GLushort), lines, GL_STATIC_DRAW);
            b->lineCount = m;
            free(lines);
        }
        ibo = b->lineIbo;
        count = b->lineCount;
        mode = GL_LINES;
    }

    prepare_program();
    real_bind_array_buffer(b->vbo);
    attrib_enable(A_POS, 1);
    glVertexAttribPointer(A_POS, 3, GL_FLOAT, GL_FALSE, stride, (const void *)0);
    if (b->layout & LAYOUT_NORMAL) {
        attrib_enable(A_NORMAL, 1);
        glVertexAttribPointer(A_NORMAL, 3, GL_FLOAT, GL_FALSE, stride, (const void *)off);
        off += 3 * sizeof(GLfloat);
    } else set_current_attrib(A_NORMAL);
    if (b->layout & LAYOUT_COLOR) {
        attrib_enable(A_COLOR, 1);
        glVertexAttribPointer(A_COLOR, 4, GL_FLOAT, GL_FALSE, stride, (const void *)off);
        off += 4 * sizeof(GLfloat);
    } else set_current_attrib(A_COLOR);
    if (b->layout & LAYOUT_TEX0) {
        attrib_enable(A_TEX0, 1);
        glVertexAttribPointer(A_TEX0, 2, GL_FLOAT, GL_FALSE, stride, (const void *)off);
        off += 2 * sizeof(GLfloat);
    } else set_current_attrib(A_TEX0);
    if (b->layout & LAYOUT_TEX1) {
        attrib_enable(A_TEX1, 1);
        glVertexAttribPointer(A_TEX1, 2, GL_FLOAT, GL_FALSE, stride, (const void *)off);
    } else set_current_attrib(A_TEX1);

    real_bind_elem_buffer(ibo);
    glDrawElements(mode, count, GL_UNSIGNED_SHORT, (const void *)0);
}

/* ====================================================================== */
/*  Init                                                                   */
/* ====================================================================== */

static void set4(GLfloat *d, GLfloat a, GLfloat b, GLfloat c, GLfloat e)
{
    d[0] = a; d[1] = b; d[2] = c; d[3] = e;
}

void fgl_Init(void)
{
    const char *ext;
    int u;

    memset(&S, 0, sizeof(S));
    S.inited = 1;
    S.matrixMode = GL_MODELVIEW;
    mat_identity(S.mv[0].m);
    mat_identity(S.prj[0].m);
    S.normalDirty = 1;
    for (u = 0; u < 2; u++) {
        TexUnit *t = &S.unit[u];
        t->env = GL_MODULATE;
        t->genMode[0] = t->genMode[1] = t->genMode[2] = t->genMode[3] = GL_EYE_LINEAR;
        set4(t->objPlane[0], 1, 0, 0, 0);
        set4(t->objPlane[1], 0, 1, 0, 0);
        set4(t->eyePlane[0], 1, 0, 0, 0);
        set4(t->eyePlane[1], 0, 1, 0, 0);
        mat_identity(t->stack[0].m);
    }
    set4(S.light[0].diff, 1, 1, 1, 1);
    set4(S.light[0].spec, 1, 1, 1, 1);
    set4(S.light[1].diff, 0, 0, 0, 1);
    set4(S.light[1].spec, 0, 0, 0, 1);
    set4(S.light[0].amb, 0, 0, 0, 1);
    set4(S.light[1].amb, 0, 0, 0, 1);
    set4(S.light[0].pos, 0, 0, 1, 0);
    set4(S.light[1].pos, 0, 0, 1, 0);
    set4(S.sceneAmb, 0.2f, 0.2f, 0.2f, 1);
    set4(S.mat.amb, 0.2f, 0.2f, 0.2f, 1);
    set4(S.mat.diff, 0.8f, 0.8f, 0.8f, 1);
    set4(S.mat.spec, 0, 0, 0, 1);
    set4(S.mat.emi, 0, 0, 0, 1);
    S.colorMaterialMode = GL_AMBIENT_AND_DIFFUSE;
    set4(S.cur.color, 1, 1, 1, 1);
    S.cur.normal[2] = 1.0f;
    set4(S.cur.tex, 0, 0, 0, 1);
    S.fogMode = 0x0800; /* GL_EXP */
    S.fogEnd = 1.0f;
    S.fogDensity = 1.0f;
    S.polyFront = S.polyBack = GL_FILL;
    S.nextList = 1;
    S.realActiveUnit = -1;
    S.nbufs = 1; /* buffer id 0 is reserved */
    GROW(S.bufs, S.capbufs, 16);
    memset(S.bufs, 0, S.capbufs * sizeof(ShadowBuf));

    glGetIntegerv(GL_VIEWPORT, S.viewport);
    glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, S.lineWidthRange);
    if (S.lineWidthRange[1] < 1.0f) S.lineWidthRange[1] = 1.0f;

    ext = (const char *)glGetString(GL_EXTENSIONS);
    if (!ext) ext = "";
    S.extUint = strstr(ext, "GL_OES_element_index_uint") != NULL;
    S.extAniso = strstr(ext, "GL_EXT_texture_filter_anisotropic") != NULL;
    snprintf(S.extString, sizeof(S.extString), "GL_ARB_texture_cube_map GL_ARB_multitexture%s",
             S.extAniso ? " GL_EXT_texture_filter_anisotropic" : "");

    fprintf(stderr, "glcompat: GLES2 renderer: %s (%s)\n", (const char *)glGetString(GL_RENDERER),
            (const char *)glGetString(GL_VERSION));

    S.serMV = S.serPrj = S.serTex = S.serLight = S.serMat = S.serFog = S.serTexgen = 1;
    glDisable(GL_DITHER);
}

void fgl_Shutdown(void)
{
    int i;
    for (i = 0; i < nprograms; i++) glDeleteProgram(programs[i].prog);
    nprograms = 0;
    curProg = NULL;
}

/* ====================================================================== */
/*  Enable / disable                                                       */
/* ====================================================================== */

static void color_material_track(void)
{
    if (!S.colorMaterial) return;
    if (S.colorMaterialMode == GL_AMBIENT_AND_DIFFUSE || S.colorMaterialMode == GL_AMBIENT)
        memcpy(S.mat.amb, S.cur.color, 16);
    if (S.colorMaterialMode == GL_AMBIENT_AND_DIFFUSE || S.colorMaterialMode == GL_DIFFUSE)
        memcpy(S.mat.diff, S.cur.color, 16);
    if (S.colorMaterialMode == GL_SPECULAR) memcpy(S.mat.spec, S.cur.color, 16);
    if (S.colorMaterialMode == GL_EMISSION) memcpy(S.mat.emi, S.cur.color, 16);
    S.serMat++;
}

static void set_cap(GLenum cap, int on)
{
    TexUnit *t = &S.unit[S.activeUnit];
    switch (cap) {
    case GL_LIGHTING: S.lighting = on; break;
    case GL_LIGHT0: S.light[0].enabled = on; break;
    case GL_LIGHT1: S.light[1].enabled = on; break;
    case GL_COLOR_MATERIAL: S.colorMaterial = on; if (on) color_material_track(); break;
    case GL_FOG: S.fog = on; break;
    case GL_NORMALIZE: S.normalize = on; break;
    case GL_TEXTURE_2D: t->enabled2D = on; break;
    case GL_TEXTURE_CUBE_MAP: t->enabledCube = on; break;
    case GL_TEXTURE_GEN_S: t->gen[0] = on; break;
    case GL_TEXTURE_GEN_T: t->gen[1] = on; break;
    case GL_TEXTURE_GEN_R: t->gen[2] = on; break;
    case GL_TEXTURE_GEN_Q: t->gen[3] = on; break;
    case GL_BLEND: case GL_DEPTH_TEST: case GL_CULL_FACE: case GL_POLYGON_OFFSET_FILL:
    case GL_DITHER: case GL_SCISSOR_TEST: case GL_STENCIL_TEST: case GL_SAMPLE_ALPHA_TO_COVERAGE:
        if (on) glEnable(cap); else glDisable(cap);
        break;
    default:
        /* GL_LINE_SMOOTH, GL_LINE_STIPPLE, GL_MULTISAMPLE ... : ignored */
        break;
    }
}

void fgl_Enable(GLenum cap)
{
    if (S.compiling) { Cmd *c = rec(OP_ENABLE); c->e[0] = cap; if (RECORD_ONLY()) return; }
    set_cap(cap, 1);
}

void fgl_Disable(GLenum cap)
{
    if (S.compiling) { Cmd *c = rec(OP_DISABLE); c->e[0] = cap; if (RECORD_ONLY()) return; }
    set_cap(cap, 0);
}

GLboolean fgl_IsEnabled(GLenum cap)
{
    TexUnit *t = &S.unit[S.activeUnit];
    switch (cap) {
    case GL_LIGHTING: return (GLboolean)S.lighting;
    case GL_LIGHT0: return (GLboolean)S.light[0].enabled;
    case GL_LIGHT1: return (GLboolean)S.light[1].enabled;
    case GL_COLOR_MATERIAL: return (GLboolean)S.colorMaterial;
    case GL_FOG: return (GLboolean)S.fog;
    case GL_TEXTURE_2D: return (GLboolean)t->enabled2D;
    case GL_TEXTURE_CUBE_MAP: return (GLboolean)t->enabledCube;
    case GL_TEXTURE_GEN_S: return (GLboolean)t->gen[0];
    case GL_TEXTURE_GEN_T: return (GLboolean)t->gen[1];
    case GL_BLEND: case GL_DEPTH_TEST: case GL_CULL_FACE: case GL_POLYGON_OFFSET_FILL:
        return glIsEnabled(cap);
    default: return GL_FALSE;
    }
}

/* ====================================================================== */
/*  Client arrays                                                          */
/* ====================================================================== */

static ClientArray *client_array(GLenum array)
{
    switch (array) {
    case GL_VERTEX_ARRAY: return &S.arr[A_POS];
    case GL_NORMAL_ARRAY: return &S.arr[A_NORMAL];
    case GL_COLOR_ARRAY: return &S.arr[A_COLOR];
    case GL_TEXTURE_COORD_ARRAY: return &S.arr[S.clientUnit ? A_TEX1 : A_TEX0];
    default: return NULL;
    }
}

void fgl_EnableClientState(GLenum array)
{
    ClientArray *a = client_array(array);
    if (a) a->enabled = 1;
}

void fgl_DisableClientState(GLenum array)
{
    ClientArray *a = client_array(array);
    if (a) a->enabled = 0;
}

void fgl_ClientActiveTexture(GLenum unit)
{
    S.clientUnit = (unit - GL_TEXTURE0) ? 1 : 0;
}

static void set_array(int a, GLint size, GLenum type, GLsizei stride, const void *ptr)
{
    S.arr[a].size = size;
    S.arr[a].type = type;
    S.arr[a].stride = stride;
    S.arr[a].ptr = ptr;
    S.arr[a].buffer = S.boundArrayBuf;
}

void fgl_VertexPointer(GLint size, GLenum type, GLsizei stride, const void *ptr) { set_array(A_POS, size, type, stride, ptr); }
void fgl_NormalPointer(GLenum type, GLsizei stride, const void *ptr) { set_array(A_NORMAL, 3, type, stride, ptr); }
void fgl_ColorPointer(GLint size, GLenum type, GLsizei stride, const void *ptr) { set_array(A_COLOR, size, type, stride, ptr); }
void fgl_TexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *ptr)
{
    set_array(S.clientUnit ? A_TEX1 : A_TEX0, size, type, stride, ptr);
}

void fgl_DrawArrays(GLenum mode, GLint first, GLsizei count)
{
    Src src[A_COUNT];
    build_sources(src);
    if (S.compiling) {
        capture_draw(mode, first, count, GL_UNSIGNED_INT, NULL, src);
        if (RECORD_ONLY()) return;
    }
    immediate_draw(mode, first, count, GL_UNSIGNED_INT, NULL, src);
}

void fgl_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
    Src src[A_COUNT];
    const void *idx = resolve_ptr(S.boundElemBuf, indices);
    if (!idx) return;
    build_sources(src);
    if (S.compiling) {
        capture_draw(mode, 0, count, type, idx, src);
        if (RECORD_ONLY()) return;
    }
    immediate_draw(mode, 0, count, type, idx, src);
}

/* --- shadowed buffer objects --- */

void fgl_GenBuffers(GLsizei n, GLuint *buffers)
{
    int i;
    for (i = 0; i < n; i++) {
        GROW(S.bufs, S.capbufs, S.nbufs + 1);
        memset(&S.bufs[S.nbufs], 0, sizeof(ShadowBuf));
        S.bufs[S.nbufs].used = 1;
        buffers[i] = (GLuint)S.nbufs++;
    }
}

void fgl_DeleteBuffers(GLsizei n, const GLuint *buffers)
{
    int i;
    for (i = 0; i < n; i++) {
        GLuint b = buffers[i];
        if (b && (int)b < S.nbufs) {
            free(S.bufs[b].data);
            memset(&S.bufs[b], 0, sizeof(ShadowBuf));
        }
        if (S.boundArrayBuf == b) S.boundArrayBuf = 0;
        if (S.boundElemBuf == b) S.boundElemBuf = 0;
    }
}

void fgl_BindBuffer(GLenum target, GLuint buffer)
{
    if (target == GL_ARRAY_BUFFER) S.boundArrayBuf = buffer;
    else if (target == GL_ELEMENT_ARRAY_BUFFER) S.boundElemBuf = buffer;
}

void fgl_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage)
{
    GLuint b = (target == GL_ARRAY_BUFFER) ? S.boundArrayBuf : S.boundElemBuf;
    (void)usage;
    if (!b || (int)b >= S.nbufs) return;
    free(S.bufs[b].data);
    S.bufs[b].data = malloc(size ? (size_t)size : 1);
    if (!S.bufs[b].data) abort();
    if (data) memcpy(S.bufs[b].data, data, (size_t)size);
    else memset(S.bufs[b].data, 0, (size_t)size);
    S.bufs[b].size = size;
}

/* ====================================================================== */
/*  Immediate mode                                                         */
/* ====================================================================== */

void fgl_Begin(GLenum mode)
{
    S.inBegin = 1;
    S.beginMode = mode;
    S.immCount = 0;
    S.immLayout = 0;
}

void fgl_End(void)
{
    Src src[A_COUNT];
    int stride = IMM_STRIDE * (int)sizeof(GLfloat);
    S.inBegin = 0;
    if (!S.immCount) return;
    memset(src, 0, sizeof(src));
    src[A_POS].present = 1; src[A_POS].ptr = S.imm; src[A_POS].size = 4;
    src[A_POS].type = GL_FLOAT; src[A_POS].stride = stride;
    if (S.immLayout & LAYOUT_NORMAL) {
        src[A_NORMAL].present = 1; src[A_NORMAL].ptr = S.imm + 4; src[A_NORMAL].size = 3;
        src[A_NORMAL].type = GL_FLOAT; src[A_NORMAL].stride = stride;
    }
    if (S.immLayout & LAYOUT_COLOR) {
        src[A_COLOR].present = 1; src[A_COLOR].ptr = S.imm + 7; src[A_COLOR].size = 4;
        src[A_COLOR].type = GL_FLOAT; src[A_COLOR].stride = stride;
    }
    if (S.immLayout & LAYOUT_TEX0) {
        src[A_TEX0].present = 1; src[A_TEX0].ptr = S.imm + 11; src[A_TEX0].size = 4;
        src[A_TEX0].type = GL_FLOAT; src[A_TEX0].stride = stride;
    }
    if (S.compiling) {
        capture_draw(S.beginMode, 0, S.immCount, GL_UNSIGNED_INT, NULL, src);
        if (RECORD_ONLY()) return;
    }
    immediate_draw(S.beginMode, 0, S.immCount, GL_UNSIGNED_INT, NULL, src);
}

static void imm_vertex(GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    GLfloat *v;
    if (!S.inBegin) return;
    GROW(S.imm, S.immCap, (size_t)(S.immCount + 1) * IMM_STRIDE);
    v = S.imm + (size_t)S.immCount * IMM_STRIDE;
    v[0] = x; v[1] = y; v[2] = z; v[3] = w;
    memcpy(v + 4, S.cur.normal, 12);
    memcpy(v + 7, S.cur.color, 16);
    memcpy(v + 11, S.cur.tex, 16);
    v[15] = 0.0f;
    S.immCount++;
}

void fgl_Vertex3f(GLfloat x, GLfloat y, GLfloat z) { imm_vertex(x, y, z, 1.0f); }
void fgl_Vertex2f(GLfloat x, GLfloat y) { imm_vertex(x, y, 0.0f, 1.0f); }

static void impl_normal(GLfloat x, GLfloat y, GLfloat z)
{
    S.cur.normal[0] = x; S.cur.normal[1] = y; S.cur.normal[2] = z;
}

static void impl_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    set4(S.cur.color, r, g, b, a);
    color_material_track();
}

static void impl_texcoord(GLfloat s, GLfloat t)
{
    set4(S.cur.tex, s, t, 0.0f, 1.0f);
}

void fgl_Normal3f(GLfloat x, GLfloat y, GLfloat z)
{
    if (S.inBegin) { S.immLayout |= LAYOUT_NORMAL; impl_normal(x, y, z); return; }
    if (S.compiling) { Cmd *c = rec(OP_NORMAL); c->f[0] = x; c->f[1] = y; c->f[2] = z; if (RECORD_ONLY()) return; }
    impl_normal(x, y, z);
}

void fgl_TexCoord2f(GLfloat s, GLfloat t)
{
    if (S.inBegin) { S.immLayout |= LAYOUT_TEX0; impl_texcoord(s, t); return; }
    if (S.compiling) { Cmd *c = rec(OP_TEXCOORD); c->f[0] = s; c->f[1] = t; if (RECORD_ONLY()) return; }
    impl_texcoord(s, t);
}

void fgl_TexCoord2s(GLshort s, GLshort t) { fgl_TexCoord2f((GLfloat)s, (GLfloat)t); }

void fgl_Color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    if (S.inBegin) { S.immLayout |= LAYOUT_COLOR; impl_color(r, g, b, a); return; }
    if (S.compiling) {
        Cmd *c = rec(OP_COLOR);
        c->f[0] = r; c->f[1] = g; c->f[2] = b; c->f[3] = a;
        if (RECORD_ONLY()) return;
    }
    impl_color(r, g, b, a);
}

void fgl_Color3f(GLfloat r, GLfloat g, GLfloat b) { fgl_Color4f(r, g, b, 1.0f); }
void fgl_Color3ub(GLubyte r, GLubyte g, GLubyte b) { fgl_Color4f(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f); }
void fgl_Color4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
    fgl_Color4f(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
}

/* ====================================================================== */
/*  Matrices                                                               */
/* ====================================================================== */

static GLfloat *cur_matrix(void)
{
    switch (S.matrixMode) {
    case GL_PROJECTION: return S.prj[S.prjDepth].m;
    case GL_TEXTURE: return S.unit[S.activeUnit].stack[S.unit[S.activeUnit].depth].m;
    default: return S.mv[S.mvDepth].m;
    }
}

static void matrix_changed(void)
{
    switch (S.matrixMode) {
    case GL_PROJECTION: S.serPrj++; break;
    case GL_TEXTURE: S.serTex++; break;
    default: S.serMV++; S.normalDirty = 1; break;
    }
}

static void impl_mult(const GLfloat *m)
{
    GLfloat *c = cur_matrix();
    mat_mul(c, c, m);
    matrix_changed();
}

void fgl_MatrixMode(GLenum mode)
{
    if (S.compiling) { Cmd *c = rec(OP_MATRIXMODE); c->e[0] = mode; if (RECORD_ONLY()) return; }
    S.matrixMode = mode;
}

void fgl_LoadIdentity(void)
{
    if (S.compiling) { rec(OP_LOADIDENTITY); if (RECORD_ONLY()) return; }
    mat_identity(cur_matrix());
    matrix_changed();
}

void fgl_LoadMatrixf(const GLfloat *m)
{
    if (S.compiling) { Cmd *c = rec(OP_LOADMATRIX); memcpy(c->f, m, 64); if (RECORD_ONLY()) return; }
    memcpy(cur_matrix(), m, 64);
    matrix_changed();
}

void fgl_MultMatrixf(const GLfloat *m)
{
    if (S.compiling) { Cmd *c = rec(OP_MULTMATRIX); memcpy(c->f, m, 64); if (RECORD_ONLY()) return; }
    impl_mult(m);
}

static void impl_push(void)
{
    switch (S.matrixMode) {
    case GL_PROJECTION:
        if (S.prjDepth + 1 < STACK_PRJ) { S.prj[S.prjDepth + 1] = S.prj[S.prjDepth]; S.prjDepth++; }
        break;
    case GL_TEXTURE: {
        TexUnit *t = &S.unit[S.activeUnit];
        if (t->depth + 1 < STACK_TEX) { t->stack[t->depth + 1] = t->stack[t->depth]; t->depth++; }
        break;
    }
    default:
        if (S.mvDepth + 1 < STACK_MV) { S.mv[S.mvDepth + 1] = S.mv[S.mvDepth]; S.mvDepth++; }
        else fprintf(stderr, "glcompat: modelview stack overflow\n");
        break;
    }
}

static void impl_pop(void)
{
    switch (S.matrixMode) {
    case GL_PROJECTION:
        if (S.prjDepth > 0) { S.prjDepth--; S.serPrj++; }
        break;
    case GL_TEXTURE: {
        TexUnit *t = &S.unit[S.activeUnit];
        if (t->depth > 0) { t->depth--; S.serTex++; }
        break;
    }
    default:
        if (S.mvDepth > 0) { S.mvDepth--; S.serMV++; S.normalDirty = 1; }
        else fprintf(stderr, "glcompat: modelview stack underflow\n");
        break;
    }
}

void fgl_PushMatrix(void)
{
    if (S.compiling) { rec(OP_PUSHMATRIX); if (RECORD_ONLY()) return; }
    impl_push();
}

void fgl_PopMatrix(void)
{
    if (S.compiling) { rec(OP_POPMATRIX); if (RECORD_ONLY()) return; }
    impl_pop();
}

static void impl_translate(GLfloat x, GLfloat y, GLfloat z)
{
    GLfloat *m = cur_matrix();
    m[12] += m[0] * x + m[4] * y + m[8] * z;
    m[13] += m[1] * x + m[5] * y + m[9] * z;
    m[14] += m[2] * x + m[6] * y + m[10] * z;
    m[15] += m[3] * x + m[7] * y + m[11] * z;
    matrix_changed();
}

static void impl_scale(GLfloat x, GLfloat y, GLfloat z)
{
    GLfloat *m = cur_matrix();
    int i;
    for (i = 0; i < 4; i++) { m[i] *= x; m[4 + i] *= y; m[8 + i] *= z; }
    matrix_changed();
}

static void impl_rotate(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    GLfloat r[16];
    GLfloat len = sqrtf(x * x + y * y + z * z);
    GLfloat a, c, s, t;
    if (len < 1e-12f) return;
    x /= len; y /= len; z /= len;
    a = angle * (GLfloat)(M_PI / 180.0);
    c = cosf(a); s = sinf(a); t = 1.0f - c;
    r[0] = x * x * t + c;     r[4] = x * y * t - z * s; r[8] = x * z * t + y * s;  r[12] = 0;
    r[1] = y * x * t + z * s; r[5] = y * y * t + c;     r[9] = y * z * t - x * s;  r[13] = 0;
    r[2] = x * z * t - y * s; r[6] = y * z * t + x * s; r[10] = z * z * t + c;     r[14] = 0;
    r[3] = 0;                 r[7] = 0;                 r[11] = 0;                 r[15] = 1;
    impl_mult(r);
}

void fgl_Translatef(GLfloat x, GLfloat y, GLfloat z)
{
    if (S.compiling) { Cmd *c = rec(OP_TRANSLATE); c->f[0] = x; c->f[1] = y; c->f[2] = z; if (RECORD_ONLY()) return; }
    impl_translate(x, y, z);
}

void fgl_Scalef(GLfloat x, GLfloat y, GLfloat z)
{
    if (S.compiling) { Cmd *c = rec(OP_SCALE); c->f[0] = x; c->f[1] = y; c->f[2] = z; if (RECORD_ONLY()) return; }
    impl_scale(x, y, z);
}

void fgl_Rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z)
{
    if (S.compiling) {
        Cmd *c = rec(OP_ROTATE);
        c->f[0] = angle; c->f[1] = x; c->f[2] = y; c->f[3] = z;
        if (RECORD_ONLY()) return;
    }
    impl_rotate(angle, x, y, z);
}

static void impl_frustum(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    GLfloat m[16];
    memset(m, 0, sizeof(m));
    m[0] = (GLfloat)(2.0 * n / (r - l));
    m[5] = (GLfloat)(2.0 * n / (t - b));
    m[8] = (GLfloat)((r + l) / (r - l));
    m[9] = (GLfloat)((t + b) / (t - b));
    m[10] = (GLfloat)(-(f + n) / (f - n));
    m[11] = -1.0f;
    m[14] = (GLfloat)(-2.0 * f * n / (f - n));
    impl_mult(m);
}

static void impl_ortho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    GLfloat m[16];
    mat_identity(m);
    m[0] = (GLfloat)(2.0 / (r - l));
    m[5] = (GLfloat)(2.0 / (t - b));
    m[10] = (GLfloat)(-2.0 / (f - n));
    m[12] = (GLfloat)(-(r + l) / (r - l));
    m[13] = (GLfloat)(-(t + b) / (t - b));
    m[14] = (GLfloat)(-(f + n) / (f - n));
    impl_mult(m);
}

void fgl_Frustum(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    if (S.compiling) {
        Cmd *c = rec(OP_FRUSTUM);
        c->f[0] = (GLfloat)l; c->f[1] = (GLfloat)r; c->f[2] = (GLfloat)b;
        c->f[3] = (GLfloat)t; c->f[4] = (GLfloat)n; c->f[5] = (GLfloat)f;
        if (RECORD_ONLY()) return;
    }
    impl_frustum(l, r, b, t, n, f);
}

void fgl_Ortho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    if (S.compiling) {
        Cmd *c = rec(OP_ORTHO);
        c->f[0] = (GLfloat)l; c->f[1] = (GLfloat)r; c->f[2] = (GLfloat)b;
        c->f[3] = (GLfloat)t; c->f[4] = (GLfloat)n; c->f[5] = (GLfloat)f;
        if (RECORD_ONLY()) return;
    }
    impl_ortho(l, r, b, t, n, f);
}

/* ====================================================================== */
/*  Lighting, material, fog                                                */
/* ====================================================================== */

static void impl_material(GLenum pname, const GLfloat *v)
{
    switch (pname) {
    case GL_AMBIENT: memcpy(S.mat.amb, v, 16); break;
    case GL_DIFFUSE: memcpy(S.mat.diff, v, 16); break;
    case GL_AMBIENT_AND_DIFFUSE: memcpy(S.mat.amb, v, 16); memcpy(S.mat.diff, v, 16); break;
    case GL_SPECULAR: memcpy(S.mat.spec, v, 16); break;
    case GL_EMISSION: memcpy(S.mat.emi, v, 16); break;
    case GL_SHININESS: S.mat.shin = v[0]; break;
    default: return;
    }
    S.serMat++;
}

void fgl_Materialfv(GLenum face, GLenum pname, const GLfloat *params)
{
    GLfloat v[4] = { 0, 0, 0, 1 };
    if (face == GL_BACK) return;
    if (pname == GL_SHININESS) v[0] = params[0];
    else memcpy(v, params, 16);
    if (S.compiling) {
        Cmd *c = rec(OP_MATERIAL);
        c->e[0] = pname;
        memcpy(c->f, v, 16);
        if (RECORD_ONLY()) return;
    }
    impl_material(pname, v);
}

void fgl_Materialf(GLenum face, GLenum pname, GLfloat param)
{
    GLfloat v[4] = { param, 0, 0, 0 };
    fgl_Materialfv(face, pname, v);
}

void fgl_ColorMaterial(GLenum face, GLenum mode)
{
    (void)face;
    if (S.compiling) { Cmd *c = rec(OP_COLORMATERIAL); c->e[0] = mode; if (RECORD_ONLY()) return; }
    S.colorMaterialMode = mode;
    color_material_track();
}

static void impl_light(GLenum light, GLenum pname, const GLfloat *v)
{
    Light *l;
    int i = (int)(light - GL_LIGHT0);
    if (i < 0 || i > 1) return;
    l = &S.light[i];
    switch (pname) {
    case GL_AMBIENT: memcpy(l->amb, v, 16); break;
    case GL_DIFFUSE: memcpy(l->diff, v, 16); break;
    case GL_SPECULAR: memcpy(l->spec, v, 16); break;
    case GL_POSITION: mat_xform(S.mv[S.mvDepth].m, v, l->pos); break;
    default: return;
    }
    S.serLight++;
}

void fgl_Lightfv(GLenum light, GLenum pname, const GLfloat *params)
{
    if (S.compiling) {
        Cmd *c = rec(OP_LIGHT);
        c->e[0] = light; c->e[1] = pname;
        memcpy(c->f, params, 16);
        if (RECORD_ONLY()) return;
    }
    impl_light(light, pname, params);
}

void fgl_Lightf(GLenum light, GLenum pname, GLfloat param)
{
    GLfloat v[4] = { param, 0, 0, 0 };
    (void)v; (void)light; (void)pname; /* attenuation / spot: unused by the game */
}

void fgl_LightModelfv(GLenum pname, const GLfloat *params)
{
    if (pname != GL_LIGHT_MODEL_AMBIENT) return;
    if (S.compiling) { Cmd *c = rec(OP_LIGHTMODEL); memcpy(c->f, params, 16); if (RECORD_ONLY()) return; }
    memcpy(S.sceneAmb, params, 16);
    S.serLight++;
}

void fgl_ShadeModel(GLenum mode) { (void)mode; }

static void impl_fog(GLenum pname, const GLfloat *v)
{
    switch (pname) {
    case GL_FOG_START: S.fogStart = v[0]; break;
    case GL_FOG_END: S.fogEnd = v[0]; break;
    case GL_FOG_DENSITY: S.fogDensity = v[0]; break;
    case GL_FOG_MODE: S.fogMode = (GLenum)v[0]; break;
    case GL_FOG_COLOR: memcpy(S.fogColor, v, 16); break;
    default: return;
    }
    S.serFog++;
}

void fgl_Fogfv(GLenum pname, const GLfloat *params)
{
    GLfloat v[4] = { 0, 0, 0, 0 };
    if (pname == GL_FOG_COLOR) memcpy(v, params, 16);
    else v[0] = params[0];
    if (S.compiling) { Cmd *c = rec(OP_FOG); c->e[0] = pname; memcpy(c->f, v, 16); if (RECORD_ONLY()) return; }
    impl_fog(pname, v);
}

void fgl_Fogf(GLenum pname, GLfloat param)
{
    GLfloat v[4] = { param, 0.0f, 0.0f, 0.0f };
    if (pname != GL_FOG_COLOR) fgl_Fogfv(pname, v);
}

void fgl_Fogi(GLenum pname, GLint param) { fgl_Fogf(pname, (GLfloat)param); }

/* ====================================================================== */
/*  Textures                                                               */
/* ====================================================================== */

void fgl_ActiveTexture(GLenum unit)
{
    int u = (int)(unit - GL_TEXTURE0);
    if (u < 0 || u > 1) u = 0;   /* only two units are emulated */
    if (S.compiling) { Cmd *c = rec(OP_ACTIVETEX); c->e[0] = (GLenum)u; if (RECORD_ONLY()) return; }
    S.activeUnit = u;
}

static void impl_texenv(GLenum pname, GLint param)
{
    if (pname == GL_TEXTURE_ENV_MODE) S.unit[S.activeUnit].env = (GLenum)param;
}

void fgl_TexEnvi(GLenum target, GLenum pname, GLint param)
{
    (void)target;
    if (S.compiling) { Cmd *c = rec(OP_TEXENV); c->e[0] = pname; c->e[1] = (GLenum)param; if (RECORD_ONLY()) return; }
    impl_texenv(pname, param);
}

void fgl_TexEnvf(GLenum target, GLenum pname, GLfloat param) { fgl_TexEnvi(target, pname, (GLint)param); }

static int coord_index(GLenum coord)
{
    switch (coord) {
    case GL_S: return 0;
    case GL_T: return 1;
    case GL_R: return 2;
    default: return 3;
    }
}

static void impl_texgeni(GLenum coord, GLenum pname, GLint param)
{
    if (pname == GL_TEXTURE_GEN_MODE) {
        S.unit[S.activeUnit].genMode[coord_index(coord)] = (GLenum)param;
        S.serTexgen++;
    }
}

static void impl_texgenfv(GLenum coord, GLenum pname, const GLfloat *v)
{
    int c = coord_index(coord);
    if (c > 1) return;
    if (pname == GL_OBJECT_PLANE) {
        memcpy(S.unit[S.activeUnit].objPlane[c], v, 16);
    } else if (pname == GL_EYE_PLANE) {
        /* eye planes are transformed by the inverse modelview: p' = p * M^-1.
           The game never sets them, so only the identity case is exact. */
        memcpy(S.unit[S.activeUnit].eyePlane[c], v, 16);
    } else return;
    S.serTexgen++;
}

void fgl_TexGeni(GLenum coord, GLenum pname, GLint param)
{
    if (S.compiling) {
        Cmd *c = rec(OP_TEXGENI);
        c->e[0] = coord; c->e[1] = pname; c->e[2] = (GLenum)param;
        if (RECORD_ONLY()) return;
    }
    impl_texgeni(coord, pname, param);
}

void fgl_TexGenfv(GLenum coord, GLenum pname, const GLfloat *params)
{
    if (S.compiling) {
        Cmd *c = rec(OP_TEXGENFV);
        c->e[0] = coord; c->e[1] = pname;
        memcpy(c->f, params, 16);
        if (RECORD_ONLY()) return;
    }
    impl_texgenfv(coord, pname, params);
}

static void impl_bindtexture(GLenum target, GLuint tex)
{
    TexUnit *t = &S.unit[S.activeUnit];
    int cube = is_cube_target(target);
    real_active(phys_unit(cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, S.activeUnit));
    if (cube) { t->boundCube = tex; glBindTexture(GL_TEXTURE_CUBE_MAP, tex); }
    else { t->bound2D = tex; glBindTexture(GL_TEXTURE_2D, tex); }
}

void fgl_BindTexture(GLenum target, GLuint texture)
{
    if (S.compiling) {
        Cmd *c = rec(OP_BINDTEXTURE);
        c->e[0] = target; c->e[1] = texture;
        if (RECORD_ONLY()) return;
    }
    impl_bindtexture(target, texture);
}

void fgl_DeleteTextures(GLsizei n, const GLuint *textures)
{
    int i, u;
    for (i = 0; i < n; i++) {
        GLuint id = textures[i];
        if (!id) continue;
        for (u = 0; u < 2; u++) {
            if (S.unit[u].bound2D == id) S.unit[u].bound2D = 0;
            if (S.unit[u].boundCube == id) S.unit[u].boundCube = 0;
        }
        set_tex_format(id, 0);
    }
    glDeleteTextures(n, textures);
}

static void impl_texparam(GLenum target, GLenum pname, GLfloat fparam, int isFloat)
{
    GLint param = (GLint)fparam;
    int cube = is_cube_target(target);
    real_active(phys_unit(cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, S.activeUnit));
    target = cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
    switch (pname) {
    case GL_TEXTURE_WRAP_S:
    case GL_TEXTURE_WRAP_T:
        if (param == GL_CLAMP) param = GL_CLAMP_TO_EDGE;
        glTexParameteri(target, pname, param);
        break;
    case GL_TEXTURE_MIN_FILTER:
    case GL_TEXTURE_MAG_FILTER:
        glTexParameteri(target, pname, param);
        break;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT:
        if (S.extAniso) glTexParameterf(target, pname, isFloat ? fparam : (GLfloat)param);
        break;
    case GL_TEXTURE_BASE_LEVEL:
        /* not in GLES2: remembered, see fgl_CopyTexSubImage2D */
        set_tex_base(cube ? S.unit[S.activeUnit].boundCube : S.unit[S.activeUnit].bound2D, param);
        break;
    default:
        /* GL_TEXTURE_WRAP_R, GL_TEXTURE_MAX_LEVEL: not available in GLES2 */
        break;
    }
}

void fgl_TexParameteri(GLenum target, GLenum pname, GLint param)
{
    if (S.compiling) {
        Cmd *c = rec(OP_TEXPARAMI);
        c->e[0] = target; c->e[1] = pname; c->e[2] = (GLenum)param;
        if (RECORD_ONLY()) return;
    }
    impl_texparam(target, pname, (GLfloat)param, 0);
}

void fgl_TexParameterf(GLenum target, GLenum pname, GLfloat param)
{
    if (S.compiling) {
        Cmd *c = rec(OP_TEXPARAMF);
        c->e[0] = target; c->e[1] = pname; c->f[0] = param;
        if (RECORD_ONLY()) return;
    }
    impl_texparam(target, pname, param, 1);
}

void fgl_TexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height,
                    GLint border, GLenum format, GLenum type, const void *pixels)
{
    int cube = is_cube_target(target);
    TexUnit *t = &S.unit[S.activeUnit];
    (void)internalformat;
    (void)border;
    real_active(phys_unit(cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, S.activeUnit));
    /* GLES2 requires internalformat == format */
    glTexImage2D(target, level, (GLint)format, width, height, 0, format, type, pixels);
    if (level == 0) set_tex_format(cube ? t->boundCube : t->bound2D, format);
}

void fgl_CopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y,
                           GLsizei width, GLsizei height)
{
    int cube = is_cube_target(target);
    GLuint tex = cube ? S.unit[S.activeUnit].boundCube : S.unit[S.activeUnit].bound2D;
    real_active(phys_unit(cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D, S.activeUnit));
    if (level > 0 && level == get_tex_base(tex) && xoffset == 0 && yoffset == 0) {
        /* The game renders cube map reflections into the mip level selected
           with GL_TEXTURE_BASE_LEVEL/MAX_LEVEL. GLES2 always samples from
           level 0, so make level 0 the image of the requested size. */
        glCopyTexImage2D(target, 0, get_tex_format(tex) == GL_RGBA ? GL_RGBA : GL_RGB, x, y, width, height, 0);
        return;
    }
    glCopyTexSubImage2D(target, level, xoffset, yoffset, x, y, width, height);
}

/* ====================================================================== */
/*  Raster state                                                           */
/* ====================================================================== */

void fgl_BlendFunc(GLenum s, GLenum d)
{
    if (S.compiling) { Cmd *c = rec(OP_BLENDFUNC); c->e[0] = s; c->e[1] = d; if (RECORD_ONLY()) return; }
    glBlendFunc(s, d);
}

void fgl_DepthMask(GLboolean flag)
{
    if (S.compiling) { Cmd *c = rec(OP_DEPTHMASK); c->e[0] = flag; if (RECORD_ONLY()) return; }
    glDepthMask(flag);
}

void fgl_DepthFunc(GLenum func)
{
    if (S.compiling) { Cmd *c = rec(OP_DEPTHFUNC); c->e[0] = func; if (RECORD_ONLY()) return; }
    glDepthFunc(func);
}

void fgl_CullFace(GLenum mode)
{
    if (S.compiling) { Cmd *c = rec(OP_CULLFACE); c->e[0] = mode; if (RECORD_ONLY()) return; }
    glCullFace(mode);
}

void fgl_FrontFace(GLenum mode)
{
    if (S.compiling) { Cmd *c = rec(OP_FRONTFACE); c->e[0] = mode; if (RECORD_ONLY()) return; }
    glFrontFace(mode);
}

static void impl_polymode(GLenum face, GLenum mode)
{
    if (face == GL_FRONT || face == GL_FRONT_AND_BACK) S.polyFront = mode;
    if (face == GL_BACK || face == GL_FRONT_AND_BACK) S.polyBack = mode;
}

void fgl_PolygonMode(GLenum face, GLenum mode)
{
    if (S.compiling) { Cmd *c = rec(OP_POLYMODE); c->e[0] = face; c->e[1] = mode; if (RECORD_ONLY()) return; }
    impl_polymode(face, mode);
}

void fgl_PolygonOffset(GLfloat factor, GLfloat units)
{
    if (S.compiling) { Cmd *c = rec(OP_POLYOFFSET); c->f[0] = factor; c->f[1] = units; if (RECORD_ONLY()) return; }
    glPolygonOffset(factor, units);
}

static void impl_linewidth(GLfloat w)
{
    if (w < S.lineWidthRange[0]) w = S.lineWidthRange[0];
    if (w > S.lineWidthRange[1]) w = S.lineWidthRange[1];
    if (w < 1.0f) w = 1.0f;
    glLineWidth(w);
}

void fgl_LineWidth(GLfloat width)
{
    if (S.compiling) { Cmd *c = rec(OP_LINEWIDTH); c->f[0] = width; if (RECORD_ONLY()) return; }
    impl_linewidth(width);
}

void fgl_LineStipple(GLint factor, GLushort pattern) { (void)factor; (void)pattern; }
void fgl_Hint(GLenum target, GLenum mode) { (void)target; (void)mode; }

void fgl_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    if (S.compiling) {
        Cmd *c = rec(OP_COLORMASK);
        c->e[0] = r; c->e[1] = g; c->e[2] = b; c->e[3] = a;
        if (RECORD_ONLY()) return;
    }
    glColorMask(r, g, b, a);
}

void fgl_Clear(GLbitfield mask)
{
    if (S.compiling) { Cmd *c = rec(OP_CLEAR); c->e[0] = mask; if (RECORD_ONLY()) return; }
    glClear(mask);
}

void fgl_ClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    if (S.compiling) {
        Cmd *c = rec(OP_CLEARCOLOR);
        c->f[0] = r; c->f[1] = g; c->f[2] = b; c->f[3] = a;
        if (RECORD_ONLY()) return;
    }
    glClearColor(r, g, b, a);
}

static void impl_viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    S.viewport[0] = x; S.viewport[1] = y; S.viewport[2] = w; S.viewport[3] = h;
    glViewport(x, y, w, h);
}

void fgl_Viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (S.compiling) {
        Cmd *c = rec(OP_VIEWPORT);
        c->e[0] = (GLenum)x; c->e[1] = (GLenum)y; c->e[2] = (GLenum)w; c->e[3] = (GLenum)h;
        if (RECORD_ONLY()) return;
    }
    impl_viewport(x, y, w, h);
}

static void impl_pushattrib(void)
{
    if (S.attrDepth < 8) S.attrStack[S.attrDepth++] = S.cur;
}

static void impl_popattrib(void)
{
    if (S.attrDepth > 0) {
        S.cur = S.attrStack[--S.attrDepth];
        color_material_track();
    }
}

void fgl_PushAttrib(GLbitfield mask)
{
    (void)mask; /* only GL_CURRENT_BIT is used by the game */
    if (S.compiling) { rec(OP_PUSHATTRIB); if (RECORD_ONLY()) return; }
    impl_pushattrib();
}

void fgl_PopAttrib(void)
{
    if (S.compiling) { rec(OP_POPATTRIB); if (RECORD_ONLY()) return; }
    impl_popattrib();
}

/* ====================================================================== */
/*  Queries                                                                */
/* ====================================================================== */

void fgl_GetFloatv(GLenum pname, GLfloat *params)
{
    switch (pname) {
    case GL_MODELVIEW_MATRIX: memcpy(params, S.mv[S.mvDepth].m, 64); break;
    case GL_PROJECTION_MATRIX: memcpy(params, S.prj[S.prjDepth].m, 64); break;
    case GL_VIEWPORT: {
        int i;
        for (i = 0; i < 4; i++) params[i] = (GLfloat)S.viewport[i];
        break;
    }
    case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT:
        if (S.extAniso) glGetFloatv(pname, params);
        else params[0] = 1.0f;
        break;
    default: glGetFloatv(pname, params); break;
    }
}

void fgl_GetDoublev(GLenum pname, GLdouble *params)
{
    GLfloat f[16];
    int i, n = 16;
    if (pname != GL_MODELVIEW_MATRIX && pname != GL_PROJECTION_MATRIX) n = 1;
    fgl_GetFloatv(pname, f);
    for (i = 0; i < n; i++) params[i] = f[i];
}

void fgl_GetIntegerv(GLenum pname, GLint *params)
{
    switch (pname) {
    case GL_VIEWPORT: memcpy(params, S.viewport, sizeof(S.viewport)); break;
    case GL_AUX_BUFFERS: params[0] = 0; break;
    default: glGetIntegerv(pname, params); break;
    }
}

const GLubyte *fgl_GetString(GLenum name)
{
    if (name == GL_EXTENSIONS) return (const GLubyte *)S.extString;
    return glGetString(name);
}

void fgl_ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *pixels)
{
    if (format == GL_RGB && type == GL_UNSIGNED_BYTE) {
        GLint align = 4;
        unsigned char *tmp = malloc((size_t)w * h * 4);
        unsigned char *dst = pixels;
        int row, col, pitch;
        if (!tmp) return;
        glGetIntegerv(GL_PACK_ALIGNMENT, &align);
        pitch = ((w * 3 + align - 1) / align) * align;
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
        glPixelStorei(GL_PACK_ALIGNMENT, align);
        for (row = 0; row < h; row++)
            for (col = 0; col < w; col++) {
                const unsigned char *s = tmp + ((size_t)row * w + col) * 4;
                unsigned char *d = dst + (size_t)row * pitch + col * 3;
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
            }
        free(tmp);
        return;
    }
    glReadPixels(x, y, w, h, format, type, pixels);
}

/* ====================================================================== */
/*  Display lists                                                          */
/* ====================================================================== */

static void list_clear(List *l)
{
    int i;
    for (i = 0; i < l->ncmds; i++)
        if (l->cmds[i].op == OP_BATCH) batch_free(l->cmds[i].batch);
    free(l->cmds);
    l->cmds = NULL;
    l->ncmds = l->capcmds = 0;
}

GLuint fgl_GenLists(GLsizei range)
{
    GLuint first = S.nextList;
    if (range <= 0) return 0;
    S.nextList += (GLuint)range;
    GROW(S.lists, S.capLists, S.nextList + 1);
    memset(S.lists + first, 0, (size_t)range * sizeof(List *));
    return first;
}

void fgl_NewList(GLuint list, GLenum mode)
{
    List *l;
    if (S.compiling || !list) return;
    if (list >= (GLuint)S.capLists) {
        int old = S.capLists;
        GROW(S.lists, S.capLists, (size_t)list + 1);
        memset(S.lists + old, 0, (S.capLists - old) * sizeof(List *));
    }
    l = S.lists[list];
    if (l) list_clear(l);
    else {
        l = calloc(1, sizeof(List));
        if (!l) abort();
        S.lists[list] = l;
    }
    S.compiling = l;
    S.compileMode = mode;
}

void fgl_EndList(void)
{
    List *l = S.compiling;
    int i;
    if (!l) return;
    S.compiling = NULL;
    for (i = 0; i < l->ncmds; i++)
        if (l->cmds[i].op == OP_BATCH) batch_finalize(l->cmds[i].batch);
    real_bind_array_buffer(0);
    real_bind_elem_buffer(0);
}

GLboolean fgl_IsList(GLuint list)
{
    return list && list < (GLuint)S.capLists && S.lists[list] != NULL;
}

void fgl_DeleteLists(GLuint list, GLsizei range)
{
    GLsizei i;
    for (i = 0; i < range; i++) {
        GLuint id = list + (GLuint)i;
        if (id && id < (GLuint)S.capLists && S.lists[id]) {
            if (S.lists[id] == S.compiling) continue;
            list_clear(S.lists[id]);
            free(S.lists[id]);
            S.lists[id] = NULL;
        }
    }
}

static void execute_list(List *l);

void fgl_CallList(GLuint list)
{
    if (S.compiling) {
        Cmd *c = rec(OP_CALLLIST);
        c->e[0] = list;
        if (RECORD_ONLY()) return;
    }
    if (list && list < (GLuint)S.capLists && S.lists[list] && S.lists[list] != S.compiling)
        execute_list(S.lists[list]);
}

static void execute_list(List *l)
{
    int i;
    if (S.callDepth > 64) return;
    S.callDepth++;
    for (i = 0; i < l->ncmds; i++) {
        Cmd *c = &l->cmds[i];
        switch (c->op) {
        case OP_ENABLE: set_cap(c->e[0], 1); break;
        case OP_DISABLE: set_cap(c->e[0], 0); break;
        case OP_ACTIVETEX: S.activeUnit = (int)c->e[0]; break;
        case OP_MATRIXMODE: S.matrixMode = c->e[0]; break;
        case OP_LOADIDENTITY: mat_identity(cur_matrix()); matrix_changed(); break;
        case OP_LOADMATRIX: memcpy(cur_matrix(), c->f, 64); matrix_changed(); break;
        case OP_MULTMATRIX: impl_mult(c->f); break;
        case OP_PUSHMATRIX: impl_push(); break;
        case OP_POPMATRIX: impl_pop(); break;
        case OP_TRANSLATE: impl_translate(c->f[0], c->f[1], c->f[2]); break;
        case OP_ROTATE: impl_rotate(c->f[0], c->f[1], c->f[2], c->f[3]); break;
        case OP_SCALE: impl_scale(c->f[0], c->f[1], c->f[2]); break;
        case OP_FRUSTUM: impl_frustum(c->f[0], c->f[1], c->f[2], c->f[3], c->f[4], c->f[5]); break;
        case OP_ORTHO: impl_ortho(c->f[0], c->f[1], c->f[2], c->f[3], c->f[4], c->f[5]); break;
        case OP_COLOR: impl_color(c->f[0], c->f[1], c->f[2], c->f[3]); break;
        case OP_NORMAL: impl_normal(c->f[0], c->f[1], c->f[2]); break;
        case OP_TEXCOORD: impl_texcoord(c->f[0], c->f[1]); break;
        case OP_MATERIAL: impl_material(c->e[0], c->f); break;
        case OP_COLORMATERIAL: S.colorMaterialMode = c->e[0]; color_material_track(); break;
        case OP_LIGHT: impl_light(c->e[0], c->e[1], c->f); break;
        case OP_LIGHTMODEL: memcpy(S.sceneAmb, c->f, 16); S.serLight++; break;
        case OP_FOG: impl_fog(c->e[0], c->f); break;
        case OP_TEXENV: impl_texenv(c->e[0], (GLint)c->e[1]); break;
        case OP_TEXGENI: impl_texgeni(c->e[0], c->e[1], (GLint)c->e[2]); break;
        case OP_TEXGENFV: impl_texgenfv(c->e[0], c->e[1], c->f); break;
        case OP_BINDTEXTURE: impl_bindtexture(c->e[0], c->e[1]); break;
        case OP_TEXPARAMI: impl_texparam(c->e[0], c->e[1], (GLfloat)(GLint)c->e[2], 0); break;
        case OP_TEXPARAMF: impl_texparam(c->e[0], c->e[1], c->f[0], 1); break;
        case OP_BLENDFUNC: glBlendFunc(c->e[0], c->e[1]); break;
        case OP_DEPTHMASK: glDepthMask((GLboolean)c->e[0]); break;
        case OP_DEPTHFUNC: glDepthFunc(c->e[0]); break;
        case OP_CULLFACE: glCullFace(c->e[0]); break;
        case OP_FRONTFACE: glFrontFace(c->e[0]); break;
        case OP_POLYMODE: impl_polymode(c->e[0], c->e[1]); break;
        case OP_POLYOFFSET: glPolygonOffset(c->f[0], c->f[1]); break;
        case OP_LINEWIDTH: impl_linewidth(c->f[0]); break;
        case OP_COLORMASK:
            glColorMask((GLboolean)c->e[0], (GLboolean)c->e[1], (GLboolean)c->e[2], (GLboolean)c->e[3]);
            break;
        case OP_CLEAR: glClear(c->e[0]); break;
        case OP_CLEARCOLOR: glClearColor(c->f[0], c->f[1], c->f[2], c->f[3]); break;
        case OP_VIEWPORT: impl_viewport((GLint)c->e[0], (GLint)c->e[1], (GLsizei)c->e[2], (GLsizei)c->e[3]); break;
        case OP_CALLLIST:
            if (c->e[0] && c->e[0] < (GLuint)S.capLists && S.lists[c->e[0]])
                execute_list(S.lists[c->e[0]]);
            break;
        case OP_PUSHATTRIB: impl_pushattrib(); break;
        case OP_POPATTRIB: impl_popattrib(); break;
        case OP_BATCH: batch_draw(c->batch); break;
        default: break;
        }
    }
    S.callDepth--;
    if (S.callDepth == 0) {
        real_bind_array_buffer(0);
        real_bind_elem_buffer(0);
    }
}
