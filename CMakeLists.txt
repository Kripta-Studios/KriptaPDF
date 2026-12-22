cmake_minimum_required(VERSION 3.22)
project(kret_pdf_engine VERSION 0.1.0 LANGUAGES C)

option(KRET_PDF_NATIVE_ARCH "Enable host CPU tuning (-mcpu=native / -march=native)" ON)
option(KRET_PDF_INSTALL "Enable install rules" ON)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

add_library(kret_pdf_engine
    src/bp_mesh_pat.c
    src/bp_par_flate.c
    src/bp_pdf.c
    src/bp_ps.c
    src/bp_rast.c
    src/bp_render.c
    src/bp_stream.c
    src/bp_fax.c
    src/kripta_fnt_prog.c
    src/kripta_fuentes.c
    src/kripta_cifra.c
)
add_library(kret_pdf_engine::kret_pdf_engine ALIAS kret_pdf_engine)

set_target_properties(kret_pdf_engine PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)

target_include_directories(kret_pdf_engine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

if(APPLE)
    target_compile_definitions(kret_pdf_engine PRIVATE _DARWIN_C_SOURCE)
elseif(UNIX)
    # pread y el resto de POSIX.1-2008: con C_EXTENSIONS OFF, glibc solo declara ISO C
    target_compile_definitions(kret_pdf_engine PRIVATE _POSIX_C_SOURCE=200809L)
endif()

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(kret_pdf_engine PRIVATE
        -Wall
        -Wextra
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-ffast-math>
        $<$<CONFIG:Release>:-fno-finite-math-only>
    )
    if(KRET_PDF_NATIVE_ARCH)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
            target_compile_options(kret_pdf_engine PRIVATE $<$<CONFIG:Release>:-mcpu=native>)
        else()
            target_compile_options(kret_pdf_engine PRIVATE $<$<CONFIG:Release>:-march=native>)
        endif()
    endif()
endif()

target_link_libraries(kret_pdf_engine PRIVATE ZLIB::ZLIB Threads::Threads)
if(NOT WIN32)
    target_link_libraries(kret_pdf_engine PRIVATE m)
endif()

# KX (Kripta Studios, 2026-12-18): libdeflate 1.24 estática opcional para el índice.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/kripta_kx.cmake")

if(KRET_PDF_INSTALL)
    include(GNUInstallDirs)
    install(TARGETS kret_pdf_engine
        EXPORT kret_pdf_engineTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
    install(FILES include/kret_pdf_engine.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT kret_pdf_engineTargets
        NAMESPACE kret_pdf_engine::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/kret_pdf_engine
    )
endif()

# Pruebas, solo si KriptaPDF es el proyecto principal (no se evalúan cuando otro proyecto lo incluye, como el
# adaptador de Arena): `ctest --test-dir build`.
if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    add_executable(kripta_humo tests/humo.c)
    target_link_libraries(kripta_humo PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME humo COMMAND kripta_humo)
    add_executable(kripta_cadenas tests/cadenas.c)
    target_link_libraries(kripta_cadenas PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME cadenas COMMAND kripta_cadenas)
    add_executable(kripta_comentarios tests/comentarios.c)
    target_link_libraries(kripta_comentarios PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME comentarios COMMAND kripta_comentarios)
    add_executable(kripta_extgstate tests/extgstate.c)
    target_link_libraries(kripta_extgstate PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME extgstate COMMAND kripta_extgstate)
    add_executable(kripta_herencia tests/herencia.c)
    target_link_libraries(kripta_herencia PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME herencia COMMAND kripta_herencia)
    add_executable(kripta_tipo4_formas tests/tipo4_formas.c)
    target_link_libraries(kripta_tipo4_formas PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME tipo4_formas COMMAND kripta_tipo4_formas)
    # Incluyen bp_ps.c o bp_mesh_pat.c: se compilan con las mismas opciones que la biblioteca (lo que se prueba es ese
    # código).
    foreach(prueba tipo4_diferencial tipo4_cadenas16 patron_area)
        add_executable(kripta_${prueba} tests/${prueba}.c)
        set_target_properties(kripta_${prueba} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
        target_include_directories(kripta_${prueba} PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,INCLUDE_DIRECTORIES>)
        target_compile_definitions(kripta_${prueba} PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_DEFINITIONS>)
        target_compile_options(kripta_${prueba} PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_OPTIONS>)
        target_link_libraries(kripta_${prueba} PRIVATE kret_pdf_engine::kret_pdf_engine)
        add_test(NAME ${prueba} COMMAND kripta_${prueba})
    endforeach()
    add_executable(kripta_contornos tests/contornos.c)
    target_link_libraries(kripta_contornos PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_contornos PRIVATE m)
    endif()
    add_test(NAME contornos COMMAND kripta_contornos)
    add_executable(kripta_trayectos tests/trayectos.c)
    target_link_libraries(kripta_trayectos PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME trayectos COMMAND kripta_trayectos)
    add_executable(kripta_relleno_caro tests/relleno_caro.c)
    target_link_libraries(kripta_relleno_caro PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_relleno_caro PRIVATE m)
    endif()
    add_test(NAME relleno_caro COMMAND kripta_relleno_caro)
    add_executable(kripta_fondo tests/fondo.c)
    target_link_libraries(kripta_fondo PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME fondo COMMAND kripta_fondo)
    add_executable(kripta_cifrado tests/cifrado.c)
    target_include_directories(kripta_cifrado PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(kripta_cifrado PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME cifrado COMMAND kripta_cifrado)
    add_executable(kripta_jpeg_cmyk tests/jpeg_cmyk.c)
    target_link_libraries(kripta_jpeg_cmyk PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME jpeg_cmyk COMMAND kripta_jpeg_cmyk)
    add_executable(kripta_texto_patron tests/texto_patron.c)
    target_link_libraries(kripta_texto_patron PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME texto_patron COMMAND kripta_texto_patron)
    add_executable(kripta_texto_trazado tests/texto_trazado.c)
    target_link_libraries(kripta_texto_trazado PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME texto_trazado COMMAND kripta_texto_trazado)
    add_executable(kripta_patrones tests/patrones.c)
    target_link_libraries(kripta_patrones PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME patrones COMMAND kripta_patrones)
    add_executable(kripta_numeros tests/numeros.c)
    target_link_libraries(kripta_numeros PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME numeros COMMAND kripta_numeros)
    add_executable(kripta_funciones tests/funciones.c)
    target_link_libraries(kripta_funciones PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_funciones PRIVATE m)
    endif()
    add_test(NAME funciones COMMAND kripta_funciones)
    add_executable(kripta_ingletes tests/ingletes.c)
    target_link_libraries(kripta_ingletes PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME ingletes COMMAND kripta_ingletes)
    add_executable(kripta_guiones tests/guiones.c)
    target_link_libraries(kripta_guiones PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_guiones PRIVATE m)
    endif()
    add_test(NAME guiones COMMAND kripta_guiones)
    add_executable(kripta_puntos tests/puntos.c)
    target_include_directories(kripta_puntos PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(kripta_puntos PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME puntos COMMAND kripta_puntos)
    add_executable(kripta_aplanado tests/aplanado.c)
    target_include_directories(kripta_aplanado PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(kripta_aplanado PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_aplanado PRIVATE m)
    endif()
    add_test(NAME aplanado COMMAND kripta_aplanado)
    add_executable(kripta_estandar tests/estandar.c)
    target_link_libraries(kripta_estandar PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_estandar PRIVATE m)
    endif()
    add_test(NAME estandar COMMAND kripta_estandar)
    add_executable(kripta_grupos tests/grupos.c)
    target_link_libraries(kripta_grupos PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME grupos COMMAND kripta_grupos)
    add_executable(kripta_formularios tests/formularios.c)
    target_link_libraries(kripta_formularios PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME formularios COMMAND kripta_formularios)
    set_tests_properties(formularios PROPERTIES TIMEOUT 300)
    add_executable(kripta_guiones_largos tests/guiones_largos.c)
    target_link_libraries(kripta_guiones_largos PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME guiones_largos COMMAND kripta_guiones_largos)
    add_executable(kripta_herencia_formulario tests/herencia_formulario.c)
    target_link_libraries(kripta_herencia_formulario PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME herencia_formulario COMMAND kripta_herencia_formulario)
    add_executable(kripta_color_inicial tests/color_inicial.c)
    target_link_libraries(kripta_color_inicial PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME color_inicial COMMAND kripta_color_inicial)
    # Incluye bp_rast.c, como tipo4_diferencial con bp_ps.c.
    add_executable(kripta_composicion tests/composicion.c)
    set_target_properties(kripta_composicion PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    target_include_directories(kripta_composicion PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,INCLUDE_DIRECTORIES>)
    target_compile_definitions(kripta_composicion PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_DEFINITIONS>)
    target_compile_options(kripta_composicion PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_OPTIONS>)
    target_link_libraries(kripta_composicion PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME composicion COMMAND kripta_composicion)
    add_executable(kripta_reduccion tests/reduccion.c)
    target_link_libraries(kripta_reduccion PRIVATE kret_pdf_engine::kret_pdf_engine ZLIB::ZLIB)
    if(NOT WIN32)
        target_link_libraries(kripta_reduccion PRIVATE m)
    endif()
    add_test(NAME reduccion COMMAND kripta_reduccion)
    add_executable(kripta_medidas_pagina tests/medidas_pagina.c)
    target_link_libraries(kripta_medidas_pagina PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_medidas_pagina PRIVATE m)
    endif()
    add_test(NAME medidas_pagina COMMAND kripta_medidas_pagina)
    add_executable(kripta_recortes tests/recortes.c)
    target_link_libraries(kripta_recortes PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_recortes PRIVATE m)
    endif()
    add_test(NAME recortes COMMAND kripta_recortes)
    add_executable(kripta_contenido_grande tests/contenido_grande.c)
    target_link_libraries(kripta_contenido_grande PRIVATE kret_pdf_engine::kret_pdf_engine)
    add_test(NAME contenido_grande COMMAND kripta_contenido_grande)
    add_executable(kripta_recortes_curvos tests/recortes_curvos.c)
    target_link_libraries(kripta_recortes_curvos PRIVATE kret_pdf_engine::kret_pdf_engine)
    if(NOT WIN32)
        target_link_libraries(kripta_recortes_curvos PRIVATE m)
    endif()
    add_test(NAME recortes_curvos COMMAND kripta_recortes_curvos)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME comprobar_macros
                 COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/comprobar_macros.py ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
endif()
