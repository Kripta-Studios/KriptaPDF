/* SPDX-License-Identifier: AGPL-3.0-only */
/* Perfil de compilación de KriptaPDF (Kripta Studios). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * Es la única fuente de las macros KRIPTA_*: cada capa se activa aquí, por plataforma, y en ningún otro sitio.
 *   - Mac arm64 (la build de PDF Arena): todas las capas.
 *   - Linux x86_64: K8, reparto de la primera ola (FIRST_QUARTERS), K25, R2_BRENT y K18.
 *   - En las dos, si cmake/kripta_kx.cmake encuentra libdeflate 1.24: índice K3/K7/K20.
 *   - Otras plataformas, o -DKRIPTA_BASELINE: kret-pdf-engine v0.1.0 sin cambios.
 * Lo incluyen bp_internal.h (antes de bp_path) y bp_par_flate.h, así que rige en todas las unidades.
 * Las macros de abajo, y los ajustes internos BP_K27_* y BP_P6_*, no se pueden fijar con -D. */
#ifndef KRIPTA_PROFILE_H
#define KRIPTA_PROFILE_H

#if defined(BP_K27_BATCH) || \
    defined(BP_K27_EXT_CHUNK) || \
    defined(BP_K27_MARK_OFF) || \
    defined(BP_K27_MAX_ABUF_BYTES) || \
    defined(BP_K27_NOTE) || \
    defined(BP_K27_RING) || \
    defined(BP_K27_START) || \
    defined(BP_P6_FM_MASCARA) || \
    defined(BP_P6_MIN_PX) || \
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
    defined(KRIPTA_B2_LADO) || \
    defined(KRIPTA_BAO_SLOTS) || \
    defined(KRIPTA_BG1_FILAS) || \
    defined(KRIPTA_BZ_TRAMOS) || \
    defined(KRIPTA_C1) || \
    defined(KRIPTA_C1_FILAS) || \
    defined(KRIPTA_C1_OPS) || \
    defined(KRIPTA_E1) || \
    defined(KRIPTA_F1) || \
    defined(KRIPTA_F2_BLOQUE) || \
    defined(KRIPTA_FIJO_FRANJAS) || \
    defined(KRIPTA_FIJO_OBJSTM) || \
    defined(KRIPTA_FIRST_QUARTERS) || \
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
    defined(KRIPTA_K18) || \
    defined(KRIPTA_K18_EXTRA) || \
    defined(KRIPTA_K20) || \
    defined(KRIPTA_K25) || \
    defined(KRIPTA_K27) || \
    defined(KRIPTA_K28) || \
    defined(KRIPTA_K3) || \
    defined(KRIPTA_K31) || \
    defined(KRIPTA_K35) || \
    defined(KRIPTA_K35_MIN_OUT) || \
    defined(KRIPTA_K35_SINGLES) || \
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
    defined(KRIPTA_KP16) || \
    defined(KRIPTA_KP2_CEB) || \
    defined(KRIPTA_KP2_FIRM) || \
    defined(KRIPTA_KP_CADENA) || \
    defined(KRIPTA_KX_LINUX) || \
    defined(KRIPTA_KX_MAC) || \
    defined(KRIPTA_OF1_LD) || \
    defined(KRIPTA_OF1_PS) || \
    defined(KRIPTA_OF1_SH1P) || \
    defined(KRIPTA_OV2) || \
    defined(KRIPTA_OV2_EMPINADA) || \
    defined(KRIPTA_OV2_FILAS) || \
    defined(KRIPTA_OV2_LOTE_MIB) || \
    defined(KRIPTA_OV2_MIN_ACT) || \
    defined(KRIPTA_OV2_PAREJAS) || \
    defined(KRIPTA_OV2_RAMPA) || \
    defined(KRIPTA_OV2_SUB) || \
    defined(KRIPTA_OV2_TROZO) || \
    defined(KRIPTA_P6) || \
    defined(KRIPTA_P6_FM) || \
    defined(KRIPTA_Q1_PSMEM) || \
    defined(KRIPTA_Q1_TEXBIL) || \
    defined(KRIPTA_R2_BRENT) || \
    defined(KRIPTA_R2_JIT) || \
    defined(KRIPTA_R2_P1) || \
    defined(KRIPTA_V4G) || \
    defined(KRIPTA_V4P)
#error "KX: estas macros las fija src/kripta_profile.h; use solo -DKRIPTA_BASELINE"
#endif

/* Marcador de disponibilidad de libdeflate 1.24 (no es un -D): cabecera
 * privada kripta_kx_build.h generada por cmake/kripta_kx.cmake. */
#if defined(__has_include)
#if __has_include(<kripta_kx_build.h>)
#include <kripta_kx_build.h>
#endif
#endif

#if defined(KRIPTA_BASELINE)
/* K0: intervención desactivada. */
#elif defined(__APPLE__) && defined(__aarch64__)
/* Común con Linux: buscador de comienzos de bloque Deflate (K8) y CONSUME por filas (K25, cambia la ABI de
 * bp_par_flate_opts) */
#define KRIPTA_KX_MAC 1
#define KRIPTA_K8 1
#define KRIPTA_K25 1
/* Apertura y flujos: XRef grande por la tubería de G60 (I60_XREF), árbol de páginas indexado al abrir (H1_IDX),
 * object streams por adelantado (FIJO_OBJSTM) y FlateDecode de una pasada con libdeflate (OF1_LD) */
