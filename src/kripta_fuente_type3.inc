/* SPDX-License-Identifier: AGPL-3.0-only */
/* Fuentes Type3 (ISO 32000-1, 9.6.5). Incluido por bp_render.c después de bp_exec_content_stream_impl.
 *
 * Procedencia: portado de kret-pdf-engine, etiqueta arena-5f0974a (no0bie, AGPL-3.0), src/bp_render.c:
 * tablas de codificación bp_t3_name_pool/bp_t3_enc_* (las de ReportLab, como dice kret), bp_t3_build_encoding,
 * bp_t3_find_charproc, bp_t3_font_usable y bp_show_type3. Adaptación de Kripta Studios (2026-12-20) a este árbol,
 * que no tiene bp_exec_content_stream_glyph ni la caché de fuentes de kret:
 *   - Tf guarda en el estado gráfico la fuente Type3 (t3_font), los recursos donde se eligió y la profundidad;
 *   - el estado del CharProc se pasa al intérprete anidado por bp_t3_semilla (hilo local), que el intérprete
 *     copia al arrancar; d0/d1 dejan la anchura en bp_t3_ancho;
 *   - límites: anidamiento de CharProcs (BP_T3_ANIDA), glifos pintados por operador de texto de nivel 0
 *     (BP_T3_PRESUPUESTO, compartido por los anidados) y la profundidad del intérprete (48, como los formularios).
 */

#define BP_T3_ANIDA       3

static const char bp_t3_name_pool[] =
    ".notdef\0space\0exclam\0quotedbl\0numbersign\0dollar\0percent\0ampersand\0quote"
    "right\0parenleft\0parenright\0asterisk\0plus\0comma\0hyphen\0period\0slash\0zer"
    "o\0one\0two\0three\0four\0five\0six\0seven\0eight\0nine\0colon\0semicolon\0less"
    "\0equal\0greater\0question\0at\0A\0B\0C\0D\0E\0F\0G\0H\0I\0J\0K\0L\0M\0N\0O\0P\0"
    "Q\0R\0S\0T\0U\0V\0W\0X\0Y\0Z\0bracketleft\0backslash\0bracketright\0asciicircum"
    "\0underscore\0quoteleft\0a\0b\0c\0d\0e\0f\0g\0h\0i\0j\0k\0l\0m\0n\0o\0p\0q\0r\0"
    "s\0t\0u\0v\0w\0x\0y\0z\0braceleft\0bar\0braceright\0asciitilde\0exclamdown\0cen"
    "t\0sterling\0fraction\0yen\0florin\0section\0currency\0quotesingle\0quotedbllef"
    "t\0guillemotleft\0guilsinglleft\0guilsinglright\0fi\0fl\0endash\0dagger\0dagger"
    "dbl\0periodcentered\0paragraph\0bullet\0quotesinglbase\0quotedblbase\0quotedblr"
    "ight\0guillemotright\0ellipsis\0perthousand\0questiondown\0grave\0acute\0circum"
    "flex\0tilde\0macron\0breve\0dotaccent\0dieresis\0ring\0cedilla\0hungarumlaut\0o"
    "gonek\0caron\0emdash\0AE\0ordfeminine\0Lslash\0Oslash\0OE\0ordmasculine\0ae\0do"
    "tlessi\0lslash\0oslash\0oe\0germandbls\0Euro\0Scaron\0Zcaron\0trademark\0scaron"
    "\0zcaron\0Ydieresis\0brokenbar\0copyright\0logicalnot\0registered\0degree\0plus"
    "minus\0twosuperior\0threesuperior\0mu\0onesuperior\0onequarter\0onehalf\0threeq"
    "uarters\0Agrave\0Aacute\0Acircumflex\0Atilde\0Adieresis\0Aring\0Ccedilla\0Egrav"
    "e\0Eacute\0Ecircumflex\0Edieresis\0Igrave\0Iacute\0Icircumflex\0Idieresis\0Eth\0"
    "Ntilde\0Ograve\0Oacute\0Ocircumflex\0Otilde\0Odieresis\0multiply\0Ugrave\0Uacut"
    "e\0Ucircumflex\0Udieresis\0Yacute\0Thorn\0agrave\0aacute\0acircumflex\0atilde\0"
    "adieresis\0aring\0ccedilla\0egrave\0eacute\0ecircumflex\0edieresis\0igrave\0iac"
    "ute\0icircumflex\0idieresis\0eth\0ntilde\0ograve\0oacute\0ocircumflex\0otilde\0"
    "odieresis\0divide\0ugrave\0uacute\0ucircumflex\0udieresis\0yacute\0thorn\0ydier"
    "esis\0universal\0existential\0suchthat\0asteriskmath\0minus\0congruent\0Alpha\0"
    "Beta\0Chi\0Delta\0Epsilon\0Phi\0Gamma\0Eta\0Iota\0theta1\0Kappa\0Lambda\0Mu\0Nu"
    "\0Omicron\0Pi\0Theta\0Rho\0Sigma\0Tau\0Upsilon\0sigma1\0Omega\0Xi\0Psi\0Zeta\0t"
    "herefore\0perpendicular\0radicalex\0alpha\0beta\0chi\0delta\0epsilon\0phi\0gamm"
    "a\0eta\0iota\0phi1\0kappa\0lambda\0nu\0omicron\0pi\0theta\0rho\0sigma\0tau\0ups"
    "ilon\0omega1\0omega\0xi\0psi\0zeta\0similar\0Upsilon1\0minute\0lessequal\0infin"
    "ity\0club\0diamond\0heart\0spade\0arrowboth\0arrowleft\0arrowup\0arrowright\0ar"
    "rowdown\0second\0greaterequal\0proportional\0partialdiff\0notequal\0equivalence"
    "\0approxequal\0arrowvertex\0arrowhorizex\0carriagereturn\0aleph\0Ifraktur\0Rfra"
    "ktur\0weierstrass\0circlemultiply\0circleplus\0emptyset\0intersection\0union\0p"
    "ropersuperset\0reflexsuperset\0notsubset\0propersubset\0reflexsubset\0element\0"
    "notelement\0angle\0gradient\0registerserif\0copyrightserif\0trademarkserif\0pro"
    "duct\0radical\0dotmath\0logicaland\0logicalor\0arrowdblboth\0arrowdblleft\0arro"
    "wdblup\0arrowdblright\0arrowdbldown\0lozenge\0angleleft\0registersans\0copyrigh"
    "tsans\0trademarksans\0summation\0parenlefttp\0parenleftex\0parenleftbt\0bracket"
    "lefttp\0bracketleftex\0bracketleftbt\0bracelefttp\0braceleftmid\0braceleftbt\0b"
    "raceex\0angleright\0integral\0integraltp\0integralex\0integralbt\0parenrighttp\0"
    "parenrightex\0parenrightbt\0bracketrighttp\0bracketrightex\0bracketrightbt\0bra"
    "cerighttp\0bracerightmid\0bracerightbt\0"
