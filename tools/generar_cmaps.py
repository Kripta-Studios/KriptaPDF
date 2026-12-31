#!/usr/bin/env python3
# Genera src/fuentes/kripta_cmaps.inc: los CMap predefinidos de ISO 32000-1 (9.7.5.2, tabla 118), menos Identity-H e Identity-V, que
# no necesitan tabla, sacados de los de Adobe. De cada uno quedan los rangos de códigos, los de CID, los notdef, el modo de
# escritura y el CMap del que parte; los rangos seguidos se juntan. Cada tabla va comprimida (zlib) por separado, con todos
# los números en grupos de 7 bits, el más bajo primero y el bit alto a 1 si sigue otro:
#   WMode · 0, o 1 + el índice del CMap del que parte · nº de rangos de códigos, y de cada uno: bytes, primero y último
#   · nº de notdef, y de cada uno: bytes, primero, último y CID · nº de rangos de CID de 1, de 2, de 3 y de 4 bytes
#   · de cada rango, lo que hay del final del anterior al principio, con signo (2v, o -2v - 1 si es negativo)
#   · de cada uno, último - primero · de cada uno, lo que va del CID con que acabó el anterior al primero, con signo.
#
# Uso: tools/generar_cmaps.py CARPETA, la de https://github.com/adobe-type-tools/cmap-resources (BSD de 3 cláusulas, ver
# NOTICE), con Adobe-Japan1-7, Adobe-GB1-6, Adobe-CNS1-7 y Adobe-Korea1-2.
import glob, os, re, sys, zlib

raiz = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIN_V = {"83pv-RKSJ", "90pv-RKSJ", "KSCpc-EUC"}  # la tabla 118 solo los trae en horizontal
NOMBRES = """GB-EUC GBpc-EUC GBK-EUC GBKp-EUC GBK2K UniGB-UCS2 UniGB-UTF16 B5pc HKscs-B5 ETen-B5 ETenms-B5 CNS-EUC UniCNS-UCS2
    UniCNS-UTF16 83pv-RKSJ 90ms-RKSJ 90msp-RKSJ 90pv-RKSJ Add-RKSJ EUC Ext-RKSJ UniJIS-UCS2 UniJIS-UCS2-HW UniJIS-UTF16
    KSC-EUC KSCms-UHC KSCms-UHC-HW KSCpc-EUC UniKS-UCS2 UniKS-UTF16""".split()
nombres = sorted(["H", "V"] + [n + "-H" for n in NOMBRES] + [n + "-V" for n in NOMBRES if n not in SIN_V])


def leer(nombre):
    f = [f for c in ("Japan1-7", "GB1-6", "CNS1-7", "Korea1-2") for f in glob.glob(os.path.join(sys.argv[1], "Adobe-" + c, "CMap", nombre))]
    if len(f) != 1:
        sys.exit("%s: %d ficheros" % (nombre, len(f)))
    t = re.sub(r"%.*", "", open(f[0], encoding="latin-1").read())

    def bloques(que, patron):
        return [m for b in re.findall(r"begin%s\b(.*?)end%s\b" % (que, que), t, re.S) for m in re.findall(patron, b)]

    hexa = r"<([0-9A-Fa-f]+)>\s*"
    esp = [(len(a) // 2, int(a, 16), int(b, 16)) for a, b in bloques("codespacerange", hexa + hexa)]
    cid = [(len(a) // 2, int(a, 16), int(b, 16), int(c)) for a, b, c in bloques("cidrange", hexa + hexa + r"(\d+)")]
    cid += [(len(a) // 2, int(a, 16), int(a, 16), int(c)) for a, c in bloques("cidchar", hexa + r"(\d+)")]
    ndf = [(len(a) // 2, int(a, 16), int(b, 16), int(c)) for a, b, c in bloques("notdefrange", hexa + hexa + r"(\d+)")]
    ndf += [(len(a) // 2, int(a, 16), int(a, 16), int(c)) for a, c in bloques("notdefchar", hexa + r"(\d+)")]
    padre = re.findall(r"/(\S+)\s+usecmap", t)
    juntos = []
    for r in sorted(cid):
        u = juntos[-1] if juntos else None
        if u and u[0] == r[0] and r[1] <= u[2]:
            sys.exit("%s: rangos que se solapan" % nombre)
        if u and u[0] == r[0] and u[2] + 1 == r[1] and u[3] + u[2] - u[1] + 1 == r[3]:
            juntos[-1] = (u[0], u[1], r[2], u[3])
        else:
            juntos.append(r)
    return int(re.search(r"/WMode\s+(\d)\s+def", t).group(1)), padre, esp, sorted(ndf), juntos


def num(v):
    o = b""
    while v > 127:
        o += bytes([v & 127 | 128])
        v >>= 7
    return o + bytes([v])


def con_signo(v):
    return num(2 * v if v >= 0 else -2 * v - 1)


filas, tablas, total = [], [], 0
for i, nombre in enumerate(nombres):
    wmode, padre, esp, ndf, cid = leer(nombre)
    if len(padre) > 1 or (padre and padre[0] not in nombres) or len(esp) > 32:
        sys.exit("%s: no cabe en el formato" % nombre)
    b = num(wmode) + num(nombres.index(padre[0]) + 1 if padre else 0)
    b += num(len(esp)) + b"".join(num(x) for r in esp for x in r) + num(len(ndf)) + b"".join(num(x) for r in ndf for x in r)
    b += b"".join(num(sum(r[0] == k for r in cid)) for k in (1, 2, 3, 4))
    fin = sig = 0
    d1 = d2 = d3 = b""
    for nb, lo, hi, c in cid:
        d1 += con_signo(lo - fin)
        d2 += num(hi - lo)
        d3 += con_signo(c - sig)
        fin, sig = hi, c + hi - lo
    b += d1 + d2 + d3
    z = zlib.compress(b, 9)
    total += len(z)
    lineas, linea = [], ""
    for x in z:
        if len(linea) + 4 > 120:
            lineas.append(linea)
            linea = ""
        linea += "%d," % x
    tablas.append("static const uint8_t kf_cmap_%d[%d] = { /* %s */\n%s\n};" % (i, len(z), nombre, "\n".join(lineas + [linea])))
    filas.append('    {"%s", kf_cmap_%d, sizeof(kf_cmap_%d), %d},' % (nombre, i, i, len(b)))

open(os.path.join(raiz, "src", "fuentes", "kripta_cmaps.inc"), "w", encoding="utf-8", newline="\n").write("""/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los CMap predefinidos de ISO 32000-1 (9.7.5.2, tabla 118) menos Identity-H e Identity-V, incluidos en kripta_fuentes.c.
 * GENERADO por el guion generar_cmaps de tools, donde está el formato: no editar a mano. %d bytes.
 *
 * Versión modificada (otro formato) de los CMap de Adobe:
 *   Copyright 1990-2023 Adobe. All rights reserved.
 *   Licencia BSD de 3 cláusulas (ver NOTICE y LICENSES/cmap-resources-BSD.txt). */
%s
/* Por orden de nombre. */
static const struct {
    const char *nombre;
    const uint8_t *datos; /* zlib */
    uint32_t n, entero;   /* bytes, y los que son sin comprimir */
} kf_cmaps[] = {
%s
};
""" % (total, "\n".join(tablas), "\n".join(filas)))
print("%d CMap, %d bytes" % (len(nombres), total))
