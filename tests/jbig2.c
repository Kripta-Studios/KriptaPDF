/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de JBIG2Decode (Kripta Studios; ITU-T T.88 e ISO 32000-1, 7.4.7). El mismo dibujo de 40 x 32, hecho de cuatro
 * símbolos de 8 x 8, codificado de todas las maneras: cada página lo pinta a un píxel por muestra y tiene que salir
 * exacto. Además, con los símbolos en /JBIG2Globals, como /ImageMask, cortado (salen las filas que llegaron) y con
 * unos /JBIG2Globals que se citan a sí mismos. Cada página, igual con 1 y con 8 hilos. Los flujos se escribieron para
 * esta prueba con un codificador propio. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 40, ALTO = 32 };

static const char *const simbolos[4][8] = {
    {"00000000", "00000000", "00000000", "00000000", "00000000", "00000000", "00000000", "00000000"},
    {"11111111", "10000001", "10111101", "10100101", "10100101", "10111101", "10000001", "11111111"},
    {"00011000", "00111100", "01111110", "11111111", "00011000", "00011000", "00011000", "00011000"},
    {"10000000", "11000000", "11100000", "11110000", "11111000", "11111100", "11111110", "11111111"}};
static const int rejilla[4][5] = {{1, 2, 0, 3, 1}, {0, 3, 2, 2, 0}, {3, 1, 0, 1, 2}, {2, 2, 3, 0, 1}};

static bool negro(int x, int y) { return simbolos[rejilla[y / 8][x / 8]][y % 8][x % 8] == '1'; }

typedef struct caso {
    const char *nombre, *hex;
} caso;