#define KRIPTA_I60_XREF 1
#define KRIPTA_H1_IDX 1
#define KRIPTA_FIJO_OBJSTM 1
#define KRIPTA_OF1_LD 1
/* Imagen gigante (gigapíxel): carriles dobles (K4) con prólogo de marcadores (K35), suma NEON (K40), ola de
 * 15/16 (K28) y tubería Deflate continua (G60) con su núcleo NEON (G63_NUCLEO) */
#define KRIPTA_K4 1
#define KRIPTA_K35 1
#define KRIPTA_K35_MIN_OUT 0
#define KRIPTA_K35_SINGLES 1
#define KRIPTA_K40 1
#define KRIPTA_K28 15
#define KRIPTA_G60 1
#define KRIPTA_G60_ZONA_KIB 1024
#define KRIPTA_G63_NUCLEO 1
/* Contenido de la página: ruta pbin con Flate paralelo para /Contents (K5, K5C, K5B_*), tope de costuras corruptas
 * (K5_TOPE), sus segmentos Flate por la tubería de G60 (AO_TUB, AO_VENT, BAO_SLOTS) y pintado por bandas (A70) */
#define KRIPTA_K5 1
#define KRIPTA_K5C 1
#define KRIPTA_K5B_SLOTS 10
#define KRIPTA_K5B_CHUNK_KIB 192
#define KRIPTA_K5_TOPE 1
#define KRIPTA_AO_TUB 1
#define KRIPTA_AO_VENT 64
#define KRIPTA_BAO_SLOTS 64
#define KRIPTA_A70 1
#define KRIPTA_A70_MAXT 4
#define KRIPTA_A70_MAX_MIB 96
#define KRIPTA_A70_MIN_COMP_MIB 16
/* Rasterizado: prefijos cerrados (K27, cambia la ABI de bp_path), rectángulos por bandas (K42), Bézier rectas
 * (A2), relleno por acumulación de área (OV2), grupo de hilos persistente (V4P) y reparto por trozos (P6),
 * trazos por franjas (V4G, GU1), lienzo diferido con patrones (B1, B2, BZ_TRAMOS), lote de recortes (C1,
 * KP2_CEB), formularios por franjas (FIJO_FRANJAS), texturas (Q1_TEXBIL) */
#define KRIPTA_K27 1
#define KRIPTA_K42 1
#define KRIPTA_K42_MAXT 6
#define KRIPTA_K42_MIN_WORK 2000000u
#define KRIPTA_A2 1
#define KRIPTA_OV2 1
#define KRIPTA_OV2_MIN_ACT 8192
#define KRIPTA_OV2_FILAS 32
#define KRIPTA_OV2_TROZO 65536
#define KRIPTA_OV2_SUB 1
#define KRIPTA_OV2_EMPINADA 1
#define KRIPTA_OV2_PAREJAS 1
#define KRIPTA_OV2_LOTE_MIB 64
#define KRIPTA_OV2_RAMPA 1
#define KRIPTA_V4P 1
#define KRIPTA_P6 1
#define KRIPTA_P6_FM 1
#define BP_P6_FM_MASCARA 0x7DFu
#define KRIPTA_V4G 1
#define KRIPTA_GU1 1
#define KRIPTA_B1 1
#define KRIPTA_B2 1
#define KRIPTA_B2_LADO 16
#define KRIPTA_BG1_FILAS 16
#define KRIPTA_BZ_TRAMOS 1
#define KRIPTA_C1 1
#define KRIPTA_C1_OPS 2048
#define KRIPTA_C1_FILAS 16
#define KRIPTA_KP2_CEB 1
#define KRIPTA_FIJO_FRANJAS 1
#define KRIPTA_Q1_TEXBIL 1
/* Mallas tipo 5 (malla): descompresión por tickets (K31) solapada con el rasterizado (K36), cuadriláteros en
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
/* Funciones PostScript tipo 4 (fractal, oráculo, firmamento, enigma): compilador y ejecución por lotes (F1,
 * F2_BLOQUE), núcleos E1 y cadena perezosa (KP_CADENA, en carriles de 16 bits con KP16), memoria del AST (OF1_PS, Q1_PSMEM), sombreado tipo 1
 * repartido (OF1_SH1P), Brent exacto (R2_BRENT), JIT (R2_JIT, R2_P1) y núcleo en flujo (KP2_FIRM) */
#define KRIPTA_F1 1
#define KRIPTA_F2_BLOQUE 16
#define KRIPTA_E1 1
#define KRIPTA_KP_CADENA 1
#define KRIPTA_KP16 1
#define KRIPTA_OF1_PS 1
#define KRIPTA_Q1_PSMEM 1
#define KRIPTA_OF1_SH1P 1
#define KRIPTA_R2_BRENT 1
#define KRIPTA_R2_JIT 1
#define KRIPTA_R2_P1 1
#define KRIPTA_KP2_FIRM 1
#elif defined(__linux__) && defined(__x86_64__)
#define KRIPTA_KX_LINUX 1
#define KRIPTA_K8 1
#define KRIPTA_FIRST_QUARTERS 5
#define KRIPTA_K25 1
#define KRIPTA_R2_BRENT 1
#define KRIPTA_K18 1
#define KRIPTA_K18_EXTRA 12
#endif

#if (defined(KRIPTA_KX_MAC) || defined(KRIPTA_KX_LINUX)) && defined(KRIPTA_HAVE_LIBDEFLATE) && KRIPTA_HAVE_LIBDEFLATE
/* Índice de objetos al abrir, con libdeflate (K3, K7) y prefijo corto del ObjStm (K20). */
#define KRIPTA_K3 1
#define KRIPTA_K7 1
#define KRIPTA_K20 1
#endif

#endif /* KRIPTA_PROFILE_H */
