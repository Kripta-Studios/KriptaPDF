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
    src/patrones/bp_mesh_pat.c
    src/flujos/bp_par_flate.c
    src/documento/bp_pdf.c
    src/funciones/bp_ps.c
    src/dibujo/bp_rast.c
    src/contenido/bp_render.c
    src/flujos/bp_stream.c
    src/imagen/bp_fax.c
    src/fuentes/kripta_fnt_prog.c
    src/fuentes/kripta_fuentes.c
    src/sistema/kripta_arm.c
    src/funciones/kripta_axial.c
    src/color/kripta_cal.c
    src/documento/kripta_cifra.c
    src/color/kripta_cmyk.c
    src/flujos/kripta_inflado.c
    src/imagen/kripta_jbig2.c
    src/imagen/kripta_jpx.c
    src/sistema/kripta_pila.c
    src/sistema/kripta_reserva.c
    src/sistema/kripta_x86.c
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

option(BP_TROZOS "PDF de memoria que aún se está bajando (la web)" ${EMSCRIPTEN})
if(BP_TROZOS)
    target_compile_definitions(kret_pdf_engine PUBLIC BP_TROZOS)
endif()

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
        src/windows/libm/kripta_libm_windows.c src/windows/libm/kripta_libm_sse2.c src/windows/libm/kripta_libm_fma.c
        src/windows/libm/sin_data.c)
    # exp, pow, hypot… con las cuentas de glibc: mismos dibujos que en Linux. Sin -ffast-math, que las desharía. La variante con
    # FMA solo se llama si el procesador lo tiene.
    set_source_files_properties(src/windows/libm/kripta_libm_windows.c PROPERTIES
        COMPILE_OPTIONS "-O2;-fno-fast-math;-ffp-contract=off;-fno-builtin")
    set_source_files_properties(src/windows/libm/kripta_libm_sse2.c src/windows/libm/sin_data.c PROPERTIES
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
    # Sin fundir a * b + c por su cuenta: solo lo haría en las copias para AVX2 (src/sistema/kripta_x86.h), y el mismo programa
    # dibujaría distinto en una CPU sin ellas. Donde conviene fundir está escrito (BP_MAS y las demás).
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        target_compile_options(kret_pdf_engine PRIVATE -ffp-contract=off)
        # Clang parte las sumas fundidas en un producto y una suma donde no hay FMA si las puede reordenar. Con esta opción, no;
        # las demás sumas sí se reordenan: lo pide src/sistema/kripta_x86.h, que kripta_fnt_prog.c no lleva.
        if(CMAKE_C_COMPILER_ID MATCHES "Clang")
            target_compile_options(kret_pdf_engine PRIVATE -fno-associative-math)
            set_source_files_properties(src/fuentes/kripta_fnt_prog.c PROPERTIES COMPILE_OPTIONS -fassociative-math)
        endif()
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        # Sin las barreras de src/sistema/kripta_x86.h, que allí no hacen nada: que no reordene ni funda, y el dibujo sea el mismo con
        # cualquier número de hilos.
        target_compile_options(kret_pdf_engine PRIVATE -ffp-contract=off -fno-associative-math)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$" AND (CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT APPLE))
        # Tampoco el color calibrado, como en x86-64: la tabla de una imagen grande y la cuenta de una pequeña casi siempre dan el
        # mismo nivel, y fundidas se separaban en otros sitios, con GCC y con clang (tests/color/color_tabla.c). El clang de Apple se queda
        # como estaba: allí la prueba pasa, y cambiarlo movería los colores.
        set_source_files_properties(src/color/kripta_cal.c PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
    endif()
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

    # tests/<tema>/<nombre>.c. Con FUENTE_PRIVADA, la prueba incluye archivos de src/ y se compila con las mismas opciones que
    # la biblioteca: lo que se prueba es ese código.
    function(kripta_prueba nombre)
        cmake_parse_arguments(PARSE_ARGV 1 P "FUENTE_PRIVADA" "" "")
        set(prueba kripta_${nombre})
        file(GLOB fuente "${CMAKE_CURRENT_SOURCE_DIR}/tests/*/${nombre}.c")
        add_executable(${prueba} ${fuente})
        target_include_directories(${prueba} PRIVATE tests src)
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
            humo cadenas comentarios extgstate herencia tipo4_formas contornos trayectos relleno_caro fondo jpeg_cmyk
            jpeg_fin texto_patron texto_trazado patrones patrones_torre patron_curvas numeros ingletes guiones
            estandar grupos formularios reduccion medidas_pagina recortes contenido_grande contenido_largo
            recortes_curvos funciones funcion_entradas objstm objstm_parte ciclos reparar guiones_largos
            guiones_lejanos mascaras_repetidas herencia_formulario color_inicial tintas_imagen recortes_varios
            recortes_pisos jbig2 jpx documentos fuentes mascara_fina mascara_filas origen_sombreado mascara_imagen
            trazo_deformado cmyk cal guiones_esquinas remates rectas_sueltas plano trazos_a_tope trazos_remates
            patron_moldes patron_fino tramas tramas_grandes trazos_limites patron_pisadas patron_moldes_coste
            trazo_bandas diccionarios_anchos limites_paginas jpx_tintas jbig2_pdf espacios_defecto tinta_none
            espacio_lab sombreado_funcion jpeg_espacios matte imagen_linea filtro_desconocido capas_recorte
            texturas_al_acabar type3_patron relleno_trazo caja_sin_area cff_predefinidos codigo_sin_nombre
            tounicode_identidad jpeg_progresivo clave_color jpeg_cortado lienzo_fuera trazo_un_objeto sombreado_caja
            imagen_ampliada imagen_azar imagen_enorme imagen_recorte tope_imagenes mallas5 mallas_muchas pila_honda
            grupos_recursos limites_estado limites_repetidos recorte_sombreado horizonte programas_fuente type3_faltas
            cmap_incrustado cmap_predefinido texto_modos texto_diminuto trazo_fino_alfa trazo_vuelta trazos_ejes
            guiones_finos patron_fundido patron_rejilla capas_estado anot_banderas anot_dibujadas tipo4_hondo
            mallas_banderas perfil_icc devicen_tintas estructura fax_eol muestras_filtro imagen_nitida imagen_tramas
            topes_norma borde_caja recorte_suave letras_opuestas hostil_costes sin_memoria recorte_hilos
            guiones_anchos imagen_filas juntas_oblicuas hoja_directa contenido_solapado envoltorios trazo_tramos
            memoria_por_uso mosaico_repetido imagen_sumas recorte_repetido mascara_niveles imagen_giradas
            recortes_lienzo imagen_lista pocas_cajas avisos_contenido instrucciones_ttf imagen_bits imagen_fina
            imagen_raya perfil_icc_muchos imagen_capa mosaico_franjas lote_superficie trazos_formulario recorte_grande
            mosaicos_memoria color_tabla mascara_bits mascara_adelantada degradado_recorte cid_sin_memoria
            numeros_salteados grupo_imagenes lienzo_hijo trazos_tramos imagen_area imagen_una_vez jbig2_guardados
            formularios_pagina recorte_omitido knockout_opaco formulario_suelto formulario_dos_veces patron_una_celda
            ramas_repetidas color_heredado memoria_estrenada capas_formulario pinturas_pequenas recorte_tandas
            listas_releidas recorte_capas pila_sin_memoria texto_fuentes campos_sin_apariencia imagen_sobra
            flujos_sin_fin paginas_grandes recorte_nulo jpeg_por_filas imagen_bits_lista imagen_celdas
            lienzo_reabierto activar_sin_memoria numeros_menos trazo_patron_memoria perfil_sin_memoria
            formularios_llenan mascara_releida trazos_lista tope_virtual recorte_fino coma_decimal dibujo_sin_memoria
            cerrar_a_la_vez capas_cadena fichero_cortado mapa_sin_memoria capas_texto holgura_grupos mascara_foto
            copias_mascara mascara_guardada lienzo_menudo grupo_primero aparte_mascara xref_cadena jpeg_barridos
            combinados jpx_ordenes paginas_crecen grupo_vacio grupos_presupuesto fundir_detalle imagen_repetida
            perfil_icc_parte imagen_cuatro_bits knockout_anidado anotaciones_muchas recorte_repeticiones
            formularios_hondos imagen_linea_flate mallas_franjas mallas_costuras objstm_desmedido knockout_mosaico
            patron_ramas patron_vista patron_ventana patron_tapados patron_ventana_coste jpeg_danado relleno_par_impar
            fila_viva_ventana raya_en_orilla lote_coste recorte_finos recorte_lejos borde_letra linea_minima
            patron_alargado knockout_muchos)
        kripta_prueba(${nombre})
    endforeach()
    set_tests_properties(coma_decimal PROPERTIES SKIP_RETURN_CODE 77) # sin ningún idioma con coma decimal
    foreach(nombre IN ITEMS
            trazo_cedido patron_recorte_hilos patron_area patron_piezas composicion cifrado puntos aplanado piezas
            predictores indice_paginas fichas pagina_grupo ventanas patron_periodo jbig2_cuotas plantillas_contenido
            inflado conversion paginas_encadenadas minimos jpeg_lectores prioridad_hilos vaciar_dibujando
            lecturas_repetidas varios_hilos hilos_iguales formularios_paginas cuentas_pagina pagina_agotada
            marcas_deflate coste_letras relleno_letras jpx_teselas aes_seguido fax_ida_vuelta cajas tablas_color
            ventanas_formularios grupo_recorte resumen_letras fuentes_adelantadas type3_guardado nombres_fuente
            jbig2_filas jpx_nucleos cifrado_flujos imagen_guardada ventanas_imagenes jbig2_globales imagen_adelantada
            papel_blanco trazo_columnas jbig2_hostil imagen_cuarto formularios_en_uso cuenta_heredada
            formularios_repetidos recorte_ventana recorte_bordes cajas_sentidos recorte_costado textura_cajas
            ventanas_letras ventanas_mosaicos ventanas_releidas orden_paralelo franja_filas tipo4_recta
            formularios_pintado formularios_guardados lienzo_cajas formularios_envueltos mascara_caja imagen_girada
            lote_fuera_vano texto_mascara mosaico_sin_memoria ventanas_sin_memoria texto_junto fondo_tramos
            caja_letras primera_descompresion repeticiones_baratas imagen_aplastada sombreado_bordes type3_leido
            textura_lista jpx_repetido formularios_adelantados contenido_partido recorte_empates mosaico_lados
            trazo_con_mascara matrices_hilos reparto_hilos lectura_adelantada)
        kripta_prueba(${nombre} FUENTE_PRIVADA)
    endforeach()
    target_link_libraries(kripta_reduccion PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_mallas5 PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_predictores PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_tope_imagenes PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_imagen_repetida PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_imagen_ampliada PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_imagen_filas PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_imagen_linea_flate PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_limites_repetidos PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_fichas PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_objstm_desmedido PRIVATE ZLIB::ZLIB)
    find_package(Threads REQUIRED)
    target_link_libraries(kripta_contenido_solapado PRIVATE ZLIB::ZLIB Threads::Threads)
    target_link_libraries(kripta_matrices_hilos PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_avisos_contenido PRIVATE ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
    target_link_libraries(kripta_contenido_partido PRIVATE ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS})
    target_link_libraries(kripta_reparto_hilos PRIVATE Threads::Threads)
    target_link_libraries(kripta_lectura_adelantada PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_inflado PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_perfil_icc_parte PRIVATE ZLIB::ZLIB Threads::Threads)
    target_link_libraries(kripta_primera_descompresion PRIVATE ZLIB::ZLIB)
    target_link_libraries(kripta_fuentes_adelantadas PRIVATE ZLIB::ZLIB Threads::Threads)
    kripta_prueba(relleno_repeticiones FUENTE_PRIVADA)
    kripta_prueba(mosaico_tramos FUENTE_PRIVADA)
    kripta_prueba(mosaico_memoria_celda FUENTE_PRIVADA)
    kripta_prueba(patron_interior FUENTE_PRIVADA)
    kripta_prueba(imagen_directa FUENTE_PRIVADA)
    kripta_prueba(imagen_sin_hilo FUENTE_PRIVADA)
    set_tests_properties(imagen_sin_hilo PROPERTIES SKIP_RETURN_CODE 77) # con un analizador y en Windows no se puede probar
    kripta_prueba(recorte_rectangular FUENTE_PRIVADA)
    kripta_prueba(recorte_coberturas FUENTE_PRIVADA)
    kripta_prueba(lote_orden FUENTE_PRIVADA)
    kripta_prueba(relleno_union FUENTE_PRIVADA)
    kripta_prueba(rellenos_densos FUENTE_PRIVADA)
    kripta_prueba(punto_actual_oculto FUENTE_PRIVADA)
    kripta_prueba(reservas_letras FUENTE_PRIVADA)
    kripta_prueba(mosaico_desmedido)
    if(WIN32)
        kripta_prueba(seno_windows FUENTE_PRIVADA)
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8) # prueban rutas que en 32 bits no se compilan (src/kripta_profile.h)
        kripta_prueba(tipo4_diferencial FUENTE_PRIVADA)
        kripta_prueba(tipo4_cadenas16 FUENTE_PRIVADA)
        kripta_prueba(tipo4_sin_memoria FUENTE_PRIVADA)
        add_test(NAME tipo4_diferencial_ceros COMMAND kripta_tipo4_diferencial 1200 7) # floor, ceiling, truncate y cvi que dan -0
    endif()
    # dibujar_igual ya compara lo dibujado con cada nivel de instrucciones de x86-64. Estas, que prueban cuentas o lo que
    # queda guardado al abrir, se repiten enteras sin AVX-512 y solo con SSE2 (tests/nivel.h).
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        foreach(nombre IN ITEMS
            tipo4_diferencial inflado fichas predictores conversion contenido_grande indice_paginas relleno_union)
            foreach(nivel IN ITEMS 0 2)
                add_test(NAME ${nombre}_nivel${nivel} COMMAND kripta_${nombre})
                set_tests_properties(${nombre}_nivel${nivel} PROPERTIES ENVIRONMENT PRUEBA_NIVEL=${nivel})
            endforeach()
        endforeach()
    endif()
    # El fallo que buscan es que no acaben. Con un saneador, sin fallo, ya pasan de esto: les queda el tope de las demás.
    if(NOT CMAKE_C_FLAGS MATCHES "-fsanitize=")
        set_tests_properties(formularios PROPERTIES TIMEOUT 300)
        set_tests_properties(diccionarios_anchos PROPERTIES TIMEOUT 60)
    endif()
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
