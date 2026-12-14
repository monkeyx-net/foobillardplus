/* glucompat.c
**
**    The subset of GLU used by Foobillard++, for the OpenGL ES 2.0 build:
**    mipmap generation, gluProject and the polygon tessellator (backed by
**    libtess2).
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#include "glcompat.h"
#include "libtess2/tesselator.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FGL_MAX_TEXTURE_SIZE
#define FGL_MAX_TEXTURE_SIZE 0   /* 0 = limited by the driver only */
#endif

const GLubyte *gluErrorString(GLenum error)
{
    (void)error;
    return (const GLubyte *)"GLU error";
}

/* ---------------------------------------------------------------------- */
/*  gluBuild2DMipmaps                                                      */
/* ---------------------------------------------------------------------- */

static int components(GLenum format)
{
    switch (format) {
    case GL_LUMINANCE: case GL_ALPHA: return 1;
    case GL_LUMINANCE_ALPHA: return 2;
    case GL_RGB: return 3;
    default: return 4;
    }
}

static int pot_floor(int v)
{
    int p = 1;
    while (p * 2 <= v) p *= 2;
    return p;
}

static int pot_round(int v)
{
    /* GLU picks the nearest power of two */
    int lo = pot_floor(v);
    int hi = lo * 2;
    return (v - lo < hi - v) ? lo : hi;
}

static int max_texture_size(void)
{
    static int maxsize;
    if (!maxsize) {
        const char *env = getenv("FOO_MAX_TEXTURE_SIZE");
        GLint drv = 2048;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &drv);
        maxsize = drv > 0 ? drv : 2048;
        if (FGL_MAX_TEXTURE_SIZE > 0 && FGL_MAX_TEXTURE_SIZE < maxsize) maxsize = FGL_MAX_TEXTURE_SIZE;
        if (env && atoi(env) >= 16 && atoi(env) < maxsize) maxsize = pot_floor(atoi(env));
    }
    return maxsize;
}

/* bilinear resample of an 8-bit image */
static void resample(const unsigned char *src, int sw, int sh, unsigned char *dst, int dw, int dh, int nc,
                     int srcPitch)
{
    int x, y, c;
    for (y = 0; y < dh; y++) {
        float fy = (dh > 1) ? (float)y * (sh - 1) / (dh - 1) : 0.0f;
        int y0 = (int)fy, y1 = y0 + 1 < sh ? y0 + 1 : y0;
        float ty = fy - y0;
        for (x = 0; x < dw; x++) {
            float fx = (dw > 1) ? (float)x * (sw - 1) / (dw - 1) : 0.0f;
            int x0 = (int)fx, x1 = x0 + 1 < sw ? x0 + 1 : x0;
            float tx = fx - x0;
            /* when shrinking a lot, average a box to avoid aliasing */
            int bx = sw / dw, by = sh / dh;
            for (c = 0; c < nc; c++) {
                float v;
                if (bx > 1 || by > 1) {
                    int sx0 = x * sw / dw, sy0 = y * sh / dh, i, j, n = 0;
                    float acc = 0.0f;
                    if (bx < 1) bx = 1;
                    if (by < 1) by = 1;
                    for (j = 0; j < by && sy0 + j < sh; j++)
                        for (i = 0; i < bx && sx0 + i < sw; i++) {
                            acc += src[(size_t)(sy0 + j) * srcPitch + (size_t)(sx0 + i) * nc + c];
                            n++;
                        }
                    v = n ? acc / n : 0.0f;
                } else {
                    float a = src[(size_t)y0 * srcPitch + (size_t)x0 * nc + c];
                    float b = src[(size_t)y0 * srcPitch + (size_t)x1 * nc + c];
                    float d = src[(size_t)y1 * srcPitch + (size_t)x0 * nc + c];
                    float e = src[(size_t)y1 * srcPitch + (size_t)x1 * nc + c];
                    v = (a * (1 - tx) + b * tx) * (1 - ty) + (d * (1 - tx) + e * tx) * ty;
                }
                dst[((size_t)y * dw + x) * nc + c] = (unsigned char)(v + 0.5f);
            }
        }
    }
}

