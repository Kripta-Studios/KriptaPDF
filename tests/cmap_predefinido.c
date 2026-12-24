/* SPDX-License-Identifier: AGPL-3.0-only */
/* CMap predefinidos (Kripta Studios; ISO 32000-1, 9.7.5.2, tabla 118). Cada cadena, contra los CID que le dan los CMap de
 * Adobe, escritos con Identity-H o Identity-V. La fuente es una CIDFontType2 en la que todos los CID van al mismo glifo,
 * dos cajas, y el ancho de cada uno (/W) dice cuál es.
 *  1. Un código de cada longitud de cada familia: Shift-JIS, EUC, ISO 2022, GBK, GB 18030, Big5, UHC, UCS-2 y UTF-16.
 *  2. Los que parten de otro: los verticales, y en dos pasos.
 *  3. Lo que no tiene pareja, por los notdef.
 *  4. Como padre de uno incrustado (/UseCMap).
 *  5. Un nombre que no es de la tabla: dos bytes por código, como Identity-H.
 *  6. Sin incrustar y sin /ToUnicode, los CID de Adobe-Japan1 dan el carácter: igual que con /ToUnicode. */
#include "pares.h"

#define FUENTE(cmap) "/Type /Font /Subtype /Type0 /BaseFont /A /DescendantFonts [3 0 R] /Encoding " cmap
#define TEXTO(f, cadena) "BT /" f " 20 Tf 5 60 Td <" cadena "> Tj ET"
#define COLECCION "/CIDSystemInfo << /Registry (Adobe) /Ordering (Japan1) /Supplement 7 >>"

typedef struct caso {
    const char *cmap, *codigos;
    int cid[6], n;
} caso;
static const caso casos[] = {
    {"/90ms-RKSJ-H", "4182A0889F058141", {264, 843, 1125, 231, 634}, 5},
    {"/90ms-RKSJ-V", "418141", {264, 7887}, 2},
    {"/UniJIS-UTF16-H", "30420041D840DC0B3001", {843, 34, 13839, 634}, 4},
    {"/UniJIS-UCS2-HW-H", "00413042", {264, 843}, 2},
    {"/UniJIS-UCS2-HW-V", "00413001", {264, 7887}, 2},
    {"/H", "3021", {1125}, 1},
    {"/V", "2122", {7887}, 1},
    {"/EUC-H", "B0A1", {1125}, 1},
    {"/GBK-EUC-H", "B0A141", {940, 846}, 2},
    {"/GBK2K-H", "8139EF30B0A1", {22530, 940}, 2},
    {"/UniGB-UCS2-H", "554A", {940}, 1},
    {"/ETen-B5-H", "A44041", {595, 13681}, 2},
    {"/ETenms-B5-V", "A14041A14B", {99, 34, 13646}, 3},
    {"/UniCNS-UTF16-H", "4E00", {595}, 1},
    {"/KSCms-UHC-H", "B0A141", {1086, 34}, 2},
    {"/UniKS-UTF16-H", "AC00", {1086}, 1},
    {"<< /Type /CMap /CMapName /C /UseCMap /90ms-RKSJ-H", "4182A0889F", {264, 34, 1125}, 3}, /* en su flujo, 82A0 es el 34 */
    {"/NoEsDeLaTabla-H", "00220041", {34, 65}, 2},
};
enum { N = sizeof(casos) / sizeof(casos[0]), CIDS = 23000, OBJETOS = 6 + 2 * N + 3 };

