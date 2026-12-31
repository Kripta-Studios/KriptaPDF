/* SPDX-License-Identifier: AGPL-3.0-only */
/* Perfil de compilación de KriptaPDF (Kripta Studios). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Es la única fuente de las macros KRIPTA_*: cada capa se activa aquí, por plataforma, y en ningún otro sitio.
 *   - Mac arm64 (la build de PDF Arena), Linux x86_64, Linux arm64 y Windows x86_64 (con GCC de mingw-w64): todas las capas. Los núcleos vectoriales
 *     tienen su versión NEON, la de x86 (SSE4.1 o AVX2, según la capa) o la portable en C; el JIT de R2_JIT
 *     existe en arm64 y, si la CPU tiene AVX2, en x86_64 (salvo en el Mac, páginas RW que pasan a RX antes de ejecutarse).
 *   - En las cuatro, si cmake/kripta_kx.cmake encuentra libdeflate 1.24: índice K3/K7/K20.
 *   - Otras plataformas: solo PUNTOS, que está en todas.
 *   - -DKRIPTA_BASELINE: kret-pdf-engine v0.1.0 sin cambios.
 * Lo incluyen bp_internal.h (antes de bp_path) y bp_par_flate.h, así que rige en todas las unidades.
 * Las macros de abajo, y los ajustes internos BP_P6_*, no se pueden fijar con -D. */
#ifndef KRIPTA_PROFILE_H
#define KRIPTA_PROFILE_H

#if defined(BP_P6_MIN_PX) || \
    defined(BP_P6_TROZO_PX) || \
    defined(KRIPTA_A2) || \
    defined(KRIPTA_A70) || \
    defined(KRIPTA_A70_MAXT) || \
    defined(KRIPTA_A70_MAX_MIB) || \
    defined(KRIPTA_A70_MIN_COMP_MIB) || \
    defined(KRIPTA_AO_TUB) || \
    defined(KRIPTA_AO_VENT) || \
    defined(KRIPTA_B1) || \
    defined(KRIPTA_B2) || \
    defined(KRIPTA_BAO_SLOTS) || \
    defined(KRIPTA_BG1_FILAS) || \
    defined(KRIPTA_C1) || \
    defined(KRIPTA_C1_FILAS) || \
    defined(KRIPTA_C1_OPS) || \
    defined(KRIPTA_E1) || \
    defined(KRIPTA_F1) || \
    defined(KRIPTA_F2_BLOQUE) || \
    defined(KRIPTA_FIJO_FRANJAS) || \
    defined(KRIPTA_FIJO_OBJSTM) || \
    defined(KRIPTA_G2_FIJO) || \
    defined(KRIPTA_G2_FUSION) || \
    defined(KRIPTA_G2_FUSION_COLA_MIB) || \
    defined(KRIPTA_G2_FUSION_GRANDE_PX) || \
    defined(KRIPTA_G2_FUSION_MAX_PX) || \
    defined(KRIPTA_G2_FUSION_TRABAJO_KIB) || \
    defined(KRIPTA_G4_OCLU) || \
    defined(KRIPTA_G4_OCLU_BLQ) || \
    defined(KRIPTA_G4_OCLU_FRANJA_LOG2) || \
    defined(KRIPTA_G4_OCLU_MAX_MIB) || \
    defined(KRIPTA_G4_OCLU_TESELA_LOG2) || \
    defined(KRIPTA_G60) || \
    defined(KRIPTA_G60_ZONA_KIB) || \
    defined(KRIPTA_G63_NUCLEO) || \
    defined(KRIPTA_GU1) || \
    defined(KRIPTA_H1_IDX) || \
    defined(KRIPTA_HAVE_LIBDEFLATE) || \
    defined(KRIPTA_I60_XREF) || \
    defined(KRIPTA_K20) || \
    defined(KRIPTA_K25) || \
    defined(KRIPTA_K28) || \
    defined(KRIPTA_K3) || \
    defined(KRIPTA_K31) || \
    defined(KRIPTA_K36) || \
    defined(KRIPTA_K36_SLOTS) || \
    defined(KRIPTA_K4) || \
    defined(KRIPTA_K40) || \
    defined(KRIPTA_K42) || \
    defined(KRIPTA_K42_MAXT) || \
    defined(KRIPTA_K42_MIN_WORK) || \
    defined(KRIPTA_K5) || \
    defined(KRIPTA_K5B_CHUNK_KIB) || \
    defined(KRIPTA_K5B_SLOTS) || \
    defined(KRIPTA_K5C) || \
    defined(KRIPTA_K5_TOPE) || \
    defined(KRIPTA_K7) || \
    defined(KRIPTA_K8) || \
    defined(KRIPTA_KP2_CEB) || \
    defined(KRIPTA_KP2_FIRM) || \
    defined(KRIPTA_KP_CADENA) || \
    defined(KRIPTA_KR_LS) || \
    defined(KRIPTA_KR_MIN_ACT) || \
    defined(KRIPTA_KX) || \
    defined(KRIPTA_NEON) || \
    defined(KRIPTA_OF1_LD) || \
    defined(KRIPTA_OF1_PS) || \
    defined(KRIPTA_OF1_SH1P) || \
    defined(KRIPTA_P6) || \
    defined(KRIPTA_P6_FM) || \
    defined(KRIPTA_PUNTOS) || \
    defined(KRIPTA_Q1_PSMEM) || \
    defined(KRIPTA_Q1_TEXBIL) || \
    defined(KRIPTA_R2_BRENT) || \
    defined(KRIPTA_R2_JIT) || \
    defined(KRIPTA_R2_P1) || \
    defined(KRIPTA_REG_V) || \
    defined(KRIPTA_V4G) || \
    defined(KRIPTA_V4P) || \
    defined(KRIPTA_WEB) || \
    defined(KRIPTA_INFLADO)