GLint gluBuild2DMipmaps(GLenum target, GLint internalFormat, GLsizei width, GLsizei height, GLenum format,
                        GLenum type, const void *data)
{
    int nc = components(format);
    int maxs = max_texture_size();
    int w = pot_round(width), h = pot_round(height);
    GLint align = 4;
    int pitch;
    unsigned char *scaled = NULL;
    const void *pixels = data;

    (void)internalFormat;
    if (type != GL_UNSIGNED_BYTE || width <= 0 || height <= 0) return 1;
    while (w > maxs) w /= 2;
    while (h > maxs) h /= 2;
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
    pitch = ((width * nc + align - 1) / align) * align;

    if (w != width || h != height) {
        scaled = malloc((size_t)w * h * nc);
        if (!scaled) return 1;
        resample(data, width, height, scaled, w, h, nc, pitch);
        pixels = scaled;
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    }

    /* the wrapper records the base format and selects the right unit */
    fgl_TexImage2D(target, 0, (GLint)format, w, h, 0, format, GL_UNSIGNED_BYTE, pixels);
    if (target == GL_TEXTURE_2D) glGenerateMipmap(GL_TEXTURE_2D);

    if (scaled) {
        glPixelStorei(GL_UNPACK_ALIGNMENT, align);
        free(scaled);
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/*  gluProject                                                             */
/* ---------------------------------------------------------------------- */

GLint gluProject(GLdouble objX, GLdouble objY, GLdouble objZ, const GLdouble *model, const GLdouble *proj,
                 const GLint *view, GLdouble *winX, GLdouble *winY, GLdouble *winZ)
{
    GLdouble in[4] = { objX, objY, objZ, 1.0 }, t[4], o[4];
    int i;
    for (i = 0; i < 4; i++) t[i] = model[i] * in[0] + model[4 + i] * in[1] + model[8 + i] * in[2] + model[12 + i] * in[3];
    for (i = 0; i < 4; i++) o[i] = proj[i] * t[0] + proj[4 + i] * t[1] + proj[8 + i] * t[2] + proj[12 + i] * t[3];
    if (o[3] == 0.0) return GL_FALSE;
    o[0] /= o[3]; o[1] /= o[3]; o[2] /= o[3];
    *winX = view[0] + (1.0 + o[0]) * view[2] / 2.0;
    *winY = view[1] + (1.0 + o[1]) * view[3] / 2.0;
    *winZ = (1.0 + o[2]) / 2.0;
    return GL_TRUE;
}

/* ---------------------------------------------------------------------- */
/*  Tessellator                                                            */
/* ---------------------------------------------------------------------- */

typedef void (*BeginCB)(GLenum);
typedef void (*VertexCB)(void *);
typedef void (*EndCB)(void);
typedef void (*ErrorCB)(GLenum);

struct GLUtesselator {
    TESStesselator *tess;
    BeginCB begin;
    VertexCB vertex;
    EndCB end;
    ErrorCB error;
    TESSreal normal[3];
    int hasNormal;

    int inPolygon, inContour;
    int ncontours;

    /* current contour */
    TESSreal *cpts; int ncpts, capcpts;

    /* every vertex of the polygon, in input order */
    void **vdata; int nvdata, capvdata;

    /* storage for vertices created at intersections */
    GLdouble *extra; int capextra;
};

static void *grow(void *p, int *cap, int need, size_t elem)
{
    if (need > *cap) {
        int nc = *cap ? *cap : 64;
        while (nc < need) nc *= 2;
        p = realloc(p, (size_t)nc * elem);
        if (!p) abort();
        *cap = nc;
    }
    return p;
}

GLUtesselator *gluNewTess(void)
{
    GLUtesselator *t = calloc(1, sizeof(GLUtesselator));
    if (!t) return NULL;
    t->tess = tessNewTess(NULL);
    if (!t->tess) {
        free(t);
        return NULL;
    }
    return t;
}

void gluDeleteTess(GLUtesselator *t)
{
    if (!t) return;
    tessDeleteTess(t->tess);
    free(t->cpts);
    free(t->vdata);
    free(t->extra);
    free(t);
}

void gluTessCallback(GLUtesselator *t, GLenum which, _GLUfuncptr fn)
{
    switch (which) {
    case GLU_TESS_BEGIN: t->begin = (BeginCB)fn; break;
    case GLU_TESS_VERTEX: t->vertex = (VertexCB)fn; break;
    case GLU_TESS_END: t->end = (EndCB)fn; break;
    case GLU_TESS_ERROR: t->error = (ErrorCB)fn; break;
    default: break;
    }
}

void gluTessNormal(GLUtesselator *t, GLdouble x, GLdouble y, GLdouble z)
{
    t->normal[0] = (TESSreal)x;
    t->normal[1] = (TESSreal)y;
    t->normal[2] = (TESSreal)z;
    t->hasNormal = (x != 0.0 || y != 0.0 || z != 0.0);
}

void gluTessBeginPolygon(GLUtesselator *t, void *data)
{
    (void)data;
    t->inPolygon = 1;
    t->inContour = 0;
    t->ncpts = 0;
    t->nvdata = 0;
    t->ncontours = 0;
}

void gluTessBeginContour(GLUtesselator *t)
{
    if (t->inContour) gluTessEndContour(t);
    t->inContour = 1;
    t->ncpts = 0;
}

void gluTessVertex(GLUtesselator *t, GLdouble *location, void *data)
{
    if (!t->inContour) gluTessBeginContour(t);
    t->cpts = grow(t->cpts, &t->capcpts, (t->ncpts + 1) * 3, sizeof(TESSreal));
    t->cpts[t->ncpts * 3 + 0] = (TESSreal)location[0];
    t->cpts[t->ncpts * 3 + 1] = (TESSreal)location[1];
    t->cpts[t->ncpts * 3 + 2] = (TESSreal)location[2];
    t->ncpts++;
    t->vdata = grow(t->vdata, &t->capvdata, t->nvdata + 1, sizeof(void *));
    t->vdata[t->nvdata++] = data;
}

void gluTessEndContour(GLUtesselator *t)
{
    if (!t->inContour) return;
    t->inContour = 0;
    if (t->ncpts > 0) {
        tessAddContour(t->tess, 3, t->cpts, 3 * sizeof(TESSreal), t->ncpts);
        t->ncontours++;
    }
    t->ncpts = 0;
}

void gluTessEndPolygon(GLUtesselator *t)
{
    const TESSreal *verts;
    const TESSindex *vidx;
    const TESSindex *elems;
    int nelems, nverts, i, j, nextra = 0;

    if (!t->inPolygon) return;
    if (t->inContour) gluTessEndContour(t);
    t->inPolygon = 0;
    if (!t->ncontours) return;   /* empty glyph (e.g. space): nothing to do */

    if (!tessTesselate(t->tess, TESS_WINDING_ODD, TESS_POLYGONS, 3, 3, t->hasNormal ? t->normal : NULL)) {
        if (t->error) t->error(GLU_TESS_ERROR);
        return;
    }
    verts = tessGetVertices(t->tess);
    vidx = tessGetVertexIndices(t->tess);
    nverts = tessGetVertexCount(t->tess);
    elems = tessGetElements(t->tess);
    nelems = tessGetElementCount(t->tess);
    if (nelems <= 0 || !t->vertex) return;

    /* storage for vertices created by the tessellator (GLU would need a
       combine callback for these; we simply provide a position) */
    for (i = 0; i < nverts; i++)
        if (vidx[i] == TESS_UNDEF) nextra++;
    if (nextra) {
        t->extra = grow(t->extra, &t->capextra, nverts * 3, sizeof(GLdouble));
        for (i = 0; i < nverts; i++)
            for (j = 0; j < 3; j++) t->extra[i * 3 + j] = verts[i * 3 + j];
    }

    if (t->begin) t->begin(GL_TRIANGLES);
    for (i = 0; i < nelems; i++) {
        const TESSindex *p = &elems[i * 3];
        if (p[0] == TESS_UNDEF || p[1] == TESS_UNDEF || p[2] == TESS_UNDEF) continue;
        for (j = 0; j < 3; j++) {
            TESSindex v = p[j];
            TESSindex orig = vidx[v];
            if (orig != TESS_UNDEF && (int)orig < t->nvdata) t->vertex(t->vdata[orig]);
            else t->vertex(&t->extra[v * 3]);
        }
    }
    if (t->end) t->end();
}
