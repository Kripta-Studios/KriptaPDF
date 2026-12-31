#!/usr/bin/env python3
# Genera src/fuentes/kripta_fnt_reserva.inc: las doce caras de reserva para las fuentes estándar sin incrustar, sacadas de
# las URW base35, versión 20200910 (Nimbus Sans, Nimbus Roman y Nimbus Mono PS; AGPL-3.0, ver NOTICE). De cada una
# quedan los contornos y los avances, sin tocar, de los caracteres de las codificaciones de PDF (Standard, WinAnsi
# y MacRoman), el latín extendido A, el griego, el cirílico y los símbolos corrientes; se quitan las indicaciones de
# ajuste y las tablas que el lector del motor no usa. De Standard Symbols PS y D050000L, las que hacen de Symbol y
# ZapfDingbats, quedan todos los glifos, en un CFF suelto con la codificación propia de la fuente.
#
# Uso: tools/generar_fuentes_reserva.py CARPETA_DE_LAS_FUENTES
# Los OTF y los Type 1 son los de la carpeta fonts de https://github.com/ArtifexSoftware/urw-base35-fonts, etiqueta 20200910.
# Necesita fontTools (hecho con la 4.69.1).
import hashlib, io, os, re, sys

from fontTools import subset
from fontTools.t1Lib import T1Font
from fontTools.ttLib import TTFont

raiz = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CARAS = [f + "-" + e for f in ("NimbusSans", "NimbusRoman", "NimbusMonoPS")
         for e in ("Regular", "Bold", "Italic", "BoldItalic")]  # el orden de KF_SANS, KF_SERIF y KF_MONO
SIMBOLOS = ["StandardSymbolsPS", "D050000L"]
SHA256 = {
    "NimbusSans-Regular": "7c25be4d78155523080ab85b10277150657ff7dabbcad7037bdd536c9b6d0d08",
    "NimbusSans-Bold": "7f33328e6b4d4cd21b45fa625791928c9407dc702db6780e56b09ca9a3ecaa67",
    "NimbusSans-Italic": "7b0bef5686aa58c0fd0f0d01beeae56664208490e30ca6a25431281c9a0c6402",
    "NimbusSans-BoldItalic": "3f47fb34fcb7de09f8cbc9f305191340ddebf7a068419f4bb5f49287dea59b87",
    "NimbusRoman-Regular": "fd41669443616a7ae890c42e53a58f47fa24a940fd1e367acaff665cf5b6e9d8",
    "NimbusRoman-Bold": "e0ad81923bc6d85d5426f796217c87963ca1ae3c65e22c87a25b6c6353de299e",
    "NimbusRoman-Italic": "b7c424e6cb79baddfcdcd9a9d87f9fc4fdd06f0e5160066e2b2e47bcd647c7b9",
    "NimbusRoman-BoldItalic": "c84bcb17ab4ee54f16dadad6a3b0b2df37a24f9fc812897c4a59eeca785a5dec",
    "NimbusMonoPS-Regular": "4f225ca8e13acb16f733ce741693105e527d5f7a5443901b9ecc190fca4e149b",
    "NimbusMonoPS-Bold": "f036d05d2168c7f71cb11d31e81d11133f3d09711e24ebde19d08a24842384d5",
    "NimbusMonoPS-Italic": "7f1f85498027e07befadd3c7592518909b9e8c7f96ee5615e0b21be0c399c4b4",
    "NimbusMonoPS-BoldItalic": "a67ed9e364c933c79fc3ce88e17a0265334697c184b065407e754d43cbbf6d0a",
    "StandardSymbolsPS": "df570efda2df425dbfc004e4e5f77c55ca1b47f8ff28ad60dfad0fccf422b0bd",
    "D050000L": "a7bd946b69ae526328f26b5339fb31057dd40950d7b60598f36b2bd06542f105",
}
TABLAS = ["CFF ", "cmap", "head", "hhea", "hmtx", "maxp"]


def caracteres():
    t = open(os.path.join(raiz, "src", "fuentes", "kripta_fnt_unicode.inc"), encoding="utf-8").read()
    u = {int(x, 16) for x in re.findall(r"\b0x([0-9A-F]{4})\b", t)} - {0}
    u |= set(range(0x100, 0x180)) | set(range(0x218, 0x21C))               # latín extendido A; S y T con coma
    u |= set(range(0x384, 0x3CF)) | set(range(0x400, 0x460)) | {0x490, 0x491}  # griego y cirílico
    u |= set(range(0x2010, 0x2027)) | set(range(0x2030, 0x2040)) | {0x2070, 0x207F}
    u |= {0x2105, 0x2113, 0x2116, 0x2126, 0x212E} | set(range(0x215B, 0x215F)) | set(range(0x2190, 0x2196))
    u |= set(range(0x2200, 0x2266))                                        # operadores matemáticos
    return u