#error "KX: estas macros las fija src/kripta_profile.h; use solo -DKRIPTA_BASELINE"
#endif

/* Marcador de disponibilidad de libdeflate 1.24 (no es un -D): cabecera
 * privada kripta_kx_build.h generada por cmake/kripta_kx.cmake. */
#if defined(__has_include)
#if __has_include(<kripta_kx_build.h>)
#include <kripta_kx_build.h>
#endif
#endif

/* No son capas, sino la plataforma. KRIPTA_WEB: WebAssembly con Emscripten y sin memoria compartida, donde no hay hilos y las
 * letras de reserva se piden aparte. KRIPTA_NEON: hay operaciones de NEON de 64 bits, las de arm64 o, en la web, las de
 * kripta_neon_wasm.h. KRIPTA_REG_V: la letra de un registro vectorial de esas dos en el ensamblador en línea. */
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
#define KRIPTA_WEB 1
#define KRIPTA_NEON 1
#define KRIPTA_REG_V "r"
#elif defined(__aarch64__)
#define KRIPTA_WEB 0
#define KRIPTA_NEON 1
#define KRIPTA_REG_V "w"
#else
#define KRIPTA_WEB 0
#define KRIPTA_NEON 0
#define KRIPTA_REG_V "r"
#endif

#if !defined(KRIPTA_BASELINE)
/* Puntos (trazos de longitud cero con remate redondo) de menos de un píxel, en todas las plataformas: su cobertura
 * real y no un disco de un píxel atenuado, y los seguidos de la misma pintura opaca compuestos como su unión. */
#define KRIPTA_PUNTOS 1
/* Bloques «if» repetidos de las funciones tipo 4, en todas las plataformas: las vueltas que quedan se saltan solo si la cuenta
 * vuelve a pasar por los mismos bits, no si se parece. */
#define KRIPTA_R2_BRENT 1

/* Con KRIPTA_BASELINE, o en otra plataforma, K0: intervención desactivada. */
#if (defined(__APPLE__) && defined(__aarch64__)) || \
    (defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__) || defined(__arm__))) || \
    (defined(_WIN32) && defined(__x86_64__) && defined(__GNUC__)) || KRIPTA_WEB
/* CONSUME por filas del Deflate paralelo (K25, cambia la ABI de bp_par_flate_opts) */
#define KRIPTA_KX 1
#define KRIPTA_K25 1
/* Apertura y flujos: árbol de páginas indexado al abrir (H1_IDX), object streams por adelantado (FIJO_OBJSTM) y FlateDecode de una
 * pasada con libdeflate (OF1_LD) */
#define KRIPTA_H1_IDX 1
#define KRIPTA_FIJO_OBJSTM 1
#define KRIPTA_OF1_LD 1
/* Imagen gigante (gigapíxel): suma NEON (K40) */
#define KRIPTA_K40 1
/* Pintado de la página por bandas (A70) */
#define KRIPTA_A70 1
#define KRIPTA_A70_MAXT 4
#define KRIPTA_A70_MAX_MIB 96
#define KRIPTA_A70_MIN_COMP_MIB 16
#if !KRIPTA_WEB /* solo hacen algo con más de un hilo */
/* Deflate paralelo: buscador de comienzos de bloque (K8), y XRef grande por la tubería de G60 (I60_XREF) */
#define KRIPTA_K8 1
#define KRIPTA_I60_XREF 1
/* Imagen gigante: carriles dobles (K4) con prólogo de marcadores, ola de 15/16 (K28) y tubería Deflate continua (G60) con su
 * núcleo NEON (G63_NUCLEO) */
#define KRIPTA_K4 1
#define KRIPTA_K28 15
#define KRIPTA_G60 1
#define KRIPTA_G60_ZONA_KIB 1024
#define KRIPTA_G63_NUCLEO 1
/* Contenido de la página: ruta pbin con Flate paralelo para /Contents (K5, K5C, K5B_*), tope de costuras corruptas
 * (K5_TOPE) y sus segmentos Flate por la tubería de G60 (AO_TUB, AO_VENT, BAO_SLOTS) */
