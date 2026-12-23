/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de JPXDecode (Kripta Studios; ITU-T T.800 e ISO 32000-1, 7.4.9). Una imagen de 16 x 16 hecha con una fórmula,
 * codificada con cada opción del codestream (estilos de bloque, capas, progresiones, precintos, teselas, cabeceras
 * aparte, región de interés, 5/3 y 9/7) y con lo que añaden el JP2 y el PDF (paleta, /Indexed, opacidad, sYCC,
 * submuestreo, /Decode). Cada página la pinta a un píxel por muestra; las que no pierden tienen que salir exactas. Un
 * flujo cortado se dibuja con lo que llegó. Cada página, igual con 1 y con 8 hilos. Los flujos se escribieron para esta
 * prueba con un codificador propio. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 16 };
enum { NORMAL, SIN_CS, INDEXED, ALFA_, DECODE }; /* el diccionario */
enum { RGB, PALETA, ALFA, SYCC, INVERTIDO };     /* lo que se espera */

typedef struct caso {
    const char *nombre;
    int dic, espera, tol;
    const char *hex;
} caso;

static const caso casos[] = {
    {"base", NORMAL, RGB, 1, /* 5/3, un codestream suelto */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000001000202020001ff5c000a4040484850484850ff90000a0000000000ae0001ff93df8070116235b639f2b9a056e02cb83e"
     "a2df80701281646221c34d352eb68cba1b1fcfb44c1178aca32081119efcff05c58973a4c359a8f7c3ea0500221a105cbfa1f502800"
     "37fe6501fc7da151f68543ed07017302ea2255122de3e770f1411a2bcf68f3f888a16adb91800ce3fc0f9020036a18547a07c81003d"
     "a62edbc7da151f685c3ed04021471e7e1075613016bf09c66e77167b1af1c8f74b23a36437ffd9"},
    {"estilos", NORMAL, RGB, 1, /* bypass, reset, terminación, causal y símbolos de control, con tres capas */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000003000202022f01ff5c000a4040484850484850ff90000a0000000001ca0001ff93df41a24964908811677fbe4f7f4f7f9f"
     "13ff7f7f7fbf00f0bf00cf91922512881178aca32080ecbf417fbf7fe664bfbfc340bfc3a4490022137f7f57a1888003797fc7d0849"
     "24a251263e4424945130f948a24944a17302d7f7f1f4f7fbf4f4efac7bf0800c4bf000f140d7f7f1f4f7fff7f4fd9efbf4f16a99fff"
     "7f4f9f7f4f74277f4f000080a07c285128803da5ff7f7fff7f9f7fff7f9fc7949250f848925121471e7abf9f3f7f9f239f9f7fc79ff"
     "f7fc7f888440f0fbf0000bfa8c012847fe040ab40f449207f7f577fbe51249249247f4f7f7f4f7f7f4f00f04ff8492709f844a251b9"
     "bf00ecbf203a404f0000e04f0800a0c0e1940036a0bf7fff7fb828807fff7f9ffca24928944c7cea4a2512915f2092492490c87f9f3"
     "f7f0000307f0000007f09c66e773f9f4bff7f9fcdff7f9f57ff7f000018ff7f9f7fc70000c70000c700f011000fbffde24928921108"
     "844220af7f4f7f9f025f7f57bf2490bf5555bf0000bf1111bffc22110880bf25a1bfada6bffc424924907f5700f057000057b824800"
     "0004fbe112492614f00ca4f00214f4ffc22512880877fff7f877fff7f8700f089f808a456120000007f000000ff7f000000ff7f00c7"
     "ffd9"},
    {"bypass", NORMAL, RGB, 1, /* bypass y causal, bloques de 4 x 32 */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000001000100030901ff5c00074040484850ff90000a00000000016b0001ff93efe02912a448afb462a448801169b266415e67"
     "f6ff7f00000000ff7f00ff007f80ff7f0f0f0f0fff7f00000000ff7f221de50d2ae322566c887e3e0fff07ff40ff7f0f0f0f0fff7f0"
     "0000000ff7fefe031522448bf80c54891221287e816902e2d7d4605a81fff00000000ff7f33337777ff7f55555555ff7f00000000ff"
     "7f1287e816902e2d7d4605a81fff00000000ff7f33337777ff7f55555555ff7f00000000ff7fe7ed1c89122fda41122440112df5e73"
     "4e121cdff5e0c2e4e17333d000fff7f00020000ff7f00030000ff7f000172be39a9aa854e169ddc40162347e333f000ff7f10000000"
     "ff7f30000000ff7fd03f2040221cc4bfb03f203fc80c2920ad2920ade3f6882448931fb4292244bf6852448961fb418a142821471dd"
     "9ccedcabf0030ff7f0000ff7f0000ff7f09c82b033f0010ff7f0000ff7f0000ff7f18a00c4abf0080ff7f0000ff7f0000ff7f23c7c3"
     "00ff7f00ff7f00ff7fffd9"},
    {"pcrl", NORMAL, RGB, 1, /* teselas y origen desplazados, precintos, PCRL */
     "ff4fff51002f0000000000130000001500000003000000050000000b0000000900000002000000010003070101070101070101ff520"
     "00f01030001000202020001223333ff5c000a4040484850484850ff90000a00000000006a0001ff93cfb4100655fd5fc03a0804c0f9"
     "0100071fcfb40c08eff4a1f501800958c3a07c80800673cfb41008905ac7c7da06000c397f0080a07c80800695c7da06000b627fc0f"
     "90100071fa07c8080019f0080a07c80800227c7da06000b627fff90000a00010000005b0001ff93c3ea0200072fc0f9010006bf00a0"
     "7c808006bf0000cfb408049fc1f38200007f00cfb408089fa1f5010006bfa07c80800673cfb408044f0000c0f9010006bfa07c80400"
     "00080a07c8080019f00ff90000a00020000007f0001ff93cfb4100655fd5fc03a0804c0f9018009563fc3e70608d8bfa0f9c1800696"
     "0b00cfb41001e3b7dfc7da06000b627f008000c7da080010310a3fcfb4100655fd5fc03a0804c0f90100095dc7d406028a9ba0f9c18"
     "002209f00cfb41001e3b7dfc7da06000b627f008000c7da08000e09654fff90000a00030000006c0001ff93c3ea0200072fc0f90100"
     "094e00800000cfb408049fc1f38200007f00c3e70409bfa0f9c10006bf00cfb40805c90000c3ea0200072fc0f90100092300800000c"
     "fb408049fc1f38200007f00c7d404031fa0f9c100007f00cfb40805c90000ff90000a0004000000490001ff93cfb4100655fd5fc03a"
     "0804c0f90100071fcfb410028a9b7f00a07c8080085fcfb41001e3b7dfc7da060b627f0080a07c808008dfc7da06000c397fff90000"
     "a00050000003f0001ff93c3ea02072fc0f9010006bf00a07c8040090000cfb408049fc1f382007f00cfb408031f00a07c8080085fcf"
     "b40805c90000ffd9"},
    {"ppm", NORMAL, RGB, 1, /* RCT, cabeceras en PPM, dos partes por tesela, RPCL */
     "ff4fff51002f000000000010000000100000000000000000000000100000000800000000000000000003070101070101070101ff520"
     "00c00020002010202020001ff5c000a4048505058505058ff6000bd0000000027c7d60ae180cfc02880cf9800fc8280c0f84287c004"
     "0800fc02fce23e90c0c3e8091f30687de04000000024c3e300fc2400cf9838fc80c0cf8838fd00c0c0e8703c10fc60fe20500110c3c"
     "1c1f3020000000032f82f9024a0c1f38283e802f03880c0c881f19380f847fca07a0fc020c3ea0541f088f050fb443e6000a03e3000"
     "c07c80e4000000002dfd00ba18c1f501c1f28500bc00a020800980c0f9c4fc6380c3e30d01f10400fc803000c07c21407440f03f000"
     "0ff90000a00000000004b0002ff9308b5f711a3760037118bef3891093409757715cd0d0fa6cf9957de8f0e4fc870c2b31f0fafd649"
     "3116d2b10fd717a3c23f0e51d72a0f88e9f795030fd7ff90000a00010000003b0002ff930f8c90b95f7ca2df18d395f8c5a3684e80e"
     "f0c0d49c1dd512093540f0d01b20b41ad0b1f74880c170d08450c19ff90000a00000000006b0102ff930e0ff9f8b74f17a8c77c7f15"
     "870c6a19be449f21471dd99c29451d09c66e67c38b74027b7309b04f1ff4277dda1a23a118d7d532b1cf9f0fb40bd321471dd99d23a"
     "11b3f2e0e09c66e6f772c03332f83e10d99ed91af369cbd00d48a3fff90000a0001000000490102ff93182ebe449f15876a0c19be44"
     "9f1412e95b5f4f221a1af896eebe977f034e55e26e6db29750fd70b3559f221a1ceb464000d48a3f369c00d48a3fbdffd9"},
    {"poc", NORMAL, RGB, 1, /* cabeceras en PPT, SOP y EPH, dos progresiones */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c06000002000202020001ff5c000a4040484850484850ff5f00100000000102030400000002030301ff90000a0000000001580001"
     "ff61006700df6848ff92c3e20200ff92d000ff92a188ff92cf9060ff92c7da151f40687c8100ff92f0a0ff92fde1c0ff92fc61c0ff9"
     "2fc4100ff92be8020ff92bc27c60cff92c0e000ff92a07c2200ff92c7d8071f5040ff92fc2200ff92b800ff92cfc1c3ed04ff92ff93"
     "ff9100040000116235b639f2b9a056ff910004000122ff9100040002ff9100040003037fe650ff91000400041178aca32081119efcf"
     "f05c5ff910004000517302ea2255122de3e770f1411a2bcf616adb918ff9100040006e02cb83ea2ff91000400071281646221c34d35"
     "2eb68cba1b1fff91000400088973a4c359a8f7ff91000400091a105cbfff910004000a1fff910004000b8f3f888a00ce3fff9100040"
     "00cff910004000d3da62edbff910004000e21471e09c66e77167b1af1ff910004000f36a18547ff9100040010ff91000400117e1075"
     "613016bfc8f74b23a36437ffd9"},
    {"roi", NORMAL, RGB, 1, /* región de interés */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000001000202020001ff5c000a4040484850484850ff5e000500000aff5e000501000aff5e000502000aff90000a0000000001"
     "0b0001ff93cffc605c1734a1d3ff0bd80e5407310e37baa37e5e2acde1300df3dff8f0c8175a5e003ec864706c0cde686c0f2a7265d"
     "b21ad989032953fcffc607409eaccb7c9a9f0324efd9e24f6162991897ac8cfbb10d9987fe8e3747fc3ff0904002477f0901e8163bf"
     "a1ff4482001f0b3460b684d3efc7fe302503ff030743ff0c048019dec32512ae33cf66cc92bd4482ce79eeef175b6408ec3c5c5d806"
     "72347115f16ae0403801d466dafc0ff60c1c05e4e333b953140f310015b40edbfa07fe0c16042f218d5e42cd3866a568fc7fe30211f"
     "f8c0843ff18050203fa1632c9a078378b3eccc0e58e05f09c40b72bfc272d07fc4b8de4cb51c3f23a3643f8fffd9"},
    {"i97", NORMAL, RGB, 3, /* 9/7 con ICT */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000001010202020000ff5c0011425800617969c65a1362a56af25b3fff90000a0000000002110001ff93cfd85c10e22f273e4e"
     "ba50469aeafb6ede94500fff1e5fd44237cfd8602220e5c90f72f10a68d48626a4774c529fa1a4a8b46c921fcfd85800fd7d4fa048c"
     "9b7267370f5d332c6ad1ef57ca62977c0fb44a07e02701f385017308814b3bd641a7914f36720fdee6aff7f02d837359d6ad5057636"
     "9e9c7e99560181277f16b1287b97c3f31387ec2d07da1017302fb7a0c8c640579548197f0a8ff6c7b30716a2f34ea551d54eb53dab0"
     "032d72aef5fd15499bfef16b106385026446fc0fb44207e02300f902022177fbc69df15443f7349bf43b79a2f00cf34490fdd02e7e9"
     "d5d94487a6f1899f16045835c0fb48e07e05301f38502421642c73eb06ec00aaa4a3ae34e15158cd044a767e1c3578de8e6145f3c11"
     "bec339f239faae3872b809124f9a82e4c6defe74b5909548710939f18af7e3fab81235f6e2746cf02add6436a23a387ca17c3f32887"
     "ec5f07da1221471cdb1fb8a07987d13d7623f2bbf01e13291b9776f0926a6ad78088ab8c52a54e15129787447f09b3750f4aeee9771"
     "cc2891533a5d180257bbacc44d9b830a8d0f4dfa6adf0c9325334c7781aa91ffc5cbbbaf4fdc723a387ca08cae94ac7c07d44101f69"
     "2c03e40a21f31cbaf70f84ec2b5f882a5d271a93feb023fcde6cd577c514377e0eca4143071666771659fa507df3ceb815565a38e96"
     "298a7f1e0c9fa5465a09cced611481681c5151f22f7596d7fffd9"},
    {"deriv", NORMAL, RGB, 3, /* 9/7 con cuantización derivada, 12 bits */
     "ff4fff51002f0000000000100000001000000000000000000000001000000010000000000000000000030b01010b01010b0101ff520"
     "00c00000001000202020000ff5c0005419309ff90000a0000000001f20001ff93cffc6088116234f920fa400232daecd0a6060ea27b"
     "4e4500db2364adee8085a270e32472ff7fcffc607c128163ac0d46438fda696ebbdc77cc2d74fc45088429828143b39651751f9fcff"
     "c60a017307db83ca0ee680b323c833443c3ccd665d3b26ad82a54b3c7d4a32f6fe53768b80cc9966c2cbfc1ff4186802219c2e0cdeb"
     "34a70c6538435aa92afac3dd4e5d50828c561d6fa0ff60c320037fab180bad2581502c7b1f3366041f5cff3e24b27b306f1fc7fe244"
     "31ff891043ff0c190195cae4a9ac3b27766fad3cc486af0a75c0c8a9f05145fee8d1b6a20a69f9cb4e916a82e40d775b8f938a71a8f"
     "930d2851c07e640c91acbdefdd7df48ae7b4210a16b1287b966f3bd4d887fd6da28b6f9879cfc7b977a2c6823fc0ff021036a19963a"
     "760ca8b9315770b644be63e3f4c457ee4d05eb01d0249bfdd7799b05fa07f82003da63452796676605967e9f80b477f90c4243f5723"
     "3eb192e79a09f224fb34c3c7fe18611ff861943ff0615021753b6c36fa290eaa77073e5a2ddf0baff787f25bab3f636025ef95a3048"
     "b7cca81f1e281cd227b07b00f6f8e1b333f09b3750f4aeee9771cc2891533a5d31e63e74a08248b2c2b635d8b6fe12eabd1f5de33b7"
     "64db466316790676156517df117f23a387c9718b0bf7e0e597b462c2d5d5582c498607ffd9"},
    {"paleta", SIN_CS, PALETA, 1, /* JP2 con paleta, sin /ColorSpace */
     "0000000c6a5020200d0a870a00000014667479706a703220000000006a7032200000007f6a703268000000166968647200000010000"
     "000100001070700000000000f636f6c72010000000000100000003e70636c720010030707071e1e285a1ec8961ec8d21ec81e5ac85a"
     "5a28965ac8d25ac81e96c85a96c8969628d296c81ed2c85ad2c896d2c8d2d22800000014636d6170000001000000010100000102000"
     "000956a703263ff4fff510029000000000010000000100000000000000000000000100000001000000000000000000001070101ff52"
     "000c00000001000102020001ff5c00074040484850ff90000a0000000000470001ff93df816810db1d372065f6812dda414613fe74e"
     "01308e8445aa739f777c845634711cd87e6c3f361f9b02d75709d6fada7a01d180c2265b98d7fffd9"},
    {"indices", INDEXED, PALETA, 1, /* /Indexed del PDF sobre los índices tal cual */
     "ff4fff510029000000000010000000100000000000000000000000100000001000000000000000000001030101ff52000c000000010"
     "00102020001ff5c00074020282830ff90000a0000000000330001ff93df219010db1d2e74843805e15a77e02081b78a23b4ef0de4d9"
     "103b1fa1d1800c2265b98d7fffd9"},
    {"alfa", ALFA_, ALFA, 1, /* cdef: opacidad primero y color al revés, /SMaskInData 1 */
     "0000000c6a5020200d0a870a00000014667479706a703220000000006a7032200000004f6a703268000000166968647200000010000"
     "000100004070700000000000f636f6c7201000000000010000000226364656600040000000100000001000000030002000000020003"
     "000000010000012f6a703263ff4fff51003200000000001000000010000000000000000000000010000000100000000000000000000"
     "4070101070101070101070101ff52000c00000001000202020001ff5c000a4040484850484850ff90000a0000000000d50001ff93df"
     "809017d58084e199073ce83cc88c047af92fada7cfb44c1178aca32081119efcff05c58973a4c359a8f7df80701281646221c34d352"
     "eb68cba1b1fdf8070116235b639f2b9a056e02cb83ea2cfc01c17d8aa8828443fc7da151f68543ed07017302ea2255122de3e770f14"
     "11a2bcf68f3f888a16adb91800ce3fa1f50280037fe6501fc3ea0500221a105cbfcfc014221a0f283fc7da151f685c3ed04021471e7"
     "e1075613016bf09c66e77167b1af1c8f74b23a36437a07c81003da62edbc0f9020036a18547ffd9"},
    {"sycc", SIN_CS, SYCC, 2, /* sYCC con el color a la mitad */
     "0000000c6a5020200d0a870a00000014667479706a703220000000006a7032200000002d6a703268000000166968647200000010000"
     "000100003070700000000000f636f6c7201000000000012000000876a703263ff4fff51002f00000000001000000010000000000000"
     "0000000000100000001000000000000000000003070101070202070202ff52000c00000001000102020001ff5c00074040484850ff9"
     "0000a0000000000330001ff93c1f205115054a36fc7d4141150495c08423ee5343fc7d414140052667720c0b47d88800000ffd9"},
    {"decode", DECODE, INVERTIDO, 1, /* /Decode invertido */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000001000202020001ff5c000a4040484850484850ff90000a0000000000ae0001ff93df8070116235b639f2b9a056e02cb83e"
     "a2df80701281646221c34d352eb68cba1b1fcfb44c1178aca32081119efcff05c58973a4c359a8f7c3ea0500221a105cbfa1f502800"
     "37fe6501fc7da151f68543ed07017302ea2255122de3e770f1411a2bcf68f3f888a16adb91800ce3fc0f9020036a18547a07c81003d"
     "a62edbc7da151f685c3ed04021471e7e1075613016bf09c66e77167b1af1c8f74b23a36437ffd9"},
    {"cortado", NORMAL, RGB, 255, /* cortado a tres cuartos: sale algo parecido */
     "ff4fff51002f000000000010000000100000000000000000000000100000001000000000000000000003070101070101070101ff520"
     "00c00000004000202020001ff5c000a4040484850484850ff90000a0000000000eb0001ff93df2840116235b6df30801281646221c3"
     "4d35c80080a1d000c78443c18017302ea216adb9c0f08036a1854700c7c23c7ce2218621471e7e10756109c66e77167b1af123a364f"
     "06039f2b9e3002eb68cba1b1fe5001178aca32081119efcffc240221a105cbe1080037ff0118bf0840f1411a2bc1800c000881f0060"
     "3da62efc60df18103016bf37f800e000fd0000c200"},
};
enum { NPAG = sizeof(casos) / sizeof(casos[0]) };