int main(void) {
    static const char cff_hex[] =
        "01000401" "000101010241" "00010101071d0000002511" "0000" "0000" "000000000000000000000000"
        "00030101020320" "0e" "0e" "bd8b8b15" "f75c06" "fa7c07" "fb5c06" "bdf7c0fe7c15" "f75c06" "fa7c07" "fb5c06" "0e>";
    texto mapa = {0}, w = {0}, recursos = {0};
    for (int i = 0; i < CIDS; i++) poner(&mapa, i ? "0002" : "0000");
    poner(&mapa, ">");
    poner(&w, "/Type /Font /Subtype /CIDFontType2 /BaseFont /A /FontDescriptor 4 0 R /CIDToGIDMap 6 0 R " COLECCION " /W [");
    static par_objeto objetos[OBJETOS];
    static par pares[N + 1];
    static texto dic[N], a[N], b[N];
    objetos[1] = (par_objeto){"/Type /FontDescriptor /FontName /A /Flags 4 /FontBBox [0 0 500 1000] /ItalicAngle 0 /Ascent 1000"
                              " /Descent 0 /CapHeight 1000 /StemV 200 /FontFile3 5 0 R", NULL};
    objetos[2] = (par_objeto){"/Subtype /CIDFontType0C /Filter /ASCIIHexDecode", cff_hex};
    objetos[3] = (par_objeto){"/Filter /ASCIIHexDecode", mapa.b};
    objetos[4] = (par_objeto){FUENTE("/Identity-H"), NULL};
    objetos[5] = (par_objeto){FUENTE("/Identity-V"), NULL};
    poner(&recursos, "/Font << /H 7 0 R /V 8 0 R ");
    int visto[6 * N], nv = 0, no = 6;
    for (int i = 0; i < N; i++) {
        const caso *c = &casos[i];
        const char *cmap = c->cmap;
        const bool vertical = cmap[strlen(cmap) - 1] == 'V', incrustado = cmap[0] == '<';
        poner(&recursos, "/F%d %d 0 R ", i, 3 + no);
        if (incrustado) {
            poner(&dic[i], FUENTE("%d 0 R"), 4 + no);
            objetos[no++] = (par_objeto){dic[i].b, NULL};
            objetos[no++] = (par_objeto){cmap + 3, "1 begincidchar <82A0> 34 endcidchar"};
        } else {
            poner(&dic[i], FUENTE("%s"), cmap);
            objetos[no++] = (par_objeto){dic[i].b, NULL};
        }
        poner(&a[i], "BT /%s 20 Tf %s Td <", vertical ? "V" : "H", vertical ? "50 95" : "5 60");
        for (int k = 0; k < c->n; k++) {
            poner(&a[i], "%04X", (unsigned)c->cid[k]);
            bool ya = false;
            for (int j = 0; j < nv; j++) ya = ya || visto[j] == c->cid[k];
            if (ya) continue;
            visto[nv++] = c->cid[k];
            poner(&w, " %d [%d]", c->cid[k], 300 + 37 * nv);
        }
        poner(&a[i], "> Tj ET");
        poner(&b[i], "BT /F%d 20 Tf %s Td <%s> Tj ET", i, vertical ? "50 95" : "5 60", c->codigos);
        pares[i] = (par){cmap, a[i].b, b[i].b, 300, 0};
    }
    poner(&w, "]");
    objetos[0] = (par_objeto){w.b, NULL};
    /* una fuente que no está: sus CID 34 y 35 son la A y la B */
#define SIN_INCRUSTAR "/Type /Font /Subtype /Type0 /BaseFont /NoEsta /Encoding /Identity-H /DescendantFonts [<< /Type /Font" \
    " /Subtype /CIDFontType0 /BaseFont /NoEsta /DW 700 " COLECCION " >>]"
    const int s = 3 + no;
    objetos[no++] = (par_objeto){SIN_INCRUSTAR, NULL};
    texto tu = {0};
    poner(&tu, SIN_INCRUSTAR " /ToUnicode %d 0 R", s + 2);
    objetos[no++] = (par_objeto){tu.b, NULL};
    objetos[no++] = (par_objeto){"", "1 begincodespacerange <0000> <FFFF> endcodespacerange 1 beginbfrange <0022> <0023> <0041> endbfrange"};
    poner(&recursos, "/S %d 0 R /T %d 0 R >>", s, s + 1);
    pares[N] = (par){"sin incrustar", TEXTO("T", "00220023"), TEXTO("S", "00220023"), 300, 0};
    pares_correr("cmap_predefinido", recursos.b, objetos, no, pares, N + 1);
    for (int i = 0; i < N; i++) {
        free(dic[i].b);
        free(a[i].b);
        free(b[i].b);
    }
    free(mapa.b);
    free(w.b);
    free(recursos.b);
    free(tu.b);
    return fallos != 0;
}
