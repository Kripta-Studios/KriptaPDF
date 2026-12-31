#!/usr/bin/env python3
# Genera src/contenido/kripta_anot_letras.inc: las letras y signos de fuera de WinAnsiEncoding que se escriben en los campos de
# formulario sin apariencia, con su ancho en Helvetica y en Times (en Courier todas miden lo mismo) y su nombre de glifo. Son
# las que están a la vez y con el mismo nombre en las doce caras de reserva del motor (src/fuentes/kripta_fnt_reserva.inc) y en el
# juego WGL4, que es el que traen las caras del sistema por las que se cambian; y, además, la S y la T con coma del rumano
# y cuatro letras cirílicas con tilde, que no están en WGL4 pero sí en esas caras.
#
# Uso: tools/generar_letras_campos.py. Necesita fontTools (hecho con la 4.60.2).
import io, os, re

from fontTools.ttLib import TTFont

raiz = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

WGL4 = (set(range(0x100, 0x180)) | set(range(0x1FA, 0x200)) | {0x2C9, 0x2D8, 0x2D9, 0x2DA, 0x2DB, 0x2DD, 0x2C7}
        | set(range(0x384, 0x3CF)) | set(range(0x401, 0x460)) - {0x40D, 0x450, 0x45D} | {0x490, 0x491}
        | set(range(0x1E80, 0x1E86)) | {0x1EF2, 0x1EF3}
        | {0x2015, 0x2017, 0x201B, 0x2032, 0x2033, 0x203C, 0x203E, 0x2044, 0x207F, 0x20A3, 0x20A4, 0x20A7}
        | {0x2105, 0x2113, 0x2116, 0x2126, 0x212E, 0x215B, 0x215C, 0x215D, 0x215E} | set(range(0x2190, 0x2196))
        | {0x2202, 0x2206, 0x220F, 0x2211, 0x2212, 0x2215, 0x2219, 0x221A, 0x221E, 0x221F, 0x2229, 0x222B, 0x2248}
        | {0x2260, 0x2261, 0x2264, 0x2265, 0xFB01, 0xFB02})
ADEMAS = {0x218, 0x219, 0x21A, 0x21B, 0x400, 0x40D, 0x450, 0x45D}


def cara(texto, i):
    m = re.search(r"kf_reserva_%d\[\d+\] = \{\n(.*?)\n\};" % i, texto, re.S)
    f = TTFont(io.BytesIO(bytes(int(x) for x in m.group(1).replace("\n", "").strip(",").split(","))))
    em, avances = f["head"].unitsPerEm, f["hmtx"].metrics
    return {u: (round(avances[g][0] * 1000 / em), g) for u, g in f.getBestCmap().items()}


def main():
    texto = open(os.path.join(raiz, "src", "fuentes", "kripta_fnt_reserva.inc"), encoding="utf-8").read()
    caras = [cara(texto, i) for i in range(12)]
    winansi = {ord(c) for c in bytes(range(32, 256)).decode("cp1252", "ignore")}
    letras = sorted(u for u in (WGL4 | ADEMAS) - winansi if len({c.get(u, (0, i))[1] for i, c in enumerate(caras)}) == 1)
    filas, fila = [], "   "
    for u in letras:
        x = " {0x%04X, %d, %d, \"%s\"}," % (u, caras[0][u][0], caras[4][u][0], caras[0][u][1])
        if len(fila) + len(x) > 118:
            filas.append(fila)
            fila = "   "
        fila += x
    filas.append(fila)
    salida = """/* SPDX-License-Identifier: AGPL-3.0-only */
/* Letras de fuera de WinAnsiEncoding que se escriben en los campos sin apariencia, por orden, con su ancho en Helvetica y en
 * Times y su nombre de glifo. GENERADO por el guion generar_letras_campos de tools: no editar a mano. */
static const struct {
    uint16_t u, helv, times;
    const char *nombre;
} bp_campo_letras[%d] = {
%s
};
""" % (len(letras), "\n".join(filas))
    open(os.path.join(raiz, "src", "contenido", "kripta_anot_letras.inc"), "w", encoding="utf-8", newline="\n").write(salida)
    print("%d letras" % len(letras))


main()