/* El color de la entrada k de la paleta. */
static void paleta(int k, int c[3]) {
    c[0] = k % 4 * 60 + 30;
    c[1] = k / 4 * 60 + 30;
    c[2] = k % 5 ? 200 : 40;
}

static void esperado(int que, int x, int y, int c[3]) {
    c[0] = x * 15;
    c[1] = y * 15;
    c[2] = (x < 8) != (y < 5) ? 200 : 40;
    if (que == PALETA) paleta(x / 4 + 4 * (y / 4), c);
    if (que == ALFA && x >= 8) c[0] = c[1] = c[2] = 255;
    if (que == SYCC) { /* Y 120, Cb 90, Cr 170 */
        c[0] = 179;
        c[1] = 103;
        c[2] = 53;
    }
    for (int j = 0; que == INVERTIDO && j < 3; j++) c[j] = 255 - c[j];
}

/* Objetos: 1 catálogo, 2 páginas, y por página i: 3 + 3i la página, 4 + 3i el contenido, 5 + 3i la imagen. */
static pdf pdf_de_prueba(void) {
    char indexed[160], *s = indexed;
    s += snprintf(s, 40, "/ColorSpace [/Indexed /DeviceRGB 15 <");
    for (int k = 0; k < 16; k++) {
        int c[3];
        paleta(k, c);
        s += snprintf(s, 7, "%02x%02x%02x", (unsigned)c[0], (unsigned)c[1], (unsigned)c[2]);
    }
    snprintf(s, 4, ">]");
    const char *const dic[] = {[NORMAL] = "/ColorSpace /DeviceRGB", [SIN_CS] = "", [INDEXED] = indexed,
                               [ALFA_] = "/ColorSpace /DeviceRGB /SMaskInData 1",
                               [DECODE] = "/ColorSpace /DeviceRGB /Decode [1 0 1 0 1 0]"};
    pdf p = {0};
    pdf_arbol(&p, NPAG, 3, 3);
    for (int i = 0; i < NPAG; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 16 16] /Resources << /XObject << /I %d 0 R >> >>"
                       " /Contents %d 0 R >>", 5 + 3 * i, 4 + 3 * i);
        pdf_contenido(&p, "q 16 0 0 16 0 0 cm /I Do Q");
        static uint8_t b[4096];
        const size_t n = de_hex(casos[i].hex, b, sizeof(b));
        pdf_flujo(&p, b, n, "/Type /XObject /Subtype /Image /Width 16 /Height 16 /Filter /JPXDecode %s", dic[casos[i].dic]);
    }
    pdf_acabar(&p);
    return p;
}