static const caso casos[] = {
    {"gen0", /* genérica, plantilla 0 */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000730000002800000020000000000"
     "0000000000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22a70fd4c6833044375c6e35bcf7146d4e837"
     "4342404cd5558809d4e5f706da06baf82904eaf7f3fef3db1f7fff7fff7fff70c86757fa143790a2fdbfc3e8e440d0e152"},
    {"gen0_tpgd", /* con predicción típica */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000740000002800000020000000000"
     "0000000000803fffdff02fefefe02a4b5d558712a165290996e7f387ba6fd049a9d64fc62297ea6ba1c8221eae571b0e7d8a36bf42b"
     "a1a29db58f304e30d0f77ce968f6a0e6b210e947a01d59d8b3ff7fff7fff7fe56ad256ab332ba4a2a7cd3d44e1facc97d18f"},
    {"gen0_at", /* con los píxeles adaptativos en otro sitio */
     "000000013000010000001300000028000000200000000000000000000000000000022600010000007e0000002800000020000000000"
     "00000000000f800fdff00f8fefeff442ef1d74c4aa35166b55c6cf15ea8fc148d1c0dc6d2606e352339a83d8ceafbca8fb904555dcf"
     "bf4073956b8258c39935e19b2e42c4f16de5029f275e67fe53d18f68e8a508f032688727789324e2581ddc3e20c8eb908218a6032bb"
     "37ab7c5fc4c6b"},
    {"gen1", /* plantilla 1 */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000640000002800000020000000000"
     "0000000000a03ff06224de6e18d4e3bef3ffcc392fcdf39b5377e48c470069934b6753b96ba33c3c93240fda7c498f0bebd47d2b517"
     "f7fee8570c7dc1af70250ea2adef4ddd2bda6771efd909b47e33ece94306cc450fd7"},
    {"gen2", /* plantilla 2 */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000600000002800000020000000000"
     "0000000000405fef93593a90bb36a509f511f17b3dedc673114fb7a32d53ecf5c068a9ff4d83bb4d70eb059fb062c6f23941c161f7c"
     "b395e19e068f730326a097dc480a17c0d05c5a33b430a90704b773c0c7e7"},
    {"gen3", /* plantilla 3 */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000660000002800000020000000000"
     "0000000000e02ff02a4b5d558712a11909e84bb6cf8d79714998f2af883e550d06d8947a28a695949d99883b34476616aa97236e113"
     "f60846c0d05b0509a81acf3f5ffa1fc100b7ea32b3cd1a9c79213845e8a3b5dd22a9201c"},
    {"mmr", /* MMR */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000890000002800000020000000000"
     "0000000000126a298ca11f165753b95dc8ef4ef23bf820b177c105ff9500afff8fef8fc7ef1e3e2333427b06745a69ed34f685ec19f"
     "816ff7fbf93558820663dcaecaea7bc8efc8ef4f7c105f820b177fffca805be3f8ff78f8fe238f833f02308ea2a69dcaea69de477a1"
     "17c105c19f8f0fffef8ffbc7fb8c0040040"},
    {"texto", /* símbolos y texto */
     "000000013000010000001300000028000000200000000000000000000000000000020000010000002d000003fffdff02fefefe00000"
     "004000000044a7f4065ce8cc89ce6f176a4fa5a6591d295a035733dded39440b0000000030620020100000026000000280000002000"
     "000000000000000000100000000fa95a2a8559988622404a02b47ae2d7"},
    {"texto_esq", /* por la esquina de abajo a la derecha y en tiras de 4 */
     "0000000130000100000013000000280000002000000000000000000000000000000200000100000023080002ff00000004000000044"
     "a7f4067e8216659f4a98c029554b4bcde597418dd0f0300000003062002010000002700000028000000200000000000000000000028"
     "0000000fa6207618ac1d8469ba869069c234898f"},
    {"texto_tr", /* transpuesto */
     "0000000130000100000013000000280000002000000000000000000000000000000200000100000026040003ff00000004000000044"
     "a7f406687fb113a56125a93e9619c2fa05a03543a64edfaacbf00000003062002010000002700000028000000200000000000000000"
     "0000700000000f9f30077d1e28f8634ed49a2bfaad5e75"},
    {"texto_ref", /* instancias refinadas */
     "000000013000010000001300000028000000200000000000000000000000000000020000010000002e000003fffdff02fefefe00000"
     "004000000044a7f4065ce8cc89ce6f176a3ec07cef8ce54dfaacf469917ac68161f00000003062002010000003b0000002800000020"
     "00000000000000000080120000000fa95c723594ef7e47b16e0c3520f3820c4b1bff7f136d78df3cecc190144ca19070342f4f"},
    {"dic_ref", /* diccionario por refinamiento de otro */
     "000000013000010000001300000028000000200000000000000000000000000000020000010000002e000003fffdff02fefefe00000"
     "004000000044a7f4065ce8cc89ce6f176a3ec07cef8ce54dfaacf469917ac68161f00000003002002010000002d000203fffdff02fe"
     "fefeffffffff00000004000000044a7f07bece1f321c3185670f7f09304a65378997a13d4f000000040620030100000026000000280"
     "000002000000000000000000000100000000fa95a2a8559988622404a02b47ae2d7"},
    {"huff", /* Huffman, mapa colectivo sin comprimir */
     "000000013000010000001300000028000000200000000000000000000000000000020000010000003000010000000400000004e9d47"
     "e0000ff188000813cc000bd7ee000a5fff000a518f800bd18fc008118fe00ff18ff010000000003062002010000003d000000280000"
     "0020000000000000000000001100000000000f0010000000000000000000000000000000000009a2e579046633cde32c54cf2008c78"
     "aa0"},
    {"huff_mmr", /* Huffman, mapa colectivo MMR */
     "000000013000010000001300000028000000200000000000000000000000000000020000010000002c00010000000400000004e9d47"
     "f05803314c66165753be477a77e082c45ff950787e3fbe3f78fb0010010010000000003062002010000003d00000028000000200000"
     "00000000000000001100000000000f0010000000000000000000000000000000000009a2e579046633cde32c54cf2008c78aa0"},
    {"semi", /* semitonos */
     "000000013000010000001300000028000000200000000000000000000000000000021000010000001f0008080000000372de1e83b7c"
     "4eacc14384cabe3a85f2559f3fa5666e0870100000003162002010000002b0000002800000020000000000000000000000000000500"
     "0000040000000000000000080000001dce4a6a46"},
    {"semi2", /* semitonos, plantillas 3 y 2 */
     "000000013000010000001300000028000000200000000000000000000000000000021000010000001e0608080000000372de1e98073"
     "4e5db81cf31df1d54a0d203fa99741278ab00000003162002010000002c000000280000002000000000000000000004000000050000"
     "00040000000000000000080000001fb6555f99bf"},
    {"semi_mmr", /* semitonos MMR */
     "0000000130000100000013000000280000002000000000000000000000000000000210000100000022010808000000033314c661657"
     "53be477a77e082c45ff950787e3fbe3f78fb001001000000003162002010000003a0000002800000020000000000000000000010000"
     "00050000000400000000000000000800000023a0963a04b0d800800826ba86a8209ab8008008"},
    {"ref_pag", /* refina la página */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000760000002800000020000000000"
     "0000000000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22fd10d4c68330440244f7181ca2628da9d06"
     "e86848099aaab1013c08c5e0db40d75f05209d5efe7fde7b63efe77f77b88e4556f9d0b01cb789656f2145137d1f24d7be4f3d27000"
     "000032a00010000003c000000280000002000000000000000000400ffffffffff154cda65a6294175627b264cdb2814214f74bb8f85"
     "2ddfa4cbac76ee62ac9cdd76535a9d6a"},
    {"ref_reg", /* refina una región intermedia, plantilla 1 */
     "00000001300001000000130000002800000020000000000000000000000000000002240001000000760000002800000020000000000"
     "0000000000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22fd10d4c68330440244f7181ca2628da9d06"
     "e86848099aaab1013c08c5e0db40d75f05209d5efe7fde7b63efe77f77b88e4556f9d0b01cb789656f2145137d1f24d7be4f3d27000"
     "000032a20020100000033000000280000002000000000000000000403fe1a2be6470ed69bca35110db0e17761c9d694b50243329a67"
     "b968b6cceb3b3367"},
    {"ref_tp", /* refina con predicción típica */
     "00000001300001000000130000002800000020000000000000000000000000000002240001000000760000002800000020000000000"
     "0000000000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22fd10d4c68330440244f7181ca2628da9d06"
     "e86848099aaab1013c08c5e0db40d75f05209d5efe7fde7b63efe77f77b88e4556f9d0b01cb789656f2145137d1f24d7be4f3d27000"
     "000032a2002010000003c000000280000002000000000000000000402fffffffffc9e8723eaa51bef9a709f04fc85d71f50ca5e7b44"
     "e6eafe3e22a4b1f8669607a120ff7ec441"},
    {"xor", /* dos regiones, la segunda en XOR */
     "00000001300001000000130000002800000020000000000000000000000000000002260001000000760000002800000020000000000"
     "0000000000003fffdff02fefefefe954ceaac20d4ab293c980e7f2c136afd21cd2564f22fd10d4c68330440244f7181ca2628da9d06"
     "e86848099aaab1013c08c5e0db40d75f05209d5efe7fde7b63efe77f77b88e4556f9d0b01cb789656f2145137d1f24d7be4f3d27000"
     "000032600010000001c00000028000000200000000000000000020203ffa7ab3b25977d379f"},
    {"largo_desc_at", /* de largo desconocido y más filas anunciadas; un adaptativo vale como la marca de fin */
     "00000000300001000000130000002800000020000000000000000000000000000001260001ffffffff00000028000000400000000000"
     "0000000000ffacfdff02fefefefe954ceaac20d4a8c83a3a5c4139ac1a18f5a484832b2c26781a8d8c118e357fb3c1e9a927f237e539"
     "aafeee565db6f1631fe641120da0b2fdf60ffd4cf3ff7eacebff7fff7f48f042822d04720c840666703ab6f57fffac00000020000000"
     "0231000100000000"},
    {"patron_ancho", /* semitonos con patrones de 160 de ancho: el adaptativo del diccionario no cabe en un byte */
     "000000003000010000001300000028000000200000000000000000000000000000011000010000020600a02000000001453cb69717a5"
     "7cef88912789ab1b8b8dcc251a32bb6e667f873e3b89bbb74ee2ded0114494c262ce1cefeed4985f3287b2b4de5259b5fcd330e2bb3d"
     "7be9e2ce760fd32fff7be3a8b7baf9c21ba4e0ff7fff7f08baa46364fddb2ca7f1b9d98623e4401a163aa42eb024fb7df845e4b095b4"
     "47f5a2c6bcd3627fa11c71f13de837fc7e8d31164752391fbeec5c290d06feb72418c22ee9b9127035abc59c6f4551418bb2ced6beb8"
     "5dbd01d95e15fa1eb9c815034fc5c80d8954466761ba9d12672440516e955ccf2ee8f15bd7d5b6d944805e72b225560b47a044beef98"
     "209ef0dfb8e7b75b8f270f2c7278f995f958b627ac61a8ea8f0fd86573fb6304c03e4e93244b56e8b4bb53ae424ffded13f92a9e5323"
     "a0bc2706b0990ecdce2597114783d568fd4f6506d8c6a7c3985843c043c47f8550896fcac3a447863125a9e9d194ff434918b865af5c"
     "d137516c293a450dbec213c1946ba0fc2fb4cc1e2dca6923b978be7303b33c315e6cff7fe77271c39f7e3647ff7ecce8a414547ebfac"
     "b9e8d43dec652332d695fb55698943d7a6b999c56682deff7fff77d34339ae36e04a1ab8963837728428dcb027bb77792a1fdfe2effc"
     "c8fad7ddd2b78bddf793a734a2f4a0fc4dac69af050b61ff7ecdab753ff2504fd01f16ec76b2e700c61f9ef497d0c06db3c1d92534ff"
     "76bd57690399478b0889f3ad6dd68fc5e7ffac00000002162001010000002a000000a000000020000000000000000000000000000100"
     "000001000000000000000000000000ff7fffac"},
};
enum { N = sizeof(casos) / sizeof(casos[0]), GLOBALES = N, MASCARA, CORTADO, BUCLE,
       SECUENCIAL, SIN_CUENTA, DIRECTO, NPAG };