def reducir(ruta, u):
    o = subset.Options(hinting=False, layout_features=[], name_IDs=[], glyph_names=True, notdef_outline=True)
    o.drop_tables += ["FFTM"]
    f = TTFont(ruta, recalcTimestamp=False)
    s = subset.Subsetter(o)
    s.populate(unicodes=u)
    s.subset(f)
    for t in list(f.keys()):
        if t not in TABLAS and t != "GlyphOrder":
            del f[t]
    b = io.BytesIO()
    f.save(b)
    return b.getvalue(), f["maxp"].numGlyphs


def simbolos(carpeta, cara):
    """El CFF de la cara, con la codificación de su Type 1 (la del OpenType de Symbol está vacía)."""
    f = TTFont(os.path.join(carpeta, cara + ".otf"), recalcTimestamp=False)
    o = subset.Options(hinting=False, layout_features=[], glyph_names=True, notdef_outline=True)
    o.drop_tables += ["FFTM"]
    s = subset.Subsetter(o)
    s.populate(glyphs=f.getGlyphOrder())
    s.subset(f)
    cod = T1Font(os.path.join(carpeta, cara + ".t1"))["Encoding"]
    cod = [n if n in f.getGlyphOrder() and c != 128 else ".notdef" for c, n in enumerate(cod)]  # 128: sin uso en Adobe
    f["CFF "].cff[0].Encoding = cod
    b = io.BytesIO()
    f.save(b)
    return TTFont(b).getTableData("CFF ")


def comprobar(ruta, cara):
    if hashlib.sha256(open(ruta, "rb").read()).hexdigest() != SHA256[cara]:
        sys.exit("%s no es la de la versión 20200910" % ruta)


def tabla_c(nombre, d):
    filas, fila = [], ""
    for x in d:
        if len(fila) > 114:
            filas.append(fila)
            fila = ""
        fila += "%d," % x
    filas.append(fila)
    return "static const uint8_t %s[%d] = {\n%s\n};" % (nombre, len(d), "\n".join(filas))


def main():
    u, arrays, total, glifos = caracteres(), [], 0, 0
    for i, cara in enumerate(CARAS):
        ruta = os.path.join(sys.argv[1], cara + ".otf")
        comprobar(ruta, cara)
        d, glifos = reducir(ruta, u)
        total += len(d)
        arrays.append(tabla_c("kf_reserva_%d" % i, d))
    for i, cara in enumerate(SIMBOLOS):
        comprobar(os.path.join(sys.argv[1], cara + ".otf"), cara)
        d = simbolos(sys.argv[1], cara)
        print("%s: %d bytes" % (cara, len(d)))
        arrays.append(tabla_c("kf_simbolos_%d" % i, d))
    tabla = "\n".join("    {kf_reserva_%d, sizeof(kf_reserva_%d)}," % (i, i) for i in range(len(CARAS)))
    salida = """/* SPDX-License-Identifier: AGPL-3.0-only */
/* Caras de reserva para las fuentes estándar sin incrustar, incluidas en kripta_fuentes.c: palo seco, con serifa y
 * monoespaciada, cada una normal, negrita, cursiva y negrita cursiva; y Symbol y ZapfDingbats. GENERADO por el guion
 * generar_fuentes_reserva de tools: no editar a mano. Cada una de las doce primeras es un OpenType con contornos CFF
 * y %d glifos (%d bytes entre todas); las dos últimas, un CFF con su codificación.
 *
 * Versión modificada (un subconjunto, sin indicaciones de ajuste) de las URW base35 20200910, de 2026-12-21:
 *   (URW)++,Copyright 2014 by (URW)++ Design & Development
 *   GNU Affero General Public License, versión 3, con la excepción para incluirlas en documentos (ver NOTICE). */
%s
static const struct {
    const uint8_t *datos;
    size_t n;
} kf_reserva[KF_N_CARAS] = {
%s
}, kf_simbolos[2] = {{kf_simbolos_0, sizeof(kf_simbolos_0)}, {kf_simbolos_1, sizeof(kf_simbolos_1)}};
""" % (glifos, total, "\n".join(arrays), tabla)
    open(os.path.join(raiz, "src", "fuentes", "kripta_fnt_reserva.inc"), "w", encoding="utf-8", newline="\n").write(salida)
    print("%d glifos por cara, %d bytes en total" % (glifos, total))


main()
