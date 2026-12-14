/* glcompat.h
**
**    OpenGL ES 2.0 back-end for Foobillard++
**
**    Foobillard++ was written against the OpenGL 1.x fixed-function pipeline
**    (immediate mode, display lists, client arrays, fixed lighting, texgen).
**    OpenGL ES 2.0 - the only API available on Mali GPUs such as the one in
**    the RK3326 - has none of that.  This header maps the subset of the
**    legacy API the game uses onto a small shader-based renderer
**    (glcompat.c), so the game code keeps its structure while the binary
**    links against libGLESv2 only.
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#ifndef FOO_GLCOMPAT_H
#define FOO_GLCOMPAT_H

#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef double GLdouble;
typedef double GLclampd;

#ifndef APIENTRY
#define APIENTRY GL_APIENTRY
#endif

/* ----------------------------------------------------------------------
 * Desktop GL enums the game uses that GLES2 does not define
 * ---------------------------------------------------------------------- */
#define GL_QUADS                          0x0007
#define GL_POLYGON                        0x0009

#define GL_CURRENT_BIT                    0x00000001

#define GL_MODELVIEW                      0x1700
#define GL_PROJECTION                     0x1701
#define GL_TEXTURE                        0x1702
#define GL_MODELVIEW_MATRIX               0x0BA6
#define GL_PROJECTION_MATRIX              0x0BA7

#define GL_COMPILE                        0x1300
#define GL_COMPILE_AND_EXECUTE            0x1301

#define GL_VERTEX_ARRAY                   0x8074
#define GL_NORMAL_ARRAY                   0x8075
#define GL_COLOR_ARRAY                    0x8076
#define GL_TEXTURE_COORD_ARRAY            0x8078

#define GL_LIGHTING                       0x0B50
#define GL_LIGHT0                         0x4000
#define GL_LIGHT1                         0x4001
#define GL_AMBIENT                        0x1200
#define GL_DIFFUSE                        0x1201
#define GL_SPECULAR                       0x1202
#define GL_POSITION                       0x1203
#define GL_EMISSION                       0x1600
#define GL_SHININESS                      0x1601
#define GL_AMBIENT_AND_DIFFUSE            0x1602
#define GL_COLOR_MATERIAL                 0x0B57
#define GL_LIGHT_MODEL_AMBIENT            0x0B53
#define GL_NORMALIZE                      0x0BA1
#define GL_SMOOTH                         0x1D01
#define GL_FLAT                           0x1D00

#define GL_FOG                            0x0B60
#define GL_FOG_DENSITY                    0x0B62
#define GL_FOG_START                      0x0B63
#define GL_FOG_END                        0x0B64
#define GL_FOG_MODE                       0x0B65
#define GL_FOG_COLOR                      0x0B66
#define GL_FOG_HINT                       0x0C54
#define GL_LINEAR_FOG                     GL_LINEAR
#define GL_PERSPECTIVE_CORRECTION_HINT    0x0C50
#define GL_LINE_SMOOTH_HINT               0x0C52

#define GL_TEXTURE_ENV                    0x2300
#define GL_TEXTURE_ENV_MODE               0x2200
#define GL_MODULATE                       0x2100
#define GL_DECAL                          0x2101
#define GL_ADD                            0x0104
#define GL_COMBINE                        0x8570
#define GL_COMBINE_ARB                    0x8570
#define GL_COMBINE_RGB                    0x8571
#define GL_COMBINE_RGB_ARB                0x8571
#define GL_SOURCE0_RGB_ARB                0x8580
#define GL_SOURCE1_RGB_ARB                0x8581
#define GL_PREVIOUS_ARB                   0x8578
#define GL_DOT3_RGB_ARB                   0x86AE

#define GL_S                              0x2000
#define GL_T                              0x2001
#define GL_R                              0x2002
#define GL_Q                              0x2003
#define GL_TEXTURE_GEN_S                  0x0C60
#define GL_TEXTURE_GEN_T                  0x0C61
#define GL_TEXTURE_GEN_R                  0x0C62
#define GL_TEXTURE_GEN_Q                  0x0C63
#define GL_TEXTURE_GEN_MODE               0x2500
#define GL_OBJECT_PLANE                   0x2501
#define GL_EYE_PLANE                      0x2502
#define GL_EYE_LINEAR                     0x2400
#define GL_OBJECT_LINEAR                  0x2401
#define GL_SPHERE_MAP                     0x2402
#define GL_NORMAL_MAP                     0x8511
#define GL_REFLECTION_MAP                 0x8512
#define GL_REFLECTION_MAP_ARB             0x8512

