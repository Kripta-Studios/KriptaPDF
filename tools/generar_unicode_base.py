#!/usr/bin/env python3
# Genera src/kripta_fnt_unicode.h: el Unicode de cada código de las tres codificaciones base (Standard,
# WinAnsi, MacRoman), derivado de las tablas de src/kripta_fnt_datos.h (los nombres de cada codificación y
# la Adobe Glyph List) con la misma regla que kfp_unicode_de_nombre. Uso: tools/generar_unicode_base.py
import os, re, sys

raiz = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
datos = open(os.path.join(raiz, "src", "kripta_fnt_datos.h"), encoding="utf-8").read()


def tabla_nombres(nombre):
    m = re.search(r"static const char \*const %s\[256\] = \{(.*?)\};" % nombre, datos, re.S)
    v = re.findall(r'"([^"]*)"', m.group(1))
    if len(v) != 256:
        sys.exit("%s: %d entradas" % (nombre, len(v)))
    return v


m = re.search(r"static const kfd_agl_ent kfd_agl\[KFD_N_AGL\] = \{(.*?)\n\};", datos, re.S)
agl = {n: int(c, 16) for n, c in re.findall(r'\{"([^"]+)",0x([0-9A-F]+)\}', m.group(1))}


def unicode_de(nombre):
    k = nombre.split(".")[0]
    if not k:
        return 0
    if k in agl:
        return agl[k]
    if len(k) >= 7 and k.startswith("uni"):
        h = k[3:7]
    elif 5 <= len(k) <= 7 and k.startswith("u"):
        h = k[1:]
    else:
        return 0
    if not re.fullmatch(r"[0-9A-F]+", h):
        return 0
    v = int(h, 16)
    return v if v <= 0x10FFFF and not 0xD800 <= v <= 0xDFFF else 0


filas = []
for nombre in ("kfd_standard", "kfd_winansi", "kfd_macroman"):
    u = [unicode_de(n) if n else 0 for n in tabla_nombres(nombre)]
    if max(u) > 0xFFFF:
        sys.exit("%s: Unicode fuera del plano básico" % nombre)
    lineas = ["        " + ", ".join("0x%04X" % x for x in u[i:i + 12]) + "," for i in range(0, 256, 12)]
    filas.append("    {\n" + "\n".join(lineas) + "\n    },")

salida = """/* SPDX-License-Identifier: AGPL-3.0-only */
/* Kripta Studios, 2026-12-20: Unicode de cada código de las codificaciones base de las fuentes simples
 * (0 Standard, 1 WinAnsi, 2 MacRoman; 0 = .notdef). GENERADO por tools/generar_unicode_base.py a partir de
 * kripta_fnt_datos.h: no editar a mano. Es kfp_unicode_de_nombre de kfd_standard, kfd_winansi y
 * kfd_macroman, en una tabla sin punteros. */
#ifndef KRIPTA_FNT_UNICODE_H
#define KRIPTA_FNT_UNICODE_H
#include <stdint.h>

static const uint16_t kfd_unicode_base[3][256] = {
%s
};

#endif
""" % "\n".join(filas)
open(os.path.join(raiz, "src", "kripta_fnt_unicode.h"), "w", encoding="utf-8").write(salida)
