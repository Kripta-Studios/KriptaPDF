cmake_minimum_required(VERSION 3.22)
project(kret_pdf_engine VERSION 0.1.0 LANGUAGES C)

option(KRET_PDF_NATIVE_ARCH "Enable host CPU tuning (-mcpu=native / -march=native)" ON)
option(KRET_PDF_INSTALL "Enable install rules" ON)

find_package(ZLIB REQUIRED)
if(WIN32)
    # Con mingw-w64: el motor usa vectores y ensamblador de GNU C, que MSVC no admite. Los hilos, con src/windows/pthread.h.
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang|GNU" OR MSVC)
        message(FATAL_ERROR "En Windows, KriptaPDF se compila con GCC de mingw-w64")
    endif()
else()
    find_package(Threads REQUIRED)
endif()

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
    src/kripta_axial.c
    src/kripta_cal.c
    src/kripta_cifra.c
    src/kripta_cmyk.c
    src/kripta_inflado.c
    src/kripta_jbig2.c
    src/kripta_jpx.c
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
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # En C11 estricto, glibc 2.36 solo expone MAP_ANONYMOUS con las extensiones habituales.
        target_compile_definitions(kret_pdf_engine PRIVATE _DEFAULT_SOURCE)
    endif()
elseif(WIN32)
    target_sources(kret_pdf_engine PRIVATE src/windows/kripta_hilos_windows.c
        src/windows/libm/kripta_libm_windows.c src/windows/libm/kripta_libm_sse2.c src/windows/libm/kripta_libm_fma.c)
    # exp, pow, hypot… con las cuentas de glibc: mismos dibujos que en Linux. Sin -ffast-math, que las desharía. La variante con
    # FMA solo se llama si el procesador lo tiene.
    set_source_files_properties(src/windows/libm/kripta_libm_windows.c PROPERTIES
        COMPILE_OPTIONS "-O2;-fno-fast-math;-ffp-contract=off;-fno-builtin")
    set_source_files_properties(src/windows/libm/kripta_libm_sse2.c PROPERTIES
        COMPILE_OPTIONS "-O2;-fno-fast-math;-ffp-contract=off")
    set_source_files_properties(src/windows/libm/kripta_libm_fma.c PROPERTIES
        COMPILE_OPTIONS "-O2;-fno-fast-math;-ffp-contract=fast;-mfma;-mavx2")
    # PUBLIC: quien use bp_internal.h (KriptaView) tiene que ver los mismos cerrojos
    target_include_directories(kret_pdf_engine BEFORE PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/windows>)
    # Windows 10; ficheros de más de 2 GiB; printf de C99; y las funciones de POSIX que -std=c11 esconde
    target_compile_definitions(kret_pdf_engine PRIVATE
        _WIN32_WINNT=0x0A00 _FILE_OFFSET_BITS=64 __USE_MINGW_ANSI_STDIO=1 _POSIX_C_SOURCE=200809L _POSIX_THREAD_SAFE_FUNCTIONS=200809L)
    # GCC no alinea la pila a 32 bytes en Windows (fallo 54412): que el ensamblador use siempre la forma sin alinear, que
    # cuesta lo mismo cuando la dirección sí lo está.
    target_compile_options(kret_pdf_engine PRIVATE -Wa,-muse-unaligned-vector-move)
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

target_link_libraries(kret_pdf_engine PRIVATE ZLIB::ZLIB)
if(NOT WIN32)
    target_link_libraries(kret_pdf_engine PRIVATE Threads::Threads m)
endif()

