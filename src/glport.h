/* glport.h
**
**    Single place that selects the OpenGL headers:
**      - USE_GLES2: OpenGL ES 2.0 through the fixed-function emulation in
**                   src/gles (handhelds, Mali / RK3326, PortMaster)
**      - otherwise: desktop OpenGL + GLU
**
**    This program is free software; you can redistribute it and/or modify
**    it under the terms of the GNU General Public License Version 2 as
**    published by the Free Software Foundation;
*/

#ifndef FOO_GLPORT_H
#define FOO_GLPORT_H

#if defined(USE_GLES2)
#  include "gles/glcompat.h"
#elif defined(__APPLE__)
#  include <OpenGL/gl.h>
#  include <OpenGL/glu.h>
#  include <OpenGL/glext.h>
#  ifndef _GLUfuncptr
     typedef GLvoid (*_GLUfuncptr)(GLvoid);
#  endif
#else
#  ifdef USE_WIN
#    include <windows.h>
#  endif
#  include <GL/gl.h>
#  include <GL/glu.h>
#  include <GL/glext.h>
#endif

#ifndef GL_TEXTURE_CUBE_MAP_ARB
#  define GL_TEXTURE_CUBE_MAP_ARB GL_TEXTURE_CUBE_MAP
#endif

#endif /* FOO_GLPORT_H */