;
static const uint16_t bp_t3_enc_standard[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    8, 14, 21, 30, 41, 48, 56, 66, 77, 87, 98, 107, 112, 118, 125, 132,
    138, 143, 147, 151, 157, 162, 167, 171, 177, 183, 188, 194, 204, 209, 215, 223,
    232, 235, 237, 239, 241, 243, 245, 247, 249, 251, 253, 255, 257, 259, 261, 263,
    265, 267, 269, 271, 273, 275, 277, 279, 281, 283, 285, 287, 299, 309, 322, 334,
    345, 355, 357, 359, 361, 363, 365, 367, 369, 371, 373, 375, 377, 379, 381, 383,
    385, 387, 389, 391, 393, 395, 397, 399, 401, 403, 405, 407, 417, 421, 432, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 443, 454, 459, 468, 477, 481, 488, 496, 505, 517, 530, 544, 558, 573, 576,
    0, 579, 586, 593, 603, 0, 618, 628, 635, 650, 663, 677, 692, 701, 0, 713,
    0, 726, 732, 738, 749, 755, 762, 768, 778, 0, 787, 792, 0, 800, 813, 820,
    826, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 833, 0, 836, 0, 0, 0, 0, 848, 855, 862, 865, 0, 0, 0, 0,
    0, 878, 0, 0, 0, 881, 0, 0, 890, 897, 904, 907, 0, 0, 0, 0,
};

static const uint16_t bp_t3_enc_winansi[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    8, 14, 21, 30, 41, 48, 56, 505, 77, 87, 98, 107, 112, 118, 125, 132,
    138, 143, 147, 151, 157, 162, 167, 171, 177, 183, 188, 194, 204, 209, 215, 223,
    232, 235, 237, 239, 241, 243, 245, 247, 249, 251, 253, 255, 257, 259, 261, 263,
    265, 267, 269, 271, 273, 275, 277, 279, 281, 283, 285, 287, 299, 309, 322, 334,
    726, 355, 357, 359, 361, 363, 365, 367, 369, 371, 373, 375, 377, 379, 381, 383,
    385, 387, 389, 391, 393, 395, 397, 399, 401, 403, 405, 407, 417, 421, 432, 628,
    918, 628, 635, 481, 650, 692, 586, 593, 738, 701, 923, 544, 862, 628, 930, 628,
    628, 345, 66, 517, 663, 628, 579, 826, 749, 937, 947, 558, 904, 628, 954, 961,
    8, 443, 454, 459, 496, 477, 971, 488, 778, 981, 836, 530, 991, 118, 1002, 755,
    1013, 1020, 1030, 1042, 732, 1056, 618, 603, 792, 1059, 865, 677, 1071, 1082, 1090, 713,
    1104, 1111, 1118, 1130, 1137, 1147, 833, 1153, 1162, 1169, 1176, 1188, 1198, 1205, 1212, 1224,
    1234, 1238, 1245, 1252, 1259, 1271, 1278, 1288, 855, 1297, 1304, 1311, 1323, 1333, 1340, 907,
    1346, 1353, 1360, 1372, 1379, 1389, 878, 1395, 1404, 1411, 1418, 1430, 1440, 1447, 1454, 1466,
    1476, 1480, 1487, 1494, 1501, 1513, 1520, 1530, 897, 1537, 1544, 1551, 1563, 1573, 1580, 1586,
};