#define GL_CLAMP                          0x2900
#define GL_TEXTURE_WRAP_R                 0x8072
#define GL_TEXTURE_BASE_LEVEL             0x813C
#define GL_TEXTURE_MAX_LEVEL              0x813D
#define GL_RGB8                           0x8051
#define GL_RGBA8                          0x8058

#define GL_TEXTURE_CUBE_MAP_ARB                0x8513
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB     0x8515
#define GL_TEXTURE_CUBE_MAP_NEGATIVE_X_ARB     0x8516
#define GL_TEXTURE_CUBE_MAP_POSITIVE_Y_ARB     0x8517
#define GL_TEXTURE_CUBE_MAP_NEGATIVE_Y_ARB     0x8518
#define GL_TEXTURE_CUBE_MAP_POSITIVE_Z_ARB     0x8519
#define GL_TEXTURE_CUBE_MAP_NEGATIVE_Z_ARB     0x851A
#define GL_TEXTURE0_ARB                   0x84C0
#define GL_TEXTURE1_ARB                   0x84C1
#define GL_TEXTURE2_ARB                   0x84C2
#define GL_TEXTURE3_ARB                   0x84C3

#define GL_POINT                          0x1B00
#define GL_LINE                           0x1B01
#define GL_FILL                           0x1B02
#define GL_LINE_SMOOTH                    0x0B20
#define GL_LINE_STIPPLE                   0x0B24
#define GL_MULTISAMPLE                    0x809D
#define GL_MULTISAMPLE_ARB                0x809D
#define GL_AUX_BUFFERS                    0x0C00
#define GL_PACK_ALIGNMENT_COMPAT          GL_PACK_ALIGNMENT

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT     0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

/* ----------------------------------------------------------------------
 * GLU subset (implemented in glucompat.c)
 * ---------------------------------------------------------------------- */
#define GLU_TESS_BEGIN                    100100
#define GLU_TESS_VERTEX                   100101
#define GLU_TESS_END                      100102
#define GLU_TESS_ERROR                    100103
#define GLU_TESS_EDGE_FLAG                100104
#define GLU_TESS_COMBINE                  100105

typedef struct GLUtesselator GLUtesselator;
typedef struct GLUtesselator GLUtesselatorObj;
typedef struct GLUquadric GLUquadric;
typedef void (*_GLUfuncptr)(void);

const GLubyte *gluErrorString(GLenum error);
GLint gluBuild2DMipmaps(GLenum target, GLint internalFormat, GLsizei width, GLsizei height,
                        GLenum format, GLenum type, const void *data);
GLint gluProject(GLdouble objX, GLdouble objY, GLdouble objZ,
                 const GLdouble *model, const GLdouble *proj, const GLint *view,
                 GLdouble *winX, GLdouble *winY, GLdouble *winZ);
GLUtesselator *gluNewTess(void);
void gluDeleteTess(GLUtesselator *tess);
void gluTessCallback(GLUtesselator *tess, GLenum which, _GLUfuncptr fn);
void gluTessNormal(GLUtesselator *tess, GLdouble x, GLdouble y, GLdouble z);
void gluTessBeginPolygon(GLUtesselator *tess, void *data);
void gluTessBeginContour(GLUtesselator *tess);
void gluTessVertex(GLUtesselator *tess, GLdouble *location, void *data);
void gluTessEndContour(GLUtesselator *tess);
void gluTessEndPolygon(GLUtesselator *tess);

/* ----------------------------------------------------------------------
 * Emulated entry points
 * ---------------------------------------------------------------------- */
void fgl_Init(void);
void fgl_Shutdown(void);

void fgl_Enable(GLenum cap);
void fgl_Disable(GLenum cap);
GLboolean fgl_IsEnabled(GLenum cap);
void fgl_EnableClientState(GLenum array);
void fgl_DisableClientState(GLenum array);
void fgl_ClientActiveTexture(GLenum unit);
void fgl_ActiveTexture(GLenum unit);

void fgl_VertexPointer(GLint size, GLenum type, GLsizei stride, const void *ptr);
void fgl_NormalPointer(GLenum type, GLsizei stride, const void *ptr);
void fgl_ColorPointer(GLint size, GLenum type, GLsizei stride, const void *ptr);
void fgl_TexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *ptr);
void fgl_DrawArrays(GLenum mode, GLint first, GLsizei count);
void fgl_DrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices);

