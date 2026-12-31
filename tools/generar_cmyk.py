#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Genera src/color/kripta_cmyk.c: las tablas con que se pasa DeviceCMYK a RGB, sacadas de un perfil ICC.

  python3 -I tools/generar_cmyk.py CGATS001Compat-v2-micro.icc > src/color/kripta_cmyk.c

El perfil es CGATS001Compat-v2-micro.icc, de https://github.com/saucecontrol/Compact-ICC-Profiles (commit bdd8466, CC0 1.0):
la caracterización CGATS TR 001 (offset SWOP) con el blanco y el negro ya llevados a los de D50, así que su conversión es la
colorimétrica relativa con compensación de punto negro. Las curvas y los nodos salen de su etiqueta A2B0, de CMYK a Lab
(lut16Type, ICC.1:2001-04, 6.5.7), sin ajustar nada; la curva de sRGB se calcula aquí.
"""
import hashlib
import struct
import sys

SHA256 = "73e1ba37d2bad5bab2a964f40a9eed96209666efc067c3322626214bbef234a0"
CURVA, NIVELES = 48, 6  # muestras de cada curva de entrada y nodos por tinta


def leer_a2b0(datos):
    """Las cuatro curvas de entrada y los nodos (C, M, Y, K; K es la que más corre) de A2B0, en enteros de 16 bits."""
    etiquetas = {}
    for i in range(struct.unpack_from(">I", datos, 128)[0]):
        nombre, pos, n = struct.unpack_from(">4sII", datos, 132 + 12 * i)
        etiquetas[nombre] = datos[pos:pos + n]
    t = etiquetas[b"A2B0"]
    n = 4 * CURVA + 3 * NIVELES ** 4 + 6
    v = struct.unpack(">%dH" % n, t[52:52 + 2 * n])
    assert datos[16:24] == b"CMYKLab " and t[:4] == b"mft2" and tuple(t[8:11]) == (4, 3, NIVELES)
    assert struct.unpack_from(">HH", t, 48) == (CURVA, 2) and v[-6:] == (0, 65535) * 3, "curvas de salida no lineales"
    return [v[CURVA * i:CURVA * (i + 1)] for i in range(4)], [v[i:i + 3] for i in range(4 * CURVA, n - 6, 3)]


def xyz(v):
    """f(X/Xn), f(Y/Yn) y f(Z/Zn) de un nodo Lab de 16 bits (6.3.4.2: L* = 100 y a* = b* = 0 son 65280, 32768 y 32768)."""
    fy = (v[0] / 652.8 + 16) / 116
    return fy + (v[1] / 256 - 128) / 500, fy, fy - (v[2] / 256 - 128) / 200


def lugar(c, x):
    """Dónde cae la tinta x, de 0 a 1, en los nodos, de 0 a 5."""
    x *= CURVA - 1
    j = min(int(x), CURVA - 2)
    return (c[j] + (c[j + 1] - c[j]) * (x - j)) * (NIVELES - 1) / 65535


def srgb(x):
    return 12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055


def main():
    with open(sys.argv[1], "rb") as f:
        datos = f.read()
    if hashlib.sha256(datos).hexdigest() != SHA256:
        sys.exit("no es el perfil esperado (sha256 %s)" % SHA256)
    curvas, nodos = leer_a2b0(datos)
    print("""/* SPDX-License-Identifier: AGPL-3.0-only */
/* Las tablas de kripta_cmyk.h (Kripta Studios, 2026-12-23). Las curvas y los nodos son los de la etiqueta A2B0 de
 * CGATS001Compat-v2-micro.icc, de saucecontrol/Compact-ICC-Profiles (CC0 1.0). No se editan a mano: el generador está en
 * NOTICE. */
#include "kripta_cmyk.h"

/* Dónde cae cada muestra de 8 bits de C, M, Y y K en los nodos. */
const float kripta_cmyk_lugar8[4][256] = {""")
    for c in curvas:
        v = ["%.7ff" % lugar(c, i / 255) for i in range(256)]
        print("    {" + ",\n     ".join(", ".join(v[i:i + 8]) for i in range(0, 256, 8)) + "},")
    print("};\n\nconst float kripta_cmyk_curvas[4][CMYK_CURVA] = {")
    for c in curvas:
        filas = [", ".join("%d" % x for x in c[i:i + 16]) for i in range(0, CURVA, 16)]
        print("    {" + ",\n     ".join(filas) + "},")
    print("};\n\n/* f(X), f(Y) y f(Z) de cada nodo; K es la que más corre. */")
    print("const float kripta_cmyk_nodos[CMYK_NODOS][4] = {")
    for i in range(0, len(nodos), 3):
        print("    " + " ".join("{%.8ff, %.8ff, %.8ff, 0}," % xyz(v) for v in nodos[i:i + 3]))
    print("};\n\n/* La curva de sRGB: de 0 a 1/16, cada 1/4096; de ahí a 1, cada 1/512. */")
    print("const float kripta_cmyk_srgb[CMYK_SRGB] = {")
    curva = [srgb(i / 4096) for i in range(256)] + [srgb(i / 512) for i in range(32, 513)]
    for i in range(0, len(curva), 10):
        print("    " + " ".join("%.7ff," % x for x in curva[i:i + 10]))
    print("};")


if __name__ == "__main__":
    main()