/* ISO 32000-1, 7.4.7 exige la organización incrustada. Por compatibilidad se recuperan también ficheros
 * autónomos (T.88, anexo D). Envolvemos los dos segmentos de gen0 sin cambiar sus datos. */
static texto fichero(const uint8_t *b, size_t n, int variante) {
    const uint8_t flags = variante == DIRECTO ? 0 : variante == SIN_CUENTA ? 3 : 1;
    const uint8_t cab[] = {0x97, 'J', 'B', '2', 13, 10, 26, 10, flags, 0, 0, 0, 1};
    const uint8_t fin[] = {0, 0, 0, 3, 49, 0, 1, 0, 0, 0, 0,  /* fin de página */
                           0, 0, 0, 4, 51, 0, 0, 0, 0, 0, 0}; /* fin de fichero */
    texto t = {0};
    anadir(&t, cab, variante == SIN_CUENTA ? 9 : sizeof(cab));
    if (variante == DIRECTO) { /* primero todas las cabeceras, luego los datos en el mismo orden */
        enum { CAB = 11, INFO = 19, REGION = CAB + INFO };
        if (n < REGION + CAB) exit(2);
        anadir(&t, b, CAB);
        anadir(&t, b + REGION, CAB);
        anadir(&t, fin, sizeof(fin));
        anadir(&t, b + CAB, INFO);
        anadir(&t, b + REGION + CAB, n - REGION - CAB);
    } else {
        anadir(&t, b, n);
        anadir(&t, fin, sizeof(fin));
    }
    return t;
}