# KX (Kripta Studios, 2026-12-18): libdeflate 1.24 estática, opcional.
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

    # tests/<nombre>.c. Con FUENTE_PRIVADA, la prueba incluye archivos de src/ y se compila con las mismas opciones que
    # la biblioteca: lo que se prueba es ese código.
    function(kripta_prueba nombre)
        cmake_parse_arguments(PARSE_ARGV 1 P "FUENTE_PRIVADA" "" "")
        set(prueba kripta_${nombre})
        add_executable(${prueba} tests/${nombre}.c)
        target_link_libraries(${prueba} PRIVATE kret_pdf_engine::kret_pdf_engine)
        if(WIN32)
            target_include_directories(${prueba} BEFORE PRIVATE tests/windows)
            target_link_options(${prueba} PRIVATE -static -Wl,--stack,8388608) # la pila de Linux; la de Windows es de 1 MiB
        else()
            target_link_libraries(${prueba} PRIVATE m)
        endif()
        if(P_FUENTE_PRIVADA)
            set_target_properties(${prueba} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
            target_include_directories(${prueba} PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,INCLUDE_DIRECTORIES>)
            target_compile_definitions(${prueba} PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_DEFINITIONS>)
            target_compile_options(${prueba} PRIVATE $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_OPTIONS>)
        endif()
        add_test(NAME ${nombre} COMMAND ${prueba})
    endfunction()

    foreach(nombre IN ITEMS
            humo cadenas comentarios extgstate herencia tipo4_formas contornos trayectos relleno_caro fondo jpeg_cmyk jpeg_fin
            texto_patron texto_trazado patrones patrones_torre patron_curvas numeros ingletes guiones estandar grupos formularios reduccion
            medidas_pagina recortes contenido_grande recortes_curvos funciones objstm objstm_parte ciclos reparar guiones_largos guiones_lejanos mascaras_repetidas
            herencia_formulario color_inicial tintas_imagen recortes_varios recortes_pisos jbig2 jpx documentos
            fuentes mascara_fina origen_sombreado mascara_imagen trazo_deformado cmyk cal guiones_esquinas remates rectas_sueltas plano
            trazos_a_tope trazos_remates patron_moldes patron_fino tramas tramas_grandes trazos_limites patron_pisadas patron_moldes_coste trazo_bandas diccionarios_anchos limites_paginas jpx_tintas jbig2_pdf espacios_defecto tinta_none espacio_lab sombreado_funcion jpeg_espacios matte imagen_linea filtro_desconocido capas_recorte texturas_al_acabar type3_patron relleno_trazo listas_releidas caja_sin_area cff_predefinidos codigo_sin_nombre tounicode_identidad jpeg_progresivo clave_color jpeg_cortado lienzo_fuera trazo_un_objeto sombreado_caja imagen_ampliada imagen_azar imagen_enorme imagen_filas imagen_recorte tope_imagenes mallas5 pila_honda grupos_recursos limites_estado limites_repetidos recorte_sombreado horizonte programas_fuente type3_faltas cmap_incrustado cmap_predefinido texto_modos texto_diminuto trazo_fino_alfa trazo_vuelta trazos_ejes guiones_finos patron_fundido patron_rejilla capas_estado anot_banderas anot_dibujadas tipo4_hondo mallas_banderas perfil_icc devicen_tintas estructura fax_eol muestras_filtro imagen_nitida imagen_tramas topes_norma borde_caja recorte_suave)
        kripta_prueba(${nombre})
    endforeach()
    foreach(nombre IN ITEMS
            tipo4_diferencial tipo4_cadenas16 patron_area patron_piezas composicion cifrado puntos aplanado piezas
            predictores indice_paginas fichas pagina_grupo ventanas patron_periodo jbig2_cuotas plantillas_contenido inflado conversion paginas_encadenadas minimos
            jpeg_lectores prioridad_hilos tablas_color)
        kripta_prueba(${nombre} FUENTE_PRIVADA)
    endforeach()
    target_link_libraries(kripta_reduccion PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_predictores PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_tope_imagenes PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_imagen_ampliada PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_imagen_filas PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_limites_repetidos PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_fichas PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_inflado PRIVATE ZLIB::ZLIB)
    kripta_prueba(relleno_repeticiones FUENTE_PRIVADA)
    kripta_prueba(relleno_union FUENTE_PRIVADA)
    set_tests_properties(formularios PROPERTIES TIMEOUT 300)
    set_tests_properties(diccionarios_anchos PROPERTIES TIMEOUT 60)
    # Con ASan, que lo liberado se rellene entero: la malla de la caché se lee con instrucciones que ASan no mira.
    set_tests_properties(mallas5 PROPERTIES ENVIRONMENT "ASAN_OPTIONS=$ENV{ASAN_OPTIONS}:max_free_fill_size=100000000")
    # Escribe sus caras en la carpeta de trabajo: en una suya, que la prueba «fuentes» usa otras con los mismos nombres.
    kripta_prueba(recorte_texto)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/recorte_texto)
    set_tests_properties(recorte_texto PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/recorte_texto)

    # El motor sin las capas de kripta_profile.h, como en las plataformas que no las tienen, también compila.
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        add_test(NAME sin_capas
                 COMMAND ${CMAKE_C_COMPILER} -std=c11 -fsyntax-only -Wall -Wextra -DKRIPTA_BASELINE
                         "-D$<JOIN:$<TARGET_PROPERTY:kret_pdf_engine,COMPILE_DEFINITIONS>,;-D>"
                         "-I$<JOIN:$<TARGET_PROPERTY:kret_pdf_engine,INCLUDE_DIRECTORIES>,;-I>"
                         $<TARGET_PROPERTY:kret_pdf_engine,COMPILE_OPTIONS>
                         $<TARGET_PROPERTY:kret_pdf_engine,SOURCES>
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
                 COMMAND_EXPAND_LISTS)
    endif()
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME comprobar_macros
                 COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/comprobar_macros.py ${CMAKE_CURRENT_SOURCE_DIR})
    endif()
endif()