void fgl_GenBuffers(GLsizei n, GLuint *buffers);
void fgl_DeleteBuffers(GLsizei n, const GLuint *buffers);
void fgl_BindBuffer(GLenum target, GLuint buffer);
void fgl_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage);

void fgl_Begin(GLenum mode);
void fgl_End(void);
void fgl_Vertex3f(GLfloat x, GLfloat y, GLfloat z);
void fgl_Vertex2f(GLfloat x, GLfloat y);
void fgl_Normal3f(GLfloat x, GLfloat y, GLfloat z);
void fgl_TexCoord2f(GLfloat s, GLfloat t);
void fgl_TexCoord2s(GLshort s, GLshort t);
void fgl_Color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void fgl_Color3f(GLfloat r, GLfloat g, GLfloat b);
void fgl_Color3ub(GLubyte r, GLubyte g, GLubyte b);
void fgl_Color4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a);

void fgl_MatrixMode(GLenum mode);
void fgl_LoadIdentity(void);
void fgl_LoadMatrixf(const GLfloat *m);
void fgl_MultMatrixf(const GLfloat *m);
void fgl_PushMatrix(void);
void fgl_PopMatrix(void);
void fgl_Translatef(GLfloat x, GLfloat y, GLfloat z);
void fgl_Rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z);
void fgl_Scalef(GLfloat x, GLfloat y, GLfloat z);
void fgl_Frustum(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f);
void fgl_Ortho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f);

GLuint fgl_GenLists(GLsizei range);
void fgl_NewList(GLuint list, GLenum mode);
void fgl_EndList(void);
void fgl_CallList(GLuint list);
void fgl_DeleteLists(GLuint list, GLsizei range);
GLboolean fgl_IsList(GLuint list);

void fgl_Materialf(GLenum face, GLenum pname, GLfloat param);
void fgl_Materialfv(GLenum face, GLenum pname, const GLfloat *params);
void fgl_ColorMaterial(GLenum face, GLenum mode);
void fgl_Lightfv(GLenum light, GLenum pname, const GLfloat *params);
void fgl_Lightf(GLenum light, GLenum pname, GLfloat param);
void fgl_LightModelfv(GLenum pname, const GLfloat *params);
void fgl_ShadeModel(GLenum mode);
void fgl_Fogf(GLenum pname, GLfloat param);
void fgl_Fogi(GLenum pname, GLint param);
void fgl_Fogfv(GLenum pname, const GLfloat *params);

void fgl_TexEnvi(GLenum target, GLenum pname, GLint param);
void fgl_TexEnvf(GLenum target, GLenum pname, GLfloat param);
void fgl_TexGeni(GLenum coord, GLenum pname, GLint param);
void fgl_TexGenfv(GLenum coord, GLenum pname, const GLfloat *params);
void fgl_BindTexture(GLenum target, GLuint texture);
void fgl_DeleteTextures(GLsizei n, const GLuint *textures);
void fgl_TexParameteri(GLenum target, GLenum pname, GLint param);
void fgl_TexParameterf(GLenum target, GLenum pname, GLfloat param);
void fgl_TexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width,
                    GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels);
void fgl_CopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset,
                           GLint x, GLint y, GLsizei width, GLsizei height);

void fgl_BlendFunc(GLenum sfactor, GLenum dfactor);
void fgl_DepthMask(GLboolean flag);
void fgl_DepthFunc(GLenum func);
void fgl_CullFace(GLenum mode);
void fgl_FrontFace(GLenum mode);
void fgl_PolygonMode(GLenum face, GLenum mode);
void fgl_PolygonOffset(GLfloat factor, GLfloat units);
void fgl_LineWidth(GLfloat width);
void fgl_LineStipple(GLint factor, GLushort pattern);
void fgl_Hint(GLenum target, GLenum mode);
void fgl_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a);
void fgl_Clear(GLbitfield mask);
void fgl_ClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void fgl_Viewport(GLint x, GLint y, GLsizei w, GLsizei h);
void fgl_PushAttrib(GLbitfield mask);
void fgl_PopAttrib(void);

void fgl_GetFloatv(GLenum pname, GLfloat *params);
void fgl_GetDoublev(GLenum pname, GLdouble *params);
void fgl_GetIntegerv(GLenum pname, GLint *params);
const GLubyte *fgl_GetString(GLenum name);
void fgl_ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *pixels);