#define KRIPTA_K5 1
#define KRIPTA_K5C 1
#define KRIPTA_K5B_SLOTS 10
#define KRIPTA_K5B_CHUNK_KIB 192
#define KRIPTA_K5_TOPE 1
#define KRIPTA_AO_TUB 1
#define KRIPTA_AO_VENT 64
#define KRIPTA_BAO_SLOTS 64
#endif
/* Rasterizado: rectángulos por bandas (K42), Bézier rectas (A2), grupo de hilos persistente (V4P) y reparto por
 * trozos (P6), trazos por franjas (V4G, GU1), lienzo diferido con patrones (B1, B2), lote de recortes (C1, KP2_CEB) y
 * formularios por franjas (FIJO_FRANJAS) */
#define KRIPTA_K42 1
#define KRIPTA_K42_MAXT 6
#define KRIPTA_K42_MIN_WORK 2000000u
#define KRIPTA_A2 1
#define KRIPTA_V4P 1
#define KRIPTA_P6 1
#define KRIPTA_P6_FM 1
#define KRIPTA_V4G 1
#define KRIPTA_GU1 1
#define KRIPTA_B1 1
#define KRIPTA_B2 1
#define KRIPTA_BG1_FILAS 16
#define KRIPTA_C1 1
#define KRIPTA_C1_OPS 8192
#define KRIPTA_C1_FILAS 16
#define KRIPTA_KP2_CEB 1
#define KRIPTA_FIJO_FRANJAS 1
/* Mallas tipo 5: descompresión por tickets (K31) solapada con el rasterizado (K36), cuadriláteros en
 * punto fijo (G2_FIJO) fusionados (G2_FUSION) y oclusión (G4_OCLU) */
#define KRIPTA_K31 1
#define KRIPTA_K36 1
#define KRIPTA_K36_SLOTS 3
#define KRIPTA_G2_FIJO 1
#define KRIPTA_G2_FUSION 1
#define KRIPTA_G2_FUSION_MAX_PX (16u * 1024u * 1024u)
#define KRIPTA_G2_FUSION_COLA_MIB 64u
#define KRIPTA_G2_FUSION_TRABAJO_KIB 512u
#define KRIPTA_G2_FUSION_GRANDE_PX 32768u
#define KRIPTA_G4_OCLU 1
#define KRIPTA_G4_OCLU_BLQ 16
#define KRIPTA_G4_OCLU_FRANJA_LOG2 4
#define KRIPTA_G4_OCLU_MAX_MIB 512u
#define KRIPTA_G4_OCLU_TESELA_LOG2 3

/* Las que usan vectores de 128 bits con double o las operaciones de NEON de AArch64: en ARM de 32 bits, sin ellas. */
#if defined(__x86_64__) || defined(__aarch64__) || KRIPTA_WEB
/* Relleno de los paths caros por rejilla de vueltas (KR_MIN_ACT: aristas activas de media por fila desde las que un path
 * es caro; KR_LS: log2 de las subcolumnas por píxel) y texturas (Q1_TEXBIL) */
#define KRIPTA_KR_MIN_ACT 8192
#define KRIPTA_KR_LS 8
#define KRIPTA_Q1_TEXBIL 1
/* Funciones PostScript tipo 4 (miran la forma del programa, no el documento): memoria del AST (OF1_PS, Q1_PSMEM) y, menos en la web,
 * donde ocupan más de lo que valen, compilador y ejecución por lotes (F1, F2_BLOQUE), núcleos E1 y cadena perezosa (KP_CADENA, en
 * carriles de 16 bits cuando el módulo cabe en 15), sombreado tipo 1 repartido (OF1_SH1P), JIT (R2_JIT, R2_P1) y núcleo en flujo
 * (KP2_FIRM) */
#define KRIPTA_OF1_PS 1
#define KRIPTA_Q1_PSMEM 1
#if !KRIPTA_WEB
#define KRIPTA_F1 1
#define KRIPTA_F2_BLOQUE 16
#define KRIPTA_E1 1
#define KRIPTA_KP_CADENA 1
#define KRIPTA_OF1_SH1P 1
#define KRIPTA_R2_JIT 1
#define KRIPTA_R2_P1 1
#define KRIPTA_KP2_FIRM 1
#endif
#endif
#endif
#endif

#if defined(KRIPTA_KX) && !defined(__APPLE__)
/* Inflado por trozos propio (kripta_inflado.h): la zlib de las distribuciones y de mingw-w64 es la clásica. En el Mac sigue la de Apple,
 * que va acelerada. */
#define KRIPTA_INFLADO 1
#endif

#if defined(KRIPTA_KX) && defined(KRIPTA_HAVE_LIBDEFLATE) && KRIPTA_HAVE_LIBDEFLATE
/* Índice de objetos al abrir, con libdeflate (K3, K7) y prefijo corto del ObjStm (K20). */
#define KRIPTA_K3 1
#define KRIPTA_K7 1
#define KRIPTA_K20 1
#endif

#endif /* KRIPTA_PROFILE_H */