/* El diccionario de «texto» en la página 0, y lo demás. */
static const char hex_globales[] =
     "000000020000000000002d000003fffdff02fefefe00000004000000044a7f4065ce8cc89ce6f176a4fa5a6591d295a035733dded39"
     "440b0";
static const char hex_local[] =
     "00000001300001000000130000002800000020000000000000000000000000000003062002010000002600000028000000200000000"
     "0000000000000100000000fa95a2a8559988622404a02b47ae2d7";

/* Objetos: 1 catálogo, 2 páginas, y por página i: 3 + 4i la página, 4 + 4i el contenido, 5 + 4i la imagen y 6 + 4i sus
 * /JBIG2Globals. */
static pdf pdf_de_prueba(void) {
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 4);
    for (int i = 0; i < NPAG; i++) {
        uint8_t b[1024], g[512];
        size_t n = de_hex(i < N ? casos[i].hex : i == GLOBALES ? hex_local : casos[0].hex, b, sizeof(b));
        const size_t ng = de_hex(hex_globales, g, sizeof(g));
        if (i == CORTADO) n = n * 3 / 4;
        char parms[96] = "";
        if (i == GLOBALES || i == BUCLE) snprintf(parms, sizeof(parms), "/DecodeParms << /JBIG2Globals %d 0 R >>", 6 + 4 * i);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 40 40] /Resources << /XObject << /I %d 0 R >> >>"
                       " /Contents %d 0 R >>", 5 + 4 * i, 4 + 4 * i);
        pdf_contenido(&p, "q 40 0 0 32 0 0 cm /I Do Q");
        texto f = {0};
        if (i >= SECUENCIAL) f = fichero(b, n, i);
        pdf_flujo(&p, f.b ? (const uint8_t *)f.b : b, f.b ? f.n : n,
                  "/Type /XObject /Subtype /Image /Width 40 /Height 32 /BitsPerComponent 1 %s"
                  " /Filter /JBIG2Decode %s", i == MASCARA ? "/ImageMask true" : "/ColorSpace /DeviceGray", parms);
        free(f.b);
        if (i == BUCLE) pdf_flujo(&p, g, ng, "/Filter /JBIG2Decode %s", parms);
        else pdf_flujo(&p, g, ng, "%s", "");
    }
    pdf_acabar(&p);
    return p;
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4], incrustada[sizeof(a)];
    for (int p = 0; p < NPAG; p++) {
        dibujar_igual(d, p, LADO, a);
        if (p == 0) memcpy(incrustada, a, sizeof(a));
        if (p >= SECUENCIAL)
            COMPROBAR(memcmp(incrustada, a, sizeof(a)) == 0, "fichero de la página %d difiere de gen0", p + 1);
        int mal = 0, filas = 0; /* filas: las buenas desde arriba */
        for (int y = 0; y < ALTO; y++) {
            const int antes = mal;
            for (int x = 0; x < LADO; x++) {
                const uint8_t *c = a + ((size_t)(y + LADO - ALTO) * LADO + (size_t)x) * 4u;
                const int e = negro(x, y) ? 0 : 255;
                mal += abs(c[0] - e) > 1 || abs(c[1] - e) > 1 || abs(c[2] - e) > 1;
            }
            if (mal == antes && filas == y) filas++;
        }
        if (p == CORTADO) COMPROBAR(filas >= ALTO / 4 && filas < ALTO, "cortado: %d filas buenas", filas);
        else COMPROBAR(mal == 0, "%s (página %d): %d píxeles distintos", p < N ? casos[p].nombre : "variante", p + 1, mal);
    }
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("jbig2");
}