/* El alfa del JPX prevalece sobre una clave de color, una plantilla y hasta una /SMask contradictoria
 * (ISO 32000-2, 11.6.4.3 y tabla 87). En la última página se desactiva y cuenta la clave. */
static void probar_prioridad(const char *hex) {
    static const char *const mascaras[] = {
        "/SMaskInData 1 /Mask [0 255 0 255 0 255]", "/SMaskInData 1 /Mask 15 0 R",
        "/SMaskInData 1 /SMask 16 0 R", "/SMaskInData 0 /Mask [0 255 0 255 0 255]"
    };
    enum { N = sizeof(mascaras) / sizeof(mascaras[0]) };
    _Static_assert(3 + 3 * N == 15, "la primera máscara es el objeto 15");
    uint8_t b[4096], px[LADO * LADO * 4];
    const size_t n = de_hex(hex, b, sizeof(b));
    pdf p = {0};
    pdf_arbol(&p, N, 3, 3);
    for (int i = 0; i < N; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 16 16] /Resources << /XObject << /I %d 0 R >> >>"
                       " /Contents %d 0 R >>", 5 + 3 * i, 4 + 3 * i);
        pdf_contenido(&p, "16 0 0 16 0 0 cm /I Do");
        pdf_flujo(&p, b, n, "/Type /XObject /Subtype /Image /Width 16 /Height 16 /Filter /JPXDecode"
                            " /ColorSpace /DeviceRGB %s", mascaras[i]);
    }
    pdf_flujo(&p, "\xff", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ImageMask true /BitsPerComponent 1");
    pdf_flujo(&p, "\0", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ColorSpace /DeviceGray /BitsPerComponent 8");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < N; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int y = 0; y < LADO; y++) {
            for (int x = 0; x < LADO; x++) {
                int e[3];
                esperado(ALFA, x, y, e);
                if (i == N - 1) e[0] = e[1] = e[2] = 255;
                const uint8_t rgb[3] = {(uint8_t)e[0], (uint8_t)e[1], (uint8_t)e[2]};
                comprobar_punto(px, LADO, i, x, LADO - y, rgb, 1);
            }
        }
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    pdf doc = pdf_de_prueba();
    bp_doc *d = pdf_abrir(&doc);
    static uint8_t a[LADO * LADO * 4];
    for (int p = 0; p < NPAG; p++) {
        if (casos[p].dic == ALFA_) probar_prioridad(casos[p].hex);
        dibujar_igual(d, p, LADO, a);
        int peor = 0;
        long suma = 0;
        for (int y = 0; y < LADO; y++)
            for (int x = 0; x < LADO; x++) {
                int e[3];
                esperado(casos[p].espera, x, y, e);
                for (int j = 0; j < 3; j++) {
                    const int dif = abs((int)a[(y * LADO + x) * 4 + j] - e[j]);
                    suma += dif;
                    if (dif > peor) peor = dif;
                }
            }
        COMPROBAR(peor <= casos[p].tol, "%s: hasta %d niveles de diferencia", casos[p].nombre, peor);
        COMPROBAR(suma <= 24 * LADO * LADO * 3, "%s: %.1f niveles de media", casos[p].nombre, suma / (LADO * LADO * 3.0));
    }
    /* A 2 x 2 píxeles no hacen falta todas las resoluciones; sale la media de cada cuarto. */
    dibujar(d, 0, 2, 2, 1, a);
    static const uint8_t medias[4][3] = {{52, 52, 100}, {172, 52, 140}, {52, 172, 200}, {172, 172, 40}};
    for (int k = 0; k < 12; k++)
        COMPROBAR(abs((int)a[k / 3 * 4 + k % 3] - (int)medias[k / 3][k % 3]) <= 20, "reducida: canal %d del píxel %d = %d, y no %d",
                  k % 3, k / 3, a[k / 3 * 4 + k % 3], medias[k / 3][k % 3]);
    bp_close(d);
    pdf_liberar(&doc);
    return resultado("jpx");
}
