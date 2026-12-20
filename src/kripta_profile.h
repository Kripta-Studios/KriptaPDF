/* SPDX-License-Identifier: AGPL-3.0-only */
/* KX: perfil de compilación por host, generado por ensamblar.py.
 * Derivado de Kret-PDF-Engine v0.1.0 (no0bie); aportaciones de Kripta
 * Studios, 2026-12-18. Mac arm64: g4; Linux x86_64: k8+reparto; índice: k20; anillo: 12.
 * K25 (CONSUME por filas, cambia la ABI de bp_par_flate_opts): linux_x86_64, mac_arm64.
 * Este perfil lo incluye también src/bp_par_flate.h: rige en todo su includer.
 * K27 (prefijos cerrados Mac, cambia la ABI de bp_path): KRIPTA_K27, solo Mac arm64.
 * Este perfil lo incluye src/bp_internal.h antes de bp_path: rige en toda unidad.
 * STACK (Kripta Studios, 2026-12-18; ensamble_stack/ensamblar_stack.py), solo Mac arm64:
 * K42, K35, K40, K2839.
 * GIGAPIXEL_Q2 (Kripta Studios, 2026-12-18; gigapixel_q2/ensamblar_g6x.py), solo Mac arm64:
 * variante g61 (KRIPTA_G60=1, KRIPTA_G61=1).
 * GIGAPIXEL_Q2 G63 (Kripta Studios, 2026-12-18; gigapixel_q2/ensamblar_g63.py), sobre G61:
 * variante g63 (KRIPTA_G60_ZONA_KIB=1024, KRIPTA_G63_CAB=1, KRIPTA_G63_NUCLEO=1, KRIPTA_G63_MAPA=1).
 * GIGAPIXEL_Q2 G64 (Kripta Studios, 2026-12-18; gigapixel_q2/ensamblar_g64.py), sobre G63:
 * variante g64 (G63 + KRIPTA_G64=1: M1 y M2 de REVISION_G63.md).
 * CRIBA_CONJUNTA ronda 2 (Kripta Studios, 2026-12-18; criba_conjunta/ensamblar_c65.py), sobre G64:
 * C (A70 + V + K5U) + R (ronda2) + F (F1), variante fin_of1c (KRIPTA_A70=1, KRIPTA_A70_MAXT=4, KRIPTA_A70_MAX_MIB=96, KRIPTA_A70_MIN_COMP_MIB=16, KRIPTA_K31=1, KRIPTA_K36=1, KRIPTA_K36_SLOTS=3, KRIPTA_I60_XREF=1, KRIPTA_V4P=1, KRIPTA_V4G=1, KRIPTA_F1=1, KRIPTA_E1=1, KRIPTA_B1=1, KRIPTA_GU1=1, KRIPTA_B2=1, KRIPTA_C1=1, KRIPTA_G2_FIJO=1, KRIPTA_G2_FUSION=1, KRIPTA_OF1_PS=1, KRIPTA_OF1_LD=1, KRIPTA_OF1_SH1P=1, KRIPTA_P6=1, KRIPTA_P6_FM=1, BP_P6_FM_MASCARA=0x7DFu, KRIPTA_BG1_FILAS=16, KRIPTA_B2_LADO=16, KRIPTA_C1_OPS=2048, KRIPTA_C1_FILAS=16, KRIPTA_G2_FUSION_MAX_PX=(16u * 1024u * 1024u), KRIPTA_G2_FUSION_COLA_MIB=64u, KRIPTA_G2_FUSION_TRABAJO_KIB=512u, KRIPTA_G2_FUSION_GRANDE_PX=32768u).
 * Q1/encargo 2 (Kripta Studios, 2026-12-19; contra_q2_q1/ensamblar_q2.py), sobre fin_of1c:
 * variante q2_texbil (KRIPTA_Q1_PSMEM=1, KRIPTA_Q1_TEXBIL=1).
 * F2 (Kripta Studios, 2026-12-19; firmamento_f2/ensamblar_f2.py), sobre FIN3 (q2_texbil):
 * variante f2_b16sam (KRIPTA_F2_BLOQUE=16, KRIPTA_F2_SONDA=1, KRIPTA_F2_ANGULO=1, KRIPTA_F2_MEZCLA=1).
 * Otras plataformas, o -DKRIPTA_BASELINE: K0 sin cambios. Mismos flags. */
#ifndef KRIPTA_PROFILE_H
#define KRIPTA_PROFILE_H