static const uint16_t bp_t3_enc_macroman[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    8, 14, 21, 30, 41, 48, 56, 505, 77, 87, 98, 107, 112, 118, 125, 132,
    138, 143, 147, 151, 157, 162, 167, 171, 177, 183, 188, 194, 204, 209, 215, 223,
    232, 235, 237, 239, 241, 243, 245, 247, 249, 251, 253, 255, 257, 259, 261, 263,
    265, 267, 269, 271, 273, 275, 277, 279, 281, 283, 285, 287, 299, 309, 322, 334,
    726, 355, 357, 359, 361, 363, 365, 367, 369, 371, 373, 375, 377, 379, 381, 383,
    385, 387, 389, 391, 393, 395, 397, 399, 401, 403, 405, 407, 417, 421, 432, 0,
    1137, 1147, 1153, 1169, 1238, 1278, 1323, 1353, 1346, 1360, 1379, 1372, 1389, 1395, 1411, 1404,
    1418, 1430, 1447, 1440, 1454, 1466, 1480, 1494, 1487, 1501, 1520, 1513, 1544, 1537, 1551, 1563,
    586, 1013, 454, 459, 488, 628, 618, 907, 1002, 981, 937, 732, 778, 0, 833, 855,
    0, 1020, 0, 0, 477, 1056, 0, 0, 0, 0, 0, 836, 865, 0, 878, 897,
    713, 443, 991, 0, 481, 0, 0, 530, 677, 692, 8, 1104, 1130, 1271, 862, 904,
    579, 826, 517, 663, 345, 66, 1530, 0, 1586, 961, 468, 496, 544, 558, 573, 576,
    593, 603, 635, 650, 701, 1118, 1176, 1111, 1188, 1162, 1205, 1212, 1224, 1198, 1252, 1259,
    0, 1245, 1304, 1311, 1297, 881, 738, 749, 755, 762, 768, 787, 792, 800, 813, 820,
};

static const uint16_t bp_t3_enc_symbol[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    8, 14, 1596, 30, 1606, 48, 56, 1618, 77, 87, 1627, 107, 112, 1640, 125, 132,
    138, 143, 147, 151, 157, 162, 167, 171, 177, 183, 188, 194, 204, 209, 215, 223,
    1646, 1656, 1662, 1667, 1671, 1677, 1685, 1689, 1695, 1699, 1704, 1711, 1717, 1724, 1727, 1730,
    1738, 1741, 1747, 1751, 1757, 1761, 1769, 1776, 1782, 1785, 1789, 287, 1794, 309, 1804, 334,
    1818, 1828, 1834, 1839, 1843, 1849, 1857, 1861, 1867, 1871, 1876, 1881, 1887, 1056, 1894, 1897,
    1905, 1908, 1914, 1918, 1924, 1928, 1936, 1943, 1949, 1952, 1956, 407, 417, 421, 1961, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    918, 1969, 1978, 1985, 468, 1995, 481, 2004, 2009, 2017, 2023, 2029, 2039, 2049, 2057, 2068,
    1013, 1020, 2078, 2085, 1288, 2098, 2111, 628, 1530, 2123, 2132, 2144, 692, 2156, 2168, 2181,
    2196, 2202, 2211, 2220, 2232, 2247, 2258, 2267, 2280, 2286, 2301, 2316, 2326, 2339, 2352, 2360,
    2371, 2377, 2386, 2400, 2415, 2430, 2438, 2446, 991, 2454, 2465, 2475, 2488, 2501, 2512, 2526,
    2539, 2547, 2557, 2570, 2584, 2598, 2608, 2620, 2632, 2644, 2658, 2672, 2686, 2698, 2711, 2723,
    0, 2731, 2742, 2751, 2762, 2773, 2784, 2797, 2810, 2823, 2838, 2853, 2868, 2881, 2895, 0,
};

static void bp_t3_build_encoding(bp_doc *doc, bp_arena *arena, bp_val *font, const char *out[256]) {
    bp_val *enc = bp_dict_get_resolved(doc, arena, font, "Encoding");
    bp_val *base = (enc && enc->type == BP_VAL_DICT)
                 ? bp_dict_get_resolved(doc, arena, enc, "BaseEncoding") : enc;
    const uint16_t *tab = bp_t3_enc_standard;
    if (base && base->type == BP_VAL_NAME) {
        const char *n = base->u.str.s;
        if (!strcmp(n, "WinAnsiEncoding")) tab = bp_t3_enc_winansi;
        else if (!strcmp(n, "MacRomanEncoding")) tab = bp_t3_enc_macroman;
        else if (!strcmp(n, "SymbolEncoding")) tab = bp_t3_enc_symbol;
    }
    for (int i = 0; i < 256; i++) out[i] = bp_t3_name_pool + tab[i];
    if (!enc || enc->type != BP_VAL_DICT) return;
    bp_val *diff = bp_dict_get_resolved(doc, arena, enc, "Differences");
    if (!diff || diff->type != BP_VAL_ARRAY) return;
    int64_t code = 256;
    for (int i = 0; i < diff->u.arr.len; i++) {
        bp_val *v = bp_resolve(doc, arena, diff->u.arr.items[i]);
        if (!v) continue;
        if (v->type == BP_VAL_INT) {
            code = v->u.i;
        } else if (v->type == BP_VAL_NAME && code >= 0 && code < 256) {
            out[code++] = v->u.str.s;
        }
    }
}

static bp_val *bp_t3_find_charproc(bp_doc *doc, bp_arena *arena, bp_val *charprocs,
                                   const char *name) {
    if (!charprocs || !name || !name[0]) return NULL;
    bp_val *cp = bp_dict_get_resolved(doc, arena, charprocs, name);
    return (cp && cp->type == BP_VAL_STREAM) ? cp : NULL;
}

/* CharProcs ya descodificados, por el número de su objeto: el texto repite las mismas letras y las páginas, la misma fuente. Solo los
 * que cuestan a la página lo que ocupan (sin filtro o con Flate a secas, y sin object streams de por medio), y usar uno le cuesta lo mismo que descodificarlo otra vez:
 * esté guardado o no, el dibujo es el mismo. Lleno, no entra ninguno más. */