#ifndef FGL_IMPLEMENTATION
#define glEnable              fgl_Enable
#define glDisable             fgl_Disable
#define glIsEnabled           fgl_IsEnabled
#define glEnableClientState   fgl_EnableClientState
#define glDisableClientState  fgl_DisableClientState
#define glClientActiveTexture fgl_ClientActiveTexture
#define glClientActiveTextureARB fgl_ClientActiveTexture
#define glActiveTexture       fgl_ActiveTexture
#define glActiveTextureARB    fgl_ActiveTexture
#define glVertexPointer       fgl_VertexPointer
#define glNormalPointer       fgl_NormalPointer
#define glColorPointer        fgl_ColorPointer
#define glTexCoordPointer     fgl_TexCoordPointer
#define glDrawArrays          fgl_DrawArrays
#define glDrawElements        fgl_DrawElements
#define glGenBuffers          fgl_GenBuffers
#define glDeleteBuffers       fgl_DeleteBuffers
#define glBindBuffer          fgl_BindBuffer
#define glBufferData          fgl_BufferData
#define glBegin               fgl_Begin
#define glEnd                 fgl_End
#define glVertex3f            fgl_Vertex3f
#define glVertex2f            fgl_Vertex2f
#define glNormal3f            fgl_Normal3f
#define glTexCoord2f          fgl_TexCoord2f
#define glTexCoord2s          fgl_TexCoord2s
#define glColor4f             fgl_Color4f
#define glColor3f             fgl_Color3f
#define glColor3ub            fgl_Color3ub
#define glColor4ub            fgl_Color4ub
#define glMatrixMode          fgl_MatrixMode
#define glLoadIdentity        fgl_LoadIdentity
#define glLoadMatrixf         fgl_LoadMatrixf
#define glMultMatrixf         fgl_MultMatrixf
#define glPushMatrix          fgl_PushMatrix
#define glPopMatrix           fgl_PopMatrix
#define glTranslatef          fgl_Translatef
#define glRotatef             fgl_Rotatef
#define glScalef              fgl_Scalef
#define glFrustum             fgl_Frustum
#define glOrtho               fgl_Ortho
#define glGenLists            fgl_GenLists
#define glNewList             fgl_NewList
#define glEndList             fgl_EndList
#define glCallList            fgl_CallList
#define glDeleteLists         fgl_DeleteLists
#define glIsList              fgl_IsList
#define glMaterialf           fgl_Materialf
#define glMaterialfv          fgl_Materialfv
#define glColorMaterial       fgl_ColorMaterial
#define glLightfv             fgl_Lightfv
#define glLightf              fgl_Lightf
#define glLightModelfv        fgl_LightModelfv
#define glShadeModel          fgl_ShadeModel
#define glFogf                fgl_Fogf
#define glFogi                fgl_Fogi
#define glFogfv               fgl_Fogfv
#define glTexEnvi             fgl_TexEnvi
#define glTexEnvf             fgl_TexEnvf
#define glTexGeni             fgl_TexGeni
#define glTexGenfv            fgl_TexGenfv
#define glBindTexture         fgl_BindTexture
#define glDeleteTextures      fgl_DeleteTextures
#define glTexParameteri       fgl_TexParameteri
#define glTexParameterf       fgl_TexParameterf
#define glTexImage2D          fgl_TexImage2D
#define glCopyTexSubImage2D   fgl_CopyTexSubImage2D
#define glBlendFunc           fgl_BlendFunc
#define glDepthMask           fgl_DepthMask
#define glDepthFunc           fgl_DepthFunc
#define glCullFace            fgl_CullFace
#define glFrontFace           fgl_FrontFace
#define glPolygonMode         fgl_PolygonMode
#define glPolygonOffset       fgl_PolygonOffset
#define glLineWidth           fgl_LineWidth
#define glLineStipple         fgl_LineStipple
#define glHint                fgl_Hint
#define glColorMask           fgl_ColorMask
#define glClear               fgl_Clear
#define glClearColor          fgl_ClearColor
#define glViewport            fgl_Viewport
#define glPushAttrib          fgl_PushAttrib
#define glPopAttrib           fgl_PopAttrib
#define glGetFloatv           fgl_GetFloatv
#define glGetDoublev          fgl_GetDoublev
#define glGetIntegerv         fgl_GetIntegerv
#define glGetString           fgl_GetString
#define glReadPixels          fgl_ReadPixels
#endif /* FGL_IMPLEMENTATION */

#ifdef __cplusplus
}
#endif

#endif /* FOO_GLCOMPAT_H */