#if defined(KRIPTA_KX_MAC) || \
    defined(KRIPTA_KX_LINUX) || \
    defined(KRIPTA_K8) || \
    defined(KRIPTA_K4) || \
    defined(KRIPTA_FIRST_QUARTERS) || \
    defined(KRIPTA_K3) || \
    defined(KRIPTA_K7) || \
    defined(KRIPTA_K20) || \
    defined(KRIPTA_K18) || \
    defined(KRIPTA_K18_EXTRA) || \
    defined(KRIPTA_HAVE_LIBDEFLATE) || \
    defined(KRIPTA_K25) || \
    defined(KRIPTA_K27) || \
    defined(KRIPTA_K27_DIAG) || \
    defined(BP_K27_NOTE) || \
    defined(BP_K27_BATCH) || \
    defined(BP_K27_START) || \
    defined(BP_K27_RING) || \
    defined(BP_K27_EXT_CHUNK) || \
    defined(BP_K27_MAX_ABUF_BYTES) || \
    defined(BP_K27_MARK_OFF) || \
    defined(KRIPTA_K42) || \
    defined(KRIPTA_K42_MAXT) || \
    defined(KRIPTA_K42_MIN_WORK) || \
    defined(KRIPTA_K42_SERIAL) || \
    defined(KRIPTA_K42_DIAG) || \
    defined(KRIPTA_K35) || \
    defined(KRIPTA_K35_MIN_OUT) || \
    defined(KRIPTA_K35_SINGLES) || \
    defined(KRIPTA_K40) || \
    defined(KRIPTA_K40_SELFTEST) || \
    defined(KRIPTA_K41) || \
    defined(KRIPTA_K41_DIAG) || \
    defined(KRIPTA_K41_ALLOW_K39) || \
    defined(KRIPTA_K43) || \
    defined(KRIPTA_K43_CHECK) || \
    defined(KRIPTA_K43_DIAG) || \
    defined(KRIPTA_K28) || \
    defined(KRIPTA_K39) || \
    defined(KRIPTA_K39_DIAG) || \
    defined(KRIPTA_K16) || \
    defined(KRIPTA_K16_DIAG) || \
    defined(KRIPTA_K5) || \
    defined(KRIPTA_K5B) || \
    defined(KRIPTA_K5C) || \
    defined(KRIPTA_K5_DIAG) || \
    defined(KRIPTA_G60) || \
    defined(KRIPTA_G61) || \
    defined(KRIPTA_G62) || \
    defined(KRIPTA_G60_ZONA_KIB) || \
    defined(KRIPTA_G60_DIAG) || \
    defined(KRIPTA_G63_CAB) || \
    defined(KRIPTA_G63_NUCLEO) || \
    defined(KRIPTA_G63_MAPA) || \
    defined(KRIPTA_G64) || \
    defined(KRIPTA_G64) || \
    defined(KRIPTA_A70) || \
    defined(KRIPTA_A70_MAXT) || \
    defined(KRIPTA_A70_MAX_MIB) || \
    defined(KRIPTA_A70_MIN_COMP_MIB) || \
    defined(KRIPTA_A70_DIAG) || \
    defined(KRIPTA_K31) || \
    defined(KRIPTA_K31_DIAG) || \
    defined(KRIPTA_K36) || \
    defined(KRIPTA_K36_SLOTS) || \
    defined(KRIPTA_K36_PF_NT) || \
    defined(KRIPTA_I60) || \
    defined(KRIPTA_I60_XREF) || \
    defined(KRIPTA_V4P) || \
    defined(KRIPTA_V4G) || \
    defined(KRIPTA_V5) || \
    defined(KRIPTA_K5U_KIB) || \
    defined(KRIPTA_I60_ZONA_KIB) || \
    defined(KRIPTA_K32) || \
    defined(KRIPTA_K32_MASK) || \
    defined(KRIPTA_K32_PTHREAD) || \
    defined(KRIPTA_K32_DIAG) || \
    defined(KRIPTA_K32_SELFTEST) || \
    defined(KRIPTA_P2) || \
    defined(KRIPTA_P2_SIN_MADV) || \
    defined(KRIPTA_P3) || \
    defined(KRIPTA_P3_FONDO) || \
    defined(KRIPTA_P6) || \
    defined(KRIPTA_P6_FM) || \
    defined(KRIPTA_P7) || \
    defined(BP_P3_PASO) || \
    defined(BP_P6_MIN_PX) || \
    defined(BP_P6_TROZO_PX) || \
    defined(BP_P6_FM_MASCARA) || \
    defined(BP_P7_POR_HILO) || \
    defined(BP_P7_FILAS_MIN) || \
    defined(KRIPTA_B1) || \
    defined(KRIPTA_GU1) || \
    defined(KRIPTA_BG1_FILAS) || \
    defined(KRIPTA_BG1_DIAG) || \
    defined(KRIPTA_B2) || \
    defined(KRIPTA_B2_LADO) || \
    defined(KRIPTA_F1) || \
    defined(KRIPTA_E1) || \
    defined(KRIPTA_OF1_PS) || \
    defined(KRIPTA_OF1_LD) || \
    defined(KRIPTA_OF1_SH1P) || \
    defined(KRIPTA_Q1_PSLIN) || \
    defined(KRIPTA_Q1_PSMEM) || \
    defined(KRIPTA_F2_BLOQUE) || \
    defined(KRIPTA_F2_SONDA) || \
    defined(KRIPTA_F2_ANGULO) || \
    defined(KRIPTA_F2_MEZCLA) || \
    defined(KRIPTA_F2_SINFILTRO) || \
    defined(KRIPTA_Q1_TEXBIL) || \
    defined(KRIPTA_Q1_MASK5) || \
    defined(KRIPTA_Q1_ADLER) || \
    defined(KRIPTA_Q1_COUNT) || \
    defined(KRIPTA_C1) || \
    defined(KRIPTA_C1_OPS) || \
    defined(KRIPTA_C1_FILAS) || \
    defined(KRIPTA_C1_DIAG) || \
    defined(KRIPTA_G2_FIJO) || \
    defined(KRIPTA_G2_RGB8) || \
    defined(KRIPTA_G2_FUSION) || \
    defined(KRIPTA_G4_OCLU) || \
    defined(KRIPTA_G4_OCLU_DIAG) || \
    defined(KRIPTA_R2_BRENT) || \
    defined(KRIPTA_R2_JIT) || \
    defined(KRIPTA_R2_P1) || \
    defined(KRIPTA_KP_CADENA) || \
    defined(KRIPTA_KP16) || \
    defined(KRIPTA_KP_TROZOS) || \
    defined(KRIPTA_KP_SONDA) || \
    defined(KRIPTA_KP2_CEB) || \
    defined(KRIPTA_KP2_FIRM) || \
    defined(KRIPTA_KP2_W0) || \
    defined(KRIPTA_KP2_WS) || \
    defined(KRIPTA_KP2_SLOTS) || \
    defined(KRIPTA_KP2_SLOTS_T) || \
    defined(KRIPTA_KP2_PAR) || \
    defined(KRIPTA_KP2_DIAG) || \
    defined(KRIPTA_KP2_CENSO) || \
    defined(KRIPTA_G4_OCLU_BLQ) || \
    defined(KRIPTA_G4_OCLU_FRANJA_LOG2) || \
    defined(KRIPTA_G4_OCLU_MAX_MIB) || \
    defined(KRIPTA_G4_OCLU_TESELA_LOG2) || \
    defined(KRIPTA_OV2) || \
    defined(KRIPTA_OV2_MIN_ACT) || \
    defined(KRIPTA_OV2_FILAS) || \
    defined(KRIPTA_OV2_TROZO) || \
    defined(KRIPTA_OV2_SUB) || \
    defined(KRIPTA_OV2_EMPINADA) || \
    defined(KRIPTA_OV2_PAREJAS) || \
    defined(KRIPTA_OV2_LOTE_MIB) || \
    defined(KRIPTA_OV2_RAMPA) || \
    defined(KRIPTA_FIJO_QOS) || \
    defined(KRIPTA_FIJO_REUSO) || \
    defined(KRIPTA_FIJO_REUSO_MIB) || \
    defined(KRIPTA_FIJO_F1WS) || \
    defined(KRIPTA_FIJO_FONDO) || \
    defined(KRIPTA_FIJO_FONDO_PX) || \
    defined(KRIPTA_P7_POR_HILO) || \
    defined(KRIPTA_FIJO_SONDA) || \
    defined(KRIPTA_FIJO_OBJSTM) || \
    defined(KRIPTA_FIJO_FRANJAS) || \
    defined(KRIPTA_AO_TUB) || \
    defined(KRIPTA_K5_TOPE) || \
    defined(KRIPTA_BZ_TRAMOS) || \
    defined(KRIPTA_BAO_SLOTS) || \
    defined(KRIPTA_A2) || \
    defined(KRIPTA_A2_DIAG) || \
    defined(KRIPTA_A2_SOLO_RECTS) || \
    defined(KRIPTA_A2_SOLO_CURVAS) || \
    defined(KRIPTA_H1_IDX) || \
    defined(KRIPTA_AO_TROZO_KIB) || \
    defined(KRIPTA_AO_VENT) || \
    defined(KRIPTA_AO_RESTA) || \
    defined(KRIPTA_AO_ZONA_KIB) || \
    defined(KRIPTA_AO_MIN_KIB) || \
    defined(KRIPTA_G2_FUSION_MAX_PX) || \
    defined(KRIPTA_G2_FUSION_COLA_MIB) || \
    defined(KRIPTA_G2_FUSION_TRABAJO_KIB) || \
    defined(KRIPTA_G2_FUSION_GRANDE_PX) || \
    defined(KRIPTA_G2_FUSION_LDUMAX)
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
#define KRIPTA_KX_MAC 1
#define KRIPTA_K8 1
#define KRIPTA_K4 1
#define KRIPTA_K25 1
#define KRIPTA_K27 1
/* STACK (Kripta Studios, 2026-12-18): K42, K35, K40, K2839 */
#define KRIPTA_K42 1
#define KRIPTA_K42_MAXT 6
#define KRIPTA_K42_MIN_WORK 2000000u
#define KRIPTA_K35 1
#define KRIPTA_K35_MIN_OUT 0
#define KRIPTA_K35_SINGLES 1
#define KRIPTA_K40 1
#define KRIPTA_K28 15
/* REAPERTURA (Kripta Studios, 2026-12-18; ensamble_final/ensamblar_reapertura.py): KRIPTA_K5=1, KRIPTA_K5B=1, KRIPTA_K5B_SLOTS=10, KRIPTA_K5B_CHUNK_KIB=192, KRIPTA_K5C=1; sin K18 */
#define KRIPTA_K5 1
#define KRIPTA_K5B 1
#define KRIPTA_K5B_SLOTS 10
#define KRIPTA_K5B_CHUNK_KIB 192
#define KRIPTA_K5C 1
/* GIGAPIXEL_Q2 (Kripta Studios, 2026-12-18): variante g61: KRIPTA_G60=1, KRIPTA_G61=1 */
#define KRIPTA_G60 1
#define KRIPTA_G61 1
/* GIGAPIXEL_Q2 G63 (Kripta Studios, 2026-12-18): variante g63: KRIPTA_G60_ZONA_KIB=1024, KRIPTA_G63_CAB=1, KRIPTA_G63_NUCLEO=1, KRIPTA_G63_MAPA=1 */
#define KRIPTA_G60_ZONA_KIB 1024
#define KRIPTA_G63_CAB 1
#define KRIPTA_G63_NUCLEO 1
#define KRIPTA_G63_MAPA 1
/* GIGAPIXEL_Q2 G64 (Kripta Studios, 2026-12-18): variante g64: KRIPTA_G64=1 */
#define KRIPTA_G64 1
/* CRIBA_CONJUNTA ronda 2 (Kripta Studios, 2026-12-18): variante fin_of1c */
#define KRIPTA_A70 1
#define KRIPTA_A70_MAXT 4
#define KRIPTA_A70_MAX_MIB 96
#define KRIPTA_A70_MIN_COMP_MIB 16
#define KRIPTA_K31 1
#define KRIPTA_K36 1
#define KRIPTA_K36_SLOTS 3
#define KRIPTA_I60_XREF 1
#define KRIPTA_V4P 1
#define KRIPTA_V4G 1
#define KRIPTA_F1 1
#define KRIPTA_E1 1
#define KRIPTA_B1 1
#define KRIPTA_GU1 1
#define KRIPTA_B2 1
#define KRIPTA_C1 1
#define KRIPTA_G2_FIJO 1
#define KRIPTA_G2_FUSION 1
#define KRIPTA_OF1_PS 1
#define KRIPTA_OF1_LD 1
#define KRIPTA_OF1_SH1P 1
#define KRIPTA_P6 1
#define KRIPTA_P6_FM 1
#define BP_P6_FM_MASCARA 0x7DFu
#define KRIPTA_BG1_FILAS 16
#define KRIPTA_B2_LADO 16
#define KRIPTA_C1_OPS 2048
#define KRIPTA_C1_FILAS 16
#define KRIPTA_G2_FUSION_MAX_PX (16u * 1024u * 1024u)
#define KRIPTA_G2_FUSION_COLA_MIB 64u
#define KRIPTA_G2_FUSION_TRABAJO_KIB 512u
#define KRIPTA_G2_FUSION_GRANDE_PX 32768u
/* Q1/encargo 2 (Kripta Studios, 2026-12-19): variante q2_texbil */
#define KRIPTA_Q1_PSMEM 1
#define KRIPTA_Q1_TEXBIL 1
/* F2 (Kripta Studios, 2026-12-19): variante f2_b16sam */
#define KRIPTA_F2_BLOQUE 16
#define KRIPTA_F2_SONDA 1
#define KRIPTA_F2_ANGULO 1
#define KRIPTA_F2_MEZCLA 1
/* criba_conjunta/capa_g4.py (2026-12-19): G4_OCLU (contra_galgo_g1) */
#define KRIPTA_G4_OCLU 1
#define KRIPTA_G4_OCLU_BLQ 16
#define KRIPTA_G4_OCLU_FRANJA_LOG2 4
#define KRIPTA_G4_OCLU_MAX_MIB 512u
#define KRIPTA_G4_OCLU_TESELA_LOG2 3
/* criba_conjunta/capa_ao.py (2026-12-19): AO_TUB (abismo_ovillo_ao) */
#define KRIPTA_AO_TUB 1
/* criba_conjunta/capa_tope.py (2026-12-19): K5_TOPE */
#define KRIPTA_K5_TOPE 1
/* criba_conjunta/capa_h1idx.py (2026-12-19): H1_IDX (holistico_h1) */
#define KRIPTA_H1_IDX 1
/* empaque_e1/capa_r2.py (2026-12-19): R2 (Brent exacto en K0 y F1; JIT de F2). KRIPTA_R2_P1 no: oráculo más lento */
#define KRIPTA_R2_BRENT 1
#define KRIPTA_R2_JIT 1
/* kret_port/capa_kp.py (2026-12-19): ports de kret arena-5f0974a (cadena perezosa) y reparto en trozos */
#define KRIPTA_KP_CADENA 1
#define KRIPTA_KP_TROZOS 1
/* kret_port/capa_kp16.py (2026-12-20): carriles de 16 bits para la cadena perezosa */
#define KRIPTA_KP16 1
/* kret_port2/capa_kp2.py (2026-12-19): ports de kret arena-5f0974a (CREDITOS.md) */
#define KRIPTA_KP2_CEB 1
#define KRIPTA_KP2_FIRM 1
#define KRIPTA_R2_P1 1
/* fijo_f1/capa_fijo.py (2026-12-19): FIJO OBJSTM+FRANJAS */
#define KRIPTA_FIJO_OBJSTM 1
#define KRIPTA_FIJO_FRANJAS 1
/* abismo_a2/capa_a2.py (2026-12-19): A2_PLUMA */
#define KRIPTA_A2 1
/* bao_b1/capa_bao.py (2026-12-19): AO_VENT64 */
#define KRIPTA_AO_VENT 64
#define KRIPTA_BAO_SLOTS 64
/* bao_b1/capa_bao.py (2026-12-19): BZ_TRAMOS */
#define KRIPTA_BZ_TRAMOS 1
/* ovillo_o2/capa_ov2.py (2026-12-19): OV2 (relleno por acumulación de área por coste) */
#define KRIPTA_OV2 1
#define KRIPTA_OV2_MIN_ACT 8192
#define KRIPTA_OV2_FILAS 32
#define KRIPTA_OV2_TROZO 65536
#define KRIPTA_OV2_SUB 1
#define KRIPTA_OV2_EMPINADA 1
#define KRIPTA_OV2_PAREJAS 1
#define KRIPTA_OV2_LOTE_MIB 64
#define KRIPTA_OV2_RAMPA 1
#elif defined(__linux__) && defined(__x86_64__)
#define KRIPTA_KX_LINUX 1
/* empaque_e1/capa_r2.py (2026-12-19): R2 (Brent exacto en K0) */
#define KRIPTA_R2_BRENT 1
#define KRIPTA_K8 1
#define KRIPTA_FIRST_QUARTERS 5
#define KRIPTA_K25 1
#endif

#if defined(KRIPTA_KX_MAC) || defined(KRIPTA_KX_LINUX)
#if !defined(KRIPTA_KX_MAC) /* REAPERTURA: K18 apagado en Mac arm64 */
#define KRIPTA_K18 1
#ifndef KRIPTA_K18_EXTRA /* F1b: Mac arm64 lo fija en su rama */
#define KRIPTA_K18_EXTRA 12
#endif
#endif
#if defined(KRIPTA_HAVE_LIBDEFLATE) && KRIPTA_HAVE_LIBDEFLATE
#define KRIPTA_K3 1
#define KRIPTA_K7 1
#define KRIPTA_K20 1
#endif
#endif

#endif /* KRIPTA_PROFILE_H */
