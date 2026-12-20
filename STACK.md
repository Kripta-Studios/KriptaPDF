# STACK sobre piloto_0145 (obra derivada)

Derivado de Kret-PDF-Engine v0.1.0 (no0bie), AGPL-3.0-only. Aportaciones de
Kripta Studios, 2026-12-18, generadas por ensamble_stack/ensamblar_stack.py.

Perfil: `f1b.json` (SHA-256 f115542d052a76003f65e774e11428fab3b8a620fdfb0a6b396413142c961bff).

| Propuesta | Macro | Activa (Mac arm64) | Qué hace |
|---|---|---|---|
| K42 | `KRIPTA_K42` | sí | volcado del lote de rectángulos por bandas de filas (Abismo) |
| K35 | `KRIPTA_K35` | sí | prólogo con marcadores en carril rápido PF_K4_ST_TFAST (Gigapíxel) |
| K40 | `KRIPTA_K40` | sí | suma RGB por intervalo en NEON (UADALP), solo AArch64 sin AVX2 (Gigapíxel) |
| K41 | `KRIPTA_K41` | no | XRef paralela: on_wave (K4 dual) y CONSUME K25 por filas (apertura de Infinito) |
| K43 | `KRIPTA_K43` | no | certificado PAIR/ONEPX por (quad, banda) en el bin de malla tipo 5, sin K31/K36 (Malla) |
| K2839 | `KRIPTA_K28 / KRIPTA_K39` | sí | K28=15: ola K4 a 15/16 (G2515); K39: un solo búfer de prelectura pread (RAM, Gigapíxel) |

Macros fijadas por `src/kripta_profile.h`: `KRIPTA_K42=1`, `KRIPTA_K42_MAXT=6`, `KRIPTA_K42_MIN_WORK=2000000u`, `KRIPTA_K35=1`, `KRIPTA_K35_MIN_OUT=0`, `KRIPTA_K35_SINGLES=1`, `KRIPTA_K40=1`, `KRIPTA_K28=15`, `KRIPTA_K18_EXTRA=8`.
Linux x86_64, otras plataformas y `-DKRIPTA_BASELINE`: idéntico a piloto_0145.
