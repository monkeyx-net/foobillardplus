cmake_minimum_required(VERSION 3.16)
project(foobillardplus VERSION 3.43 LANGUAGES C)

include(GNUInstallDirs)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(FOO_GLES2      "Render through OpenGL ES 2.0 (required for Mali/RK3326 handhelds)" OFF)
option(FOO_SOUND      "Enable sound via SDL2_mixer"                                         ON)
option(FOO_NETWORK    "Enable network play via SDL2_net"                                    OFF)
option(FOO_TOUCH      "Enable touchscreen-friendly UI"                                      OFF)
option(FOO_PORTMASTER "PortMaster/handheld build: GLES2, gamepad defaults, low-res UI, data next to binary" OFF)
option(FOO_WERROR     "Treat compiler warnings as errors"                                   OFF)
set(FOO_DATA_DIR "" CACHE STRING "Absolute data directory compiled into the binary (empty = autodetect)")

if(FOO_PORTMASTER)
  set(FOO_GLES2 ON CACHE BOOL "" FORCE)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2     REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(PNG      REQUIRED IMPORTED_TARGET libpng)
if(FOO_SOUND)
  pkg_check_modules(SDL2_MIXER REQUIRED IMPORTED_TARGET SDL2_mixer)
endif()
if(FOO_NETWORK)
  pkg_check_modules(SDL2_NET REQUIRED IMPORTED_TARGET SDL2_net)
endif()

if(FOO_GLES2)
  pkg_check_modules(GLESV2 REQUIRED IMPORTED_TARGET glesv2)
else()
  set(OpenGL_GL_PREFERENCE LEGACY)
  find_package(OpenGL REQUIRED COMPONENTS OpenGL)
  pkg_check_modules(GLU REQUIRED IMPORTED_TARGET glu)
endif()

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------
file(GLOB FOO_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.c)
if(FOO_GLES2)
  file(GLOB FOO_TESS_SOURCES ${CMAKE_SOURCE_DIR}/src/gles/libtess2/*.c)
  add_library(foo_tess STATIC ${FOO_TESS_SOURCES})
  target_include_directories(foo_tess PUBLIC ${CMAKE_SOURCE_DIR}/src/gles/libtess2)
  list(APPEND FOO_SOURCES
    ${CMAKE_SOURCE_DIR}/src/gles/glcompat.c
    ${CMAKE_SOURCE_DIR}/src/gles/glucompat.c)
endif()

add_executable(foobillardplus ${FOO_SOURCES})
target_include_directories(foobillardplus PRIVATE ${CMAKE_SOURCE_DIR}/src)

target_compile_definitions(foobillardplus PRIVATE
  NO_NV_BUMPREF NO_NV_FRESNEL)
if(FOO_SOUND)
  target_compile_definitions(foobillardplus PRIVATE USE_SOUND)
  target_link_libraries(foobillardplus PRIVATE PkgConfig::SDL2_MIXER)
endif()
if(FOO_NETWORK)
  target_compile_definitions(foobillardplus PRIVATE NETWORKING)
  target_link_libraries(foobillardplus PRIVATE PkgConfig::SDL2_NET)
endif()
if(FOO_TOUCH)
  target_compile_definitions(foobillardplus PRIVATE TOUCH)
endif()
if(FOO_PORTMASTER)
  # shared-memory GPUs: cap textures at 1024 (FOO_MAX_TEXTURE_SIZE overrides at runtime)
  target_compile_definitions(foobillardplus PRIVATE PORTMASTER FGL_MAX_TEXTURE_SIZE=1024)
endif()
if(FOO_DATA_DIR)
  target_compile_definitions(foobillardplus PRIVATE DATA_DIRECTORY="${FOO_DATA_DIR}" USE_DEBIAN)
endif()

if(FOO_GLES2)
  target_compile_definitions(foobillardplus PRIVATE USE_GLES2)
  target_include_directories(foobillardplus PRIVATE ${CMAKE_SOURCE_DIR}/src/gles)
  target_link_libraries(foobillardplus PRIVATE foo_tess PkgConfig::GLESV2)
else()
  target_link_libraries(foobillardplus PRIVATE OpenGL::GL PkgConfig::GLU)
endif()

target_link_libraries(foobillardplus PRIVATE
  PkgConfig::SDL2 PkgConfig::FREETYPE PkgConfig::PNG m)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(foobillardplus PRIVATE -Wall -Wextra
    -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers)
  if(FOO_WERROR)
    target_compile_options(foobillardplus PRIVATE -Werror)
  endif()
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS foobillardplus RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(FOO_DATA_DIR)
  install(DIRECTORY ${CMAKE_SOURCE_DIR}/data/ DESTINATION ${FOO_DATA_DIR})
endif()