enum { BP_T3_HUECOS = 8192, BP_T3_SONDEO = 16 };
#define BP_T3_GUARDA (4u << 20)
#define BP_T3_GUARDA_UNO (64u << 10)
struct bp_t3_cache {
    size_t bytes, prog_bytes;
    struct { int num; uint32_t n; uint8_t *d; bp_t3_prog *p; bool sin; } v[BP_T3_HUECOS]; /* num 0: libre; p, ya troceado, en vez de d; sin, no se puede */
};

void bp_t3_cache_liberar(struct bp_t3_cache *c) {
    if (!c) return;
    for (int i = 0; i < BP_T3_HUECOS; i++) {
        free(c->v[i].d);
        if (c->v[i].p && --c->v[i].p->usos == 0) free(c->v[i].p);
    }
    free(c);
}

/* Con cache_mu: el hueco de num o, si no está, uno libre; -1 si no hay ninguno cerca. */
static int bp_t3_hueco(const struct bp_t3_cache *c, int num) {
    const uint32_t h = ((uint32_t)num * 2654435761u) >> 19;
    for (uint32_t k = 0; k < BP_T3_SONDEO; k++) {
        const int i = (int)((h + k) % BP_T3_HUECOS);
        if (c->v[i].num == num || c->v[i].num == 0) return i;
    }
    return -1;
}

