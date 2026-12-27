# SPDX-License-Identifier: AGPL-3.0-only
# KX: libdeflate 1.24 estática para el índice (K3/K7/K20). Nunca descarga nada.
# Kripta Studios, 2026-12-18 y 2026-12-19. Derivado de Kret-PDF-Engine v0.1.0 (no0bie).
# Orden:
#  1. Con KRIPTA_LIBDEFLATE_HEADER y KRIPTA_LIBDEFLATE_LIBRARY: esa libdeflate.
#  2. Si no, con KRIPTA_LIBDEFLATE_VENDOR (ON por omisión): la copia de third_party/libdeflate (release 1.24
#     sin programs/ ni scripts/; licencia MIT en third_party/libdeflate/COPYING y COPYING.libdeflate), compilada
#     con su propio CMakeLists como biblioteca estática. Es lo que usa el build sin opciones (Arena).
#  3. Si no: build portable sin índice, o error con KRIPTA_REQUIRE_LIBDEFLATE.
# Marcador de disponibilidad en la cabecera privada kripta_kx_build.h y enlace PRIVATE (en estático, CMake lo
# propaga como $<LINK_ONLY:...> a quien enlace kret_pdf_engine). No toca flags del motor.

set(KRIPTA_LIBDEFLATE_HEADER "" CACHE FILEPATH "Ruta absoluta a libdeflate.h (libdeflate 1.24)")
set(KRIPTA_LIBDEFLATE_LIBRARY "" CACHE FILEPATH "Ruta absoluta a la libdeflate estática (.a)")
option(KRIPTA_LIBDEFLATE_VENDOR "Sin rutas: compilar la copia de libdeflate 1.24 de third_party/libdeflate" ON)
option(KRIPTA_REQUIRE_LIBDEFLATE "Error de configuración si no hay libdeflate" OFF)

set(_kx_have 0)
set(_kx_modo "")
set(_kx_ld "${CMAKE_CURRENT_LIST_DIR}/../third_party/libdeflate")
if(KRIPTA_LIBDEFLATE_HEADER OR KRIPTA_LIBDEFLATE_LIBRARY)
  foreach(_kx_var IN ITEMS KRIPTA_LIBDEFLATE_HEADER KRIPTA_LIBDEFLATE_LIBRARY)
    set(_kx_val "${${_kx_var}}")
    if(_kx_val STREQUAL "")
      message(FATAL_ERROR "KX: falta ${_kx_var} (se requieren las dos rutas)")
    endif()
    if(NOT IS_ABSOLUTE "${_kx_val}" OR NOT EXISTS "${_kx_val}" OR IS_DIRECTORY "${_kx_val}")
      message(FATAL_ERROR "KX: ${_kx_var} debe ser un fichero existente con ruta absoluta: ${_kx_val}")
    endif()
  endforeach()
  get_filename_component(_kx_name "${KRIPTA_LIBDEFLATE_HEADER}" NAME)
  if(NOT _kx_name STREQUAL "libdeflate.h")
    message(FATAL_ERROR "KX: KRIPTA_LIBDEFLATE_HEADER debe apuntar a libdeflate.h")
  endif()
  file(STRINGS "${KRIPTA_LIBDEFLATE_HEADER}" _kx_ver REGEX "^#define[ \t]+LIBDEFLATE_VERSION_STRING")
  if(NOT _kx_ver MATCHES "\"1\\.24\"")
    message(FATAL_ERROR "KX: se requiere libdeflate 1.24 (encontrado: ${_kx_ver})")
  endif()
  if(NOT KRIPTA_LIBDEFLATE_LIBRARY MATCHES "\\.(a|lib)$")
    message(FATAL_ERROR "KX: KRIPTA_LIBDEFLATE_LIBRARY debe ser una biblioteca estática")
  endif()
  set(_kx_have 1)
  set(_kx_modo "rutas")
elseif(KRIPTA_LIBDEFLATE_VENDOR AND EXISTS "${_kx_ld}/CMakeLists.txt" AND EXISTS "${_kx_ld}/libdeflate.h")
  file(STRINGS "${_kx_ld}/libdeflate.h" _kx_ver REGEX "^#define[ \t]+LIBDEFLATE_VERSION_STRING")
  if(NOT _kx_ver MATCHES "\"1\\.24\"")
    message(FATAL_ERROR "KX: third_party/libdeflate no es la 1.24 (encontrado: ${_kx_ver})")
  endif()
  # Opciones de libdeflate: solo la estática. Su CMakeLists pide CMake 3.10 (CMP0077 OLD, option() ignoraría
  # las variables normales): CMP0077 NEW por omisión para ese subdirectorio.
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(LIBDEFLATE_BUILD_STATIC_LIB ON)
  set(LIBDEFLATE_BUILD_SHARED_LIB OFF)
  set(LIBDEFLATE_BUILD_GZIP OFF)
  set(LIBDEFLATE_BUILD_TESTS OFF)
  add_subdirectory("${_kx_ld}" "${CMAKE_CURRENT_BINARY_DIR}/kripta_libdeflate" EXCLUDE_FROM_ALL)
  if(NOT TARGET libdeflate::libdeflate_static)
    message(FATAL_ERROR "KX: la copia de libdeflate no definió libdeflate::libdeflate_static")
  endif()
  if(MINGW) # como el motor: GCC no alinea la pila a 32 bytes en Windows
    target_compile_options(libdeflate_static PRIVATE -Wa,-muse-unaligned-vector-move)
  endif()
  set(_kx_have 1)
  set(_kx_modo "copia")
elseif(KRIPTA_REQUIRE_LIBDEFLATE)
  message(FATAL_ERROR "KX: sin libdeflate (ni rutas ni third_party/libdeflate) y KRIPTA_REQUIRE_LIBDEFLATE=ON")
else()
  message(STATUS "KX: sin libdeflate: build portable sin índice (K3/K7/K20 desactivados).")
endif()

set(_kx_gen "${CMAKE_CURRENT_BINARY_DIR}/kripta_kx_gen")
file(CONFIGURE OUTPUT "${_kx_gen}/kripta_kx_build.h"
     CONTENT "/* Generado por cmake/kripta_kx.cmake; no editar. */\n#ifndef KRIPTA_KX_BUILD_H\n#define KRIPTA_KX_BUILD_H\n#define KRIPTA_HAVE_LIBDEFLATE @_kx_have@\n#endif\n"
     @ONLY)
target_include_directories(kret_pdf_engine PRIVATE "${_kx_gen}")

if(_kx_modo STREQUAL "rutas")
  get_filename_component(_kx_inc "${KRIPTA_LIBDEFLATE_HEADER}" DIRECTORY)
  target_include_directories(kret_pdf_engine PRIVATE "${_kx_inc}")
  target_link_libraries(kret_pdf_engine PRIVATE "${KRIPTA_LIBDEFLATE_LIBRARY}")
  message(STATUS "KX: libdeflate 1.24 enlazada (rutas); índice activo en Mac arm64 y Linux x86_64/arm64 (src/kripta_profile.h).")
elseif(_kx_modo STREQUAL "copia")
  # BUILD_INTERFACE: el export de instalación de kret_pdf_engine no arrastra el objetivo de libdeflate.
  target_link_libraries(kret_pdf_engine PRIVATE $<BUILD_INTERFACE:libdeflate::libdeflate_static>)
  message(STATUS "KX: libdeflate 1.24 enlazada (copia en third_party/libdeflate); índice activo en Mac arm64 y Linux x86_64/arm64 (src/kripta_profile.h).")
endif()
