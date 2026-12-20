# Kret-PDF-Engine KX (obra derivada)

Derivado de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Aportaciones de
Kripta Studios, 2026-12-18, generadas por ensamblar.py.

- Mac arm64: g4
- Linux x86_64: k8+reparto (KRIPTA_FIRST_QUARTERS=5)
- Otras plataformas o `-DKRIPTA_BASELINE`: K0
- Índice: k20
- Anillo: 12
- K25 (CONSUME por filas, `KRIPTA_K25`): linux_x86_64, mac_arm64; ABI de `bp_par_flate_opts` fijada por `src/kripta_profile.h`, incluido desde `src/bp_par_flate.h`
- K27 (prefijos cerrados, `KRIPTA_K27`): `k27.patch` sobre K0 limpio, solo Mac arm64. Cambia la ABI de `bp_path`: `src/kripta_profile.h` se incluye en la línea 2 de `src/bp_internal.h`, antes de `bp_path`, y rige en todas las unidades que la usan. Linux, otras plataformas y `-DKRIPTA_BASELINE`: layout y código K0. Las tres llamadas `BP_K27_NOTE` de `src/bp_render.c` van además bajo `#ifdef KRIPTA_K27`, de modo que sin la macro el preprocesado es el de K0 + `k18.patch`. Ajustes internos de K27 (`BP_K27_*`, `KRIPTA_K27_DIAG`) por `-D`: `#error`. Hashes puros, normalización y orden de hunks en `../inventario.json` (`cambios.*.k27`); sin afirmaciones de rendimiento

Activación en `src/kripta_profile.h`. Orígenes y diffs: inventario de ensamblado interno (no publicado); el historial de este repositorio y NOTICE recogen la procedencia.

El índice usa libdeflate 1.24 estática (licencia en `COPYING.libdeflate`).
Sin rutas en `cmake/kripta_kx.cmake` se compila la copia de `third_party/libdeflate`
(release 1.24 sin programas; es lo que usa el build sin opciones). Sin índice: `-DKRIPTA_LIBDEFLATE_VENDOR=OFF`.

kret_port (KRIPTA_KP_CADENA y endurecimientos de bp_ps.c, bp_render.c y bp_stream.c): código
adaptado de kret-pdf-engine, etiqueta arena-5f0974a (commit 5f0974a, 2026-12-19), (c) no0bie,
AGPL-3.0-only. Detalle en NOTICE (sección 2).

KP16 (KRIPTA_KP16, cadena del enigma en carriles de 16 bits): código propio de Kripta Studios;
la idea viene de BoquitaPDF 1.5.0 (AlekJulM, MIT). Detalle en NOTICE (sección 2).