/* Las órdenes de un trayecto y su pintura no miran más que sus números. Lo demás (nombres, cadenas, imágenes en línea) se lee del contenido. */
static bool bp_t3_apuntar(bp_t3_toma *t, uint32_t op_code, const bp_op_val *ops, int n_ops) {
    switch (op_code) {
    case BP_OP1('m'): case BP_OP1('l'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'): case BP_OP1('h'): case BP_OP2('r', 'e'):
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'): case BP_OP1('B'): case BP_OP2('B', '*'):
    case BP_OP1('b'): case BP_OP2('b', '*'): case BP_OP1('n'): case BP_OP1('W'): case BP_OP2('W', '*'): case BP_OP1('q'): case BP_OP1('Q'):
    case BP_OP2('c', 'm'): case BP_OP1('w'): case BP_OP1('J'): case BP_OP1('j'): case BP_OP1('M'): case BP_OP2('d', '0'): case BP_OP2('d', '1'):
        break;
    default: t->no = true;
    }
    if (t->no || t->n == t->cabe_n || (uint32_t)n_ops > t->cabe_nums - t->nums) return !(t->no = true);
    for (int k = 0; k < n_ops; k++) {
        if (ops[k].kind != TOK_NUM) return !(t->no = true);
        t->num[t->nums + (uint32_t)k] = ops[k].u.num;
    }
    t->nums += (uint32_t)n_ops;
    t->orden[t->n++] = op_code | (uint32_t)n_ops << 24;
    return true;
}

/* Para un contenido de clen bytes: cada orden y cada número ocupan al menos dos, con lo que los separa. */
static bool bp_t3_toma_abrir(bp_t3_toma *t, size_t clen) {
    memset(t, 0, sizeof(*t));
    t->cabe_n = t->cabe_nums = (uint32_t)(clen / 2u + 1u);
    t->num = (double *)(malloc)((size_t)t->cabe_nums * sizeof(double) + (size_t)t->cabe_n * sizeof(uint32_t));
    if (t->num) t->orden = (uint32_t *)(void *)(t->num + t->cabe_nums);
    return t->num != NULL;
}

/* Guarda lo apuntado de num, si está entero; si no se puede, no se vuelve a intentar. */
static void bp_t3_toma_cerrar(bp_doc *doc, int num, bp_t3_toma *t, size_t clen) {
    const size_t son = (size_t)t->nums * sizeof(double) + (size_t)t->n * sizeof(uint32_t);
    bp_t3_prog *p = t->entera ? (bp_t3_prog *)(malloc)(sizeof(*p) + son) : NULL;
    if (p) {
        uint32_t *const orden = (uint32_t *)(void *)(p->num + t->nums);
        *p = (bp_t3_prog){.usos = 1, .n = t->n, .nums = t->nums, .clen = (uint32_t)clen, .orden = orden};
        memcpy(p->num, t->num, (size_t)t->nums * sizeof(double));
        memcpy(orden, t->orden, (size_t)t->n * sizeof(uint32_t));
    }
    free(t->num);
    pthread_mutex_lock(&doc->cache_mu);
    struct bp_t3_cache *const c = doc->t3;
    const int i = c ? bp_t3_hueco(c, num) : -1;
    if (i >= 0 && c->v[i].num == num && c->v[i].n == clen && !c->v[i].p) {
        if (p && c->prog_bytes + sizeof(*p) + son <= BP_T3_GUARDA) {
            c->prog_bytes += sizeof(*p) + son;
            c->v[i].p = p;
            p = NULL;
            free(c->v[i].d);
            c->v[i].d = NULL;
            c->bytes -= c->v[i].n;
        } else if (p || t->no) {
            c->v[i].sin = true;
        }
    }
    pthread_mutex_unlock(&doc->cache_mu);
    free(p);
}

static void bp_t3_prog_soltar(bp_doc *doc, bp_t3_prog *p) {
    pthread_mutex_lock(&doc->cache_mu);
    const bool nadie = --p->usos == 0;
    pthread_mutex_unlock(&doc->cache_mu);
    if (nadie) free(p);
}

/* El CharProc num, si está: ya troceado en *prog (se suelta con bp_t3_prog_soltar), o una copia de sus bytes, que se libera con free.
 * *apuntable: aún no se ha intentado trocear. */
static uint8_t *bp_t3_guardado(bp_doc *doc, int num, size_t *n, bp_t3_prog **prog, bool *apuntable) {
    uint8_t *d = NULL;
    pthread_mutex_lock(&doc->cache_mu);
    const int i = doc->t3 ? bp_t3_hueco(doc->t3, num) : -1;
    if (i >= 0 && doc->t3->v[i].num == num && doc->t3->v[i].p) {
        if (bp_dec_repetir(doc, doc->t3->v[i].n)) {
            *prog = doc->t3->v[i].p;
            (*prog)->usos++;
            *n = doc->t3->v[i].n;
        }
    } else if (i >= 0 && doc->t3->v[i].num == num) {
        *n = doc->t3->v[i].n;
        *apuntable = !doc->t3->v[i].sin;
        d = (uint8_t *)malloc(*n);
        if (d && bp_dec_repetir(doc, *n)) { /* se cobra con la memoria ya en la mano: si no la hay, lo cobra quien lo descodifique */
            memcpy(d, doc->t3->v[i].d, *n);
        } else {
            free(d);
            d = NULL;
        }
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return d;
}

static void bp_t3_guardar(bp_doc *doc, const bp_val *cp, int num, const uint8_t *d, size_t n) {
    const bp_val *dic = cp->u.stream.dict;
    if (n == 0 || n > BP_T3_GUARDA_UNO || !dic || cp->u.stream.en_memoria) return;
    if (bp_dict_get(dic, "DecodeParms") || bp_dict_get(dic, "DP") || bp_dict_get(dic, "Subtype")) return;
    const bp_val *f = bp_dict_get(dic, "Filter");
    if (f && f->type == BP_VAL_ARRAY && f->u.arr.len == 1) f = f->u.arr.items[0];
    if (f && !bp_val_is_name(f, "FlateDecode") && !bp_val_is_name(f, "Fl")) return;
    if (!bp_flujo_a_mano(doc, num, cp)) return;
    uint8_t *q = (uint8_t *)malloc(n);
    if (!q) return;
    memcpy(q, d, n);
    pthread_mutex_lock(&doc->cache_mu);
    if (!doc->t3) doc->t3 = (struct bp_t3_cache *)calloc(1, sizeof(struct bp_t3_cache));
    struct bp_t3_cache *const c = doc->t3;
    const int i = c && c->bytes + n <= BP_T3_GUARDA ? bp_t3_hueco(c, num) : -1;
    if (i >= 0 && c->v[i].num == 0) {
        c->v[i].num = num;
        c->v[i].n = (uint32_t)n;
        c->v[i].d = q;
        c->bytes += n;
        q = NULL;
    }
    pthread_mutex_unlock(&doc->cache_mu);
    free(q);
}

/* El CharProc de un nombre (ref, su valor en el diccionario), descodificado (se libera con free), o NULL. Si ya está troceado, NULL y *prog;
 * si se puede trocear al ejecutarlo, *apunta es su número. */
static uint8_t *bp_t3_leer(bp_doc *doc, bp_arena *arena, bp_val *charprocs, const char *name, const bp_val *ref, size_t *n, bp_t3_prog **prog, int *apunta) {
    const int num = ref && ref->type == BP_VAL_REF ? ref->u.ref.num : 0;
    bool apuntable = false;
    uint8_t *d = num > 0 ? bp_t3_guardado(doc, num, n, prog, &apuntable) : NULL;
    if (d && apuntable) *apunta = num;
    if (d || *prog) return d;
    *n = 0;
    const bp_val *cp = bp_t3_find_charproc(doc, arena, charprocs, name);
    if (!cp) return NULL;
    const unsigned reservas = bp_reserva_faltas();
    d = bp_decode_stream(doc, arena, cp, n);
    if (d && num > 0 && bp_reserva_faltas() == reservas && !bp_cuenta_perdida(doc)) bp_t3_guardar(doc, cp, num, d, *n);
    return d;
}

static bool bp_t3_font_usable(bp_doc *doc, bp_arena *arena, bp_val *fdict) {
    if (!fdict || fdict->type != BP_VAL_DICT) return false;
    if (!bp_val_is_name(bp_dict_get_resolved(doc, arena, fdict, "Subtype"), "Type3")) return false;
    bp_val *cp = bp_dict_get_resolved(doc, arena, fdict, "CharProcs");
    return cp && cp->type == BP_VAL_DICT && cp->u.dict.len > 0;
}

/* Tf: con una fuente Type3 con CharProcs, se dibuja con sus procedimientos; con cualquier otra, t3_font queda a
 * NULL. */
static void bp_t3_tf(bp_doc *doc, bp_arena *arena, bp_gstate *gs, const bp_val *fdict,
                     const bp_val *resources, int depth) {
    gs->t3_font = NULL;
    gs->t3_res = NULL;
    if (!fdict || !bp_t3_font_usable(doc, arena, (bp_val *)fdict)) return;
    gs->t3_font = fdict;
    gs->t3_res = resources;
    gs->t3_depth = depth;
}

/* Lo que hace falta de una fuente para pintar con ella, sin lo que depende del texto. */
typedef struct bp_t3_fuente {
    struct bp_t3_fuente *sig;
    const bp_val *font; /* está en la arena del contenido o en otra que dura más: su dirección no se repite */
    bp_val *charprocs;  /* NULL: no pinta ni avanza */
    bp_mat fm;
    const bp_val *gres; /* NULL: los del Tf */
    bp_val *widths;
    int first_char;
    bool have_widths, cabales;
    double missing_width;
    const char *enc[256];
    const bp_val *ref[256]; /* su CharProc, sin resolver; vale con visto */
    bool visto[256];
} bp_t3_fuente;
enum { BP_T3_FUENTES = 16 }; /* por contenido */

static void bp_t3_fuentes_soltar(bp_t3_fuente *f) {
    while (f) {
        bp_t3_fuente *const sig = f->sig;
        free(f);
        f = sig;
    }
}

static void bp_t3_preparar(bp_doc *doc, bp_arena *arena, bp_val *font, bp_t3_fuente *f) {
    f->sig = NULL;
    f->font = font;
    memset(f->visto, 0, sizeof(f->visto));
    f->charprocs = bp_dict_get_resolved(doc, arena, font, "CharProcs");
    if (!f->charprocs || f->charprocs->type != BP_VAL_DICT) {
        f->charprocs = NULL;
        return;
    }
    f->fm = (bp_mat){0.001, 0.0, 0.0, 0.001, 0.0, 0.0};
    bp_val *fmv = bp_dict_get_resolved(doc, arena, font, "FontMatrix");
    if (fmv && fmv->type == BP_VAL_ARRAY && fmv->u.arr.len == 6) {
        bp_mat tmp;
        bp_read_matrix(doc, arena, fmv, &tmp);
        if (bp_mat_razonable(tmp, 1e12)) f->fm = tmp;
    }
    f->gres = bp_dict_get_resolved(doc, arena, font, "Resources");
    if (f->gres && f->gres->type != BP_VAL_DICT) f->gres = NULL;
    bp_t3_build_encoding(doc, arena, font, f->enc);
    f->widths = bp_dict_get_resolved(doc, arena, font, "Widths");
    f->have_widths = f->widths && f->widths->type == BP_VAL_ARRAY && f->widths->u.arr.len > 0;
    const bp_val *primero = bp_dict_get_resolved(doc, arena, font, "FirstChar");
    f->first_char = (int)bp_val_int(primero, 0);
    f->cabales = primero && primero->type == BP_VAL_INT; /* sin /FirstChar no se sabe qué códigos quedan fuera */
    f->missing_width = 0.0;
    bp_val *fdsc = bp_dict_get_resolved(doc, arena, font, "FontDescriptor");
    if (fdsc && fdsc->type == BP_VAL_DICT)
        f->missing_width = bp_val_num(bp_dict_get_resolved(doc, arena, fdsc, "MissingWidth"), 0.0);
}

/* La fuente, preparada en este contenido; aqui es donde se prepara si no se guarda. Sus objetos quedan en la arena del contenido. */
static bp_t3_fuente *bp_t3_fuente_de(bp_doc *doc, bp_arena *arena, const bp_relleno_ctx *rel, bp_val *font, bp_t3_fuente *aqui) {
    int n = 0;
    bp_t3_fuente **a = &rel->fc->t3;
    for (; *a; a = &(*a)->sig, n++) {
        bp_t3_fuente *const f = *a;
        if (f->font != font) continue;
        *a = f->sig; /* delante: la próxima cadena suele ser suya */
        f->sig = rel->fc->t3;
        rel->fc->t3 = f;
        return f;
    }
    bp_t3_fuente *const f = n < BP_T3_FUENTES ? (bp_t3_fuente *)(malloc)(sizeof(*f)) : NULL;
    bp_t3_preparar(doc, f ? rel->arena : arena, font, f ? f : aqui);
    if (!f) return aqui;
    f->sig = rel->fc->t3;
    return rel->fc->t3 = f;
}

/* bp_tk_empezar con la caja de un glifo: la /FontBBox b de su fuente, que muchas ponen a ojo, con otro tanto por cada lado; sin ella, toda la
 * superficie, y solo en unas cuantas letras de la página. */
static bool bp_tk_glifo(bp_tk_obra *o, const bp_gstate *gs, const double b[4], bp_mat m, bp_surface *surf) {
    int c[4] = {0, 0, surf->w, surf->h};
    const double w = fabs(b[2] - b[0]), h = fabs(b[3] - b[1]);
    if (w > 0.0 && h > 0.0 && isfinite(w + h)) {
        const double x = fmin(b[0], b[2]), y = fmin(b[1], b[3]);
        double t[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
        for (int k = 0; k < 4; k++) {
            double p[2];
            bp_mat_apply(m, k & 1 ? x + 2.0 * w : x - w, k & 2 ? y + 2.0 * h : y - h, &p[0], &p[1]);
            for (int i = 0; i < 2; i++) t[i] = fmin(t[i], p[i]), t[i + 2] = fmax(t[i + 2], p[i]);
        }
        for (int i = 0; i < 4; i++) c[i] = (int)bp_clampd(i < 2 ? floor(t[i]) - 2.0 : ceil(t[i]) + 2.0, 0.0, i % 2 ? surf->h : surf->w);
    } else if (++bp_tk_enteras > BP_TK_ENTERAS) {
        return false;
    }
    return bp_tk_empezar(o, gs, surf, gs->t3_depth, c, bp_tk_translucido(gs, true, true));
}

/* Pinta una cadena con la fuente Type3 de gs ejecutando el CharProc de cada código en el espacio del glifo:
 *   glifo -> dispositivo = FontMatrix * escala(Tfs) * traslación(pluma, 0) * [Th 0 0 1 0 Trise] * Tm * CTM.
 * El CharProc hereda todo el estado del texto salvo la CTM (color, alfa, fusión, máscara suave, recorte) y
 * resuelve sus recursos con los /Resources de la fuente o, si no tiene, con los del contexto del Tf.
 * Un código sin nombre en CharProcs no pinta nada. Avance: w0 = Widths[código - FirstChar] por FontMatrix.a, 0 fuera de
 * /Widths (tabla 112) y la anchura de d0/d1 si no hay /Widths; tx = (w0 * Tfs + Tc + Tw[código 32]) * Th.
 * El modo de texto no cuenta en una Type3 (9.3.6), pero con el 3, como hacen los demás lectores, el glifo no se pinta: es
 * el del texto que se pone encima de una página escaneada. */
static void bp_t3_cadena(bp_doc *doc, bp_gstate *gs, const bp_relleno_ctx *rel, const uint8_t *bytes, size_t len,
                       bp_surface *surf) {
    bp_val *font = (bp_val *)gs->t3_font;
    if (!font || !bytes || len == 0) return;
    bp_arena arena;
    bp_arena_init(&arena, 16 * 1024);
    bp_t3_fuente aqui, *const f = bp_t3_fuente_de(doc, &arena, rel, font, &aqui);
    if (!f->charprocs) {
        bp_arena_free(&arena);
        return;
    }
    const bp_mat fm = f->fm;
    const bp_val *const gres = f->gres ? f->gres : gs->t3_res;
    bp_val *const widths = f->widths;
    const bool have_widths = f->have_widths, cabales = f->cabales;
    const int first_char = f->first_char;
    const double missing_width = f->missing_width;

    bp_mat text_to_dev;
    if (gs->h_scale == 100.0 && gs->text_rise == 0.0) {
        text_to_dev = bp_mat_mul(gs->tm, gs->ctm);
    } else {
        bp_mat trm_local = {gs->h_scale / 100.0, 0.0, 0.0, 1.0, 0.0, gs->text_rise};
        text_to_dev = bp_mat_mul(bp_mat_mul(trm_local, gs->tm), gs->ctm);
    }

    bp_t3_cupo local_budget = {BP_T3_PRESUPUESTO, BP_T3_BYTES};
    bp_t3_cupo *prev_budget = bp_t3_presupuesto;
    bp_t3_cupo *budget = prev_budget ? prev_budget : &local_budget;
    bp_t3_presupuesto = budget;
    bool may_paint = bp_t3_nivel < BP_T3_ANIDA && gs->t3_depth < 46 &&
                     gs->render_mode != 3;
    if (bp_t3_nivel >= BP_T3_ANIDA) bp_form_cortar(doc);
#if defined(KRIPTA_C1)
    /* C1: lo que el lote de la página tenga guardado va antes que los glifos. */
    if (may_paint && bp_c1_tls && bp_c1_tls->lote && bp_c1_abierto(bp_c1_tls->lote, NULL, NULL))
        bp_c1_vaciar(bp_c1_tls->lote);
#endif
#ifdef KRIPTA_A70
    /* A70: como sh y Do, los glifos Type3 se pintan en el coordinador tras vaciar el registro. */
    a70_reg *a70r = may_paint ? a70_tls : NULL;
    if (a70r) a70_direct_begin(a70r);
#endif

    bp_tk *const tk = &bp_tk_tls;
    double tk_caja[4] = {0.0, 0.0, 0.0, 0.0};
    const bool tk_mira = may_paint && bp_tk_mira(tk, gs, true, true);
    if (tk_mira) {
        const bp_val *b = bp_dict_get_resolved(doc, &arena, font, "FontBBox");
        for (int k = 0; b && b->type == BP_VAL_ARRAY && b->u.arr.len == 4 && k < 4; k++) tk_caja[k] = bp_val_num(bp_resolve(doc, &arena, b->u.arr.items[k]), 0.0);
    }

    const double fs = gs->font_size;
    double pen = 0.0;
    for (size_t i = 0; i < len; i++) {
        unsigned code = bytes[i];
        double glyph_w = missing_width, d_w = missing_width;
        bool la_tiene = have_widths && cabales;
        if (have_widths) {
            int64_t wi = (int64_t)code - first_char;
            if (wi >= 0 && wi < widths->u.arr.len) {
                double wn = bp_val_num(bp_resolve(doc, &arena, widths->u.arr.items[wi]), 0.0);
                if (bp_finito(wn) && fabs(wn) < 1e12) glyph_w = wn;
                la_tiene = true;
            }
        }
        bool anidado = bp_t3_nivel > 0;
        if (may_paint && (!anidado || budget->glifos > 0) && fs != 0.0 && bp_finito(fs) && bp_kf_queda(doc)) {
            size_t clen = 0;
            if (!f->visto[code]) {
                f->ref[code] = f->enc[code] && f->enc[code][0] ? bp_dict_get(f->charprocs, f->enc[code]) : NULL;
                f->visto[code] = true;
            }
            bp_t3_prog *prog = NULL;
            int apunta = 0;
            uint8_t *cdata = bp_t3_leer(doc, &arena, f->charprocs, f->enc[code], f->ref[code], &clen, &prog, &apunta);
            if (cdata || prog) {
                /* el glifo cuesta lo que se interpreta de su CharProc más el fijo de una cadena; lo que
                 * rellene o trace, aparte (bp_t3_gastar) */
                if (clen > 0 && (!anidado || clen <= budget->bytes) &&
                    bp_kf_gastar(doc, BP_KF_PINTURA_FIJO + (double)clen)) {
                    if (anidado) {
                        budget->glifos--;
                        budget->bytes -= clen;
                    }
                    bp_mat pen_m = {1.0, 0.0, 0.0, 1.0, pen, 0.0};
                    bp_mat origin = bp_mat_mul(pen_m, text_to_dev);
                    bp_mat fs_m = {fs, 0.0, 0.0, fs, 0.0, 0.0};
                    bp_gstate seed = *gs;
                    seed.ctm = bp_mat_mul(fm, bp_mat_mul(fs_m, origin));
                    if (!bp_mat_razonable(seed.ctm, 1e12)) { /* matriz desbocada: no se pinta */
                        free(cdata);
                        if (prog) bp_t3_prog_soltar(doc, prog);
                        goto avance;
                    }
                    seed.tm = bp_mat_identity();
                    seed.tlm = bp_mat_identity();
                    seed.clip_owned = false; /* comparte el recorte del texto; no lo libera */
                    seed.t3_font = NULL;     /* el texto de un CharProc no hereda esta fuente, ni el modo */
                    seed.render_mode = 0;
                    seed.t3_res = NULL;
                    seed.font_res_dict = NULL;
                    seed.font_name[0] = '\0';
                    /* un patrón se busca y se coloca donde se eligió, no en los recursos ni el espacio del glifo */
                    if (seed.fill_cs == BP_CS_PATTERN && !seed.pat_res) {
                        seed.pat_res = rel->resources;
                        seed.pat_ctm = rel->base_ctm;
                    }
                    if (seed.stroke_cs == BP_CS_PATTERN && !seed.trz_res) {
                        seed.trz_res = rel->resources;
                        seed.trz_ctm = rel->base_ctm;
                    }
                    double *prev_w = bp_t3_ancho;
                    bp_t3_ancho = &d_w;
                    const bool prev_c = bp_t3_sin_color;
                    bp_t3_sin_color = false;
                    bp_t3_semilla = &seed;
                    bp_t3_nivel++;
                    bp_mg_libro.mal = true;
                    bp_t3_toma toma;
                    const bool tomando = apunta > 0 && bp_t3_toma_abrir(&toma, clen);
                    bp_t3_prog_semilla = prog;
                    bp_t3_toma_semilla = tomando ? &toma : NULL;
                    bp_tk_obra obra;
                    const bool junta = tk_mira && !(tk->sola && !tk->vivo && len == 1) && bp_tk_glifo(&obra, gs, tk_caja, seed.ctm, surf);
                    bp_exec_content_stream_impl(doc, &arena, NULL, cdata, clen, gres, seed.ctm, surf, 1,
                                                gs->t3_depth + 1);
                    if (tomando) bp_t3_toma_cerrar(doc, apunta, &toma, clen);
                    if (junta && obra.forma) { /* otra vez, por su forma; no cuenta en lo que puede gastar la página */
                        bp_gstate g = seed;
                        bp_surface forma = bp_tk_forma(&obra, surf, &g);
                        const bp_ko_gasto gasto = bp_ko_gastado(doc);
                        const double ancho = d_w;
                        bp_t3_sin_color = false;
                        bp_t3_semilla = &g;
                        bp_t3_prog_semilla = prog;
                        bp_exec_content_stream_impl(doc, &arena, NULL, cdata, clen, gres, g.ctm, &forma, 1, gs->t3_depth + 1);
                        bp_ko_gasto_poner(doc, &gasto);
                        d_w = ancho;
                    }
                    if (junta) bp_tk_acabar(&obra, surf);
                    bp_t3_nivel--;
                    bp_t3_semilla = NULL;
                    bp_t3_ancho = prev_w;
                    bp_t3_sin_color = prev_c;
                }
                free(cdata);
                if (prog) bp_t3_prog_soltar(doc, prog);
            }
        }
    avance:;
        double wx = la_tiene ? glyph_w : d_w;
        if (!bp_finito(wx)) wx = 0.0;
        pen += (wx * fm.a) * fs + gs->char_space + (code == 32 ? gs->word_space : 0.0);
    }
#ifdef KRIPTA_A70
    if (a70r) a70_direct_end(a70r);
#endif
    bp_t3_presupuesto = prev_budget;
    bp_arena_free(&arena);
    if (bp_finito(pen)) {
        bp_mat adv = {1.0, 0.0, 0.0, 1.0, pen * (gs->h_scale / 100.0), 0.0};
        gs->tm = bp_mat_mul(adv, gs->tm);
    }
}

/* La caché Type 3 guarda las instrucciones del CharProc, no sus píxeles. La segunda ejecución usa
 * la misma posición de partida y solo la primera deja avanzada la matriz de texto. */
static void bp_t3_show(bp_doc *doc, bp_gstate *gs, const bp_relleno_ctx *rel, const uint8_t *bytes, size_t len, bp_surface *surf) {
    const bp_mat inicio = gs->tm;
    bp_t3_cadena(doc, gs, rel, bytes, len, surf);
    if (!bp_ko_trama(surf, rel->fc)) return;
    if (gs->fill_cs != BP_CS_PATTERN && gs->stroke_cs != BP_CS_PATTERN && bp_ko_recursos_opacos(doc, gs->t3_font)) return;
    bp_ko *ko = bp_ko_actual;
    bp_ko_otra otra;
    if (!bp_ko_silueta_empezar(ko, len, &otra)) return;
    const bp_mat fin = gs->tm;
    gs->tm = inicio;
    bp_t3_cadena(doc, gs, rel, bytes, len, &otra.surf);
    gs->tm = fin;
    bp_ko_silueta_acabar(ko, &otra);
}
