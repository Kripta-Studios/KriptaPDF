#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Comprobaciones deterministas del preprocesador de KriptaPDF (Kripta Studios). Sin dependencias; sale con 1 si
# alguna falla. Uso: python3 tools/comprobar_macros.py [RAIZ]
#  1. src/kripta_profile.h es la única fuente de las macros que define: ningún otro fichero las #define.
#  2. La lista #error del perfil contiene exactamente esas macros, KRIPTA_HAVE_LIBDEFLATE y los ajustes internos BP_*
#     que la fuente define con su propio valor (para que nadie los pise con -D).
#  3. Toda macro que define el perfil se usa en algún otro fichero.
#  4. Toda KRIPTA_* que se usa fuera de comentarios la define el perfil o la propia fuente (guardas de inclusión y
#     constantes locales), o es KRIPTA_BASELINE / KRIPTA_HAVE_LIBDEFLATE: no hay interruptores que nada activa.
#  5. Los comentarios no citan documentos ni guiones internos que no están en el repositorio.
#  6. Trinquete: el número de condicionales de preprocesador (#if/#ifdef/#ifndef/#elif) en src/ e include/ no sube
#     de TOPE_CONDICIONALES. Si baja, baja también el tope.
#  7. Los archivos .c, .h, .inc y .cmake que citan los comentarios existen (o están en AJENOS).
#  8. Ningún comentario manda activar una capa con -DKRIPTA_*, salvo KRIPTA_BASELINE: las activa el perfil.
import glob, os, re, sys
TOPE_CONDICIONALES = 552
R = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PERFIL = os.path.join(R, "src", "kripta_profile.h")
# Los que citan los comentarios sin estar aquí: el que genera CMake, uno del compilador y, como origen de lo adaptado (ver
# NOTICE), los de Quijote 2 y los de kret-pdf-engine arena-5f0974a.
AJENOS = {"kripta_kx_build.h", "arm_neon.h", "imagen.c", "inflar.c", "inflar_nucleo.h", "fichero.c", "compone.c",
          "bp_ps_fast.h", "bp_int_shade.h", "bp_int_run.h"}
DOC_PERMITIDOS = {"NOTICE", "README", "LICENSE", "COPYING"}

def partir(t):
    """(código sin comentarios, lista de comentarios) respetando cadenas y caracteres."""
    cod, com = [], []; i = 0; n = len(t)
    while i < n:
        c = t[i]
        if c in "\"'":
            j = i + 1
            while j < n and t[j] != c: j += 2 if t[j] == "\\" else 1
            cod.append(t[i:j + 1]); i = j + 1
        elif t.startswith("/*", i):
            j = t.find("*/", i + 2); j = n if j < 0 else j + 2
            com.append(t[i:j]); cod.append(re.sub(r"[^\n]", " ", t[i:j])); i = j
        elif t.startswith("//", i):
            j = t.find("\n", i); j = n if j < 0 else j
            com.append(t[i:j]); cod.append(" " * (j - i)); i = j
        else:
            cod.append(c); i += 1
    return "".join(cod), com

fallos = []
ficheros = sorted(f for f in glob.glob(os.path.join(R, "src", "*")) + glob.glob(os.path.join(R, "src", "*", "*")) + glob.glob(os.path.join(R, "include", "*"))
                  if os.path.isfile(f) and os.path.join("src", "windows") not in f)
src = {f: partir(open(f, encoding="utf-8", errors="replace").read()) for f in ficheros}
perfil, _ = src[PERFIL]
i_err = perfil.find("#error")
lista = re.findall(r"defined\((\w+)\)", perfil[:i_err])
defs_perfil = set(re.findall(r"#\s*define\s+(\w+)", perfil[i_err:])) - {"KRIPTA_PROFILE_H"}
otros = {f: v for f, v in src.items() if f != PERFIL}
defs_fuente = {}
for f, (cod, _) in otros.items():
    for m in re.findall(r"(?m)^[ \t]*#[ \t]*define[ \t]+(\w+)", cod): defs_fuente.setdefault(m, f)
rel = lambda f: os.path.relpath(f, R)
# 1
for m in sorted(defs_perfil & set(defs_fuente)):
    fallos.append(f"1: {m} la define el perfil y también {rel(defs_fuente[m])}")
# 2
esperada = defs_perfil | {"KRIPTA_HAVE_LIBDEFLATE"}
for m in lista:
    if m not in esperada and not (m.startswith("BP_") and m in defs_fuente):
        fallos.append(f"2: {m} está en la lista #error pero ni el perfil ni la fuente la definen")
for m in sorted(esperada - set(lista)):
    fallos.append(f"2: {m} la define el perfil pero falta en la lista #error (se podría pisar con -D)")
if len(lista) != len(set(lista)): fallos.append("2: la lista #error tiene nombres repetidos")
# 3
todo = "\n".join(cod for cod, _ in otros.values())
for m in sorted(defs_perfil):
    if not re.search(r"\b" + m + r"\b", todo): fallos.append(f"3: el perfil define {m} y ningún fichero la usa")
# 4
for f, (cod, _) in otros.items():
    for n, l in enumerate(cod.split("\n"), 1):
        for m in re.findall(r"\bKRIPTA_[A-Z0-9_]+\b", l):
            if m not in defs_perfil and m not in defs_fuente and m not in ("KRIPTA_BASELINE", "KRIPTA_HAVE_LIBDEFLATE"):
                fallos.append(f"4: {rel(f)}:{n}: {m} no la define nadie (¿interruptor muerto?)")
# 5
for f, (_, coms) in src.items():
    for c in coms:
        for d in re.findall(r"\b([A-Za-z][A-Za-z0-9_]*)\.md\b", c):
            if d.split("_")[0].upper() not in DOC_PERMITIDOS and d.upper() not in DOC_PERMITIDOS:
                fallos.append(f"5: {rel(f)}: el comentario cita {d}.md, que no está en el repositorio")
        for p in re.findall(r"\b([a-z][a-z0-9_]*)\.py\b", c):
            if p != "referencia":
                fallos.append(f"5: {rel(f)}: el comentario cita {p}.py, que no está en el repositorio")
# 6
cond = sum(len(re.findall(r"(?m)^[ \t]*#[ \t]*(?:if|ifdef|ifndef|elif)\b", cod)) for cod, _ in src.values())
if cond > TOPE_CONDICIONALES:
    fallos.append(f"6: {cond} condicionales de preprocesador; el tope es {TOPE_CONDICIONALES}")
# 7 y 8
existen = AJENOS | {f for d in ("src", "include", "tests", "tools", "cmake", "third_party") for _, _, fs in os.walk(os.path.join(R, d))
                    for f in fs}
for f, (_, coms) in src.items():
    for c in coms:
        for a in re.findall(r"(?<![\w<])([A-Za-z]\w{3,}\.(?:inc|cmake|c|h))\b(?!>)", c):
            if a not in existen: fallos.append(f"7: {rel(f)}: el comentario cita {a}, que no existe")
        for m in re.findall(r"-D(KRIPTA_\w+)", c):
            if m != "KRIPTA_BASELINE": fallos.append(f"8: {rel(f)}: el comentario activa {m} con -D; lo decide kripta_profile.h")
for x in fallos: print(x)
print(f"comprobar_macros: {len(fallos)} fallos; {len(defs_perfil)} macros en el perfil, {len(lista)} en la lista #error, "
      f"{cond} condicionales (tope {TOPE_CONDICIONALES})")
sys.exit(1 if fallos else 0)
