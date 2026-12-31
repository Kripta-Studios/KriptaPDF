/* SPDX-License-Identifier: AGPL-3.0-only */
/* Plantillas de registro para leer el contenido por trozos (Kripta Studios, 2026-12-24). src/contenido/bp_render.c lo incluye antes de
 * bp_pbin_leer_trozo.
 *
 * El contenido grande lo escriben programas: tras un operador que cierra algo (h, f, S, ET, Q, re...) suele venir otro
 * registro con los mismos operadores y las mismas cifras en cada número. De un registro se aprende la forma: qué bytes son
 * cifras, cuáles son letras de una cadena y cuáles han de ser idénticos. El siguiente se compara entero, de 32 en 32 bytes,
 * y si encaja sus fichas están donde las de la plantilla: se convierten todos los números seguidos y las órdenes salen por
 * el mismo camino que las leídas una a una, con sus fusiones. Lo que no encaja, o no se puede aprender (más de 7 cifras a un
 * lado del punto, cadenas con escapes, vectores de varias piezas, diccionarios, comentarios, imágenes en línea), lo lee el
 * bucle general. Donde los registros no se repiten, se deja de mirar durante cada vez más bytes.
 *
 * La idea es de ZigZagPdf 0.1.2 (NOTICE, 7); el código es propio. */

enum {
    BP_PLANT_N = 4,        /* formas que se recuerdan, de la más reciente a la más antigua */
    BP_PLANT_LARGO = 512,  /* bytes de un registro, múltiplo de 32 */
    BP_PLANT_NUMS = 64,
    BP_PLANT_ORDENES = 48,
    BP_PLANT_CREDITO = 8,  /* lo que se puede fallar antes de dejar de mirar: un fallo cuesta 2 y un acierto da 1 */
    BP_PLANT_SALTO = 512,  /* bytes que se dejan pasar la primera vez */
    BP_PLANT_SALTO_MAX = 32768
};

typedef struct bp_plant_orden {
    bp_pbin_cmd cmd;  /* con arg_off y str_off desde el primer número y el primer byte del registro */
    uint16_t fin;     /* dónde acaba el operador */
    uint8_t seguidas; /* desde esta, órdenes que se apuntan tal cual: ni se funden ni cambian cómo se lee lo demás */
} bp_plant_orden;

typedef struct bp_plant_num {
    uint8_t cifras[16]; /* para los vectores: dónde está cada una desde de; enteras y decimales, con ceros por delante hasta 8 */
    double por, entre;  /* 10^decimales; el segundo, con el signo */
    uint16_t de;        /* dónde empiezan las cifras */
    uint8_t ne, nd;     /* cuántas enteras y decimales */
} bp_plant_num;

typedef struct bp_plantilla {
    int bloques; /* bytes que se comparan, de 32 en 32; 0: vacía */
    int nn, no;
    /* El byte k encaja si base[k] <= byte <= base[k] + rango[k] */
    uint8_t base[BP_PLANT_LARGO], rango[BP_PLANT_LARGO];
    bp_plant_num num[BP_PLANT_NUMS + 1]; /* se convierten de dos en dos: detrás del último, uno cualquiera */
    bp_plant_orden orden[BP_PLANT_ORDENES];
} bp_plantilla;

typedef struct bp_plantillas {
    bp_plantilla *t[BP_PLANT_N];
    const uint8_t *desde; /* hasta aquí no se mira */
    size_t salto;
    int credito;
    bp_plantilla de[BP_PLANT_N];
} bp_plantillas;

/* Para un trozo que se empieza a leer en desde. */
static void bp_plant_iniciar(bp_plantillas *l, const uint8_t *desde) {
    for (int k = 0; k < BP_PLANT_N; k++) {
        l->t[k] = &l->de[k];
        l->de[k].bloques = 0;
    }
    l->desde = desde;
    l->salto = BP_PLANT_SALTO;
    l->credito = BP_PLANT_CREDITO;
}

/* ¿Pinta op, con bp_pbin_tras_pintar detrás? */
static inline bool bp_op_pinta(uint32_t op) {
    return op == BP_OP1('S') || op == BP_OP1('f') || op == BP_OP1('F') || op == BP_OP2('f', '*');
}

/* ¿Acaba un registro en op? */
static inline bool bp_op_cierra(uint32_t op) {
    switch (op) {
    case BP_OP1('h'): case BP_OP2('r', 'e'): case BP_OP2('E', 'T'): case BP_OP1('Q'): case BP_OP1('n'):
    case BP_OP1('S'): case BP_OP1('s'): case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'):
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
        return true;
    default:
        return false;
    }
}

/* ¿Hace bp_pbin_leer_trozo algo con op, además de apuntarlo? */
static inline bool bp_op_mira(uint32_t op) {
    switch (op) {
    case BP_OP1('q'): case BP_OP1('Q'): case BP_OP2('D', 'o'): case BP_OP2('g', 's'): case BP_OP2('T', 'f'):
    case BP_OP2('E', 'T'): case BP_OP1('c'): case BP_OP1('v'): case BP_OP1('y'): case BP_OP1('h'):
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'):
        return true;
    default:
        return bp_op_pinta(op);
    }
}

/* El operador que empieza en p, de hasta 3 letras; 0 si lo que hay no es uno. */
static inline uint32_t bp_plant_op(const uint8_t *p, size_t *largo) {
    if (bp_cc[*p] & (BP_CC_STOP | BP_CC_NUM0)) return 0;
    uint32_t op = 0;
    for (size_t k = 0; k < 4; k++) {
        if (bp_cc[p[k]] & BP_CC_STOP) {
            *largo = k;
            return op == BP_OP2('B', 'I') ? 0 : op;
        }
        op |= (uint32_t)p[k] << (8 * k);
    }
    return 0;
}

/* Los bytes de una cadena sencilla que valen en el sitio de c: ninguno de ( ) \ y CR, que cambian su lectura. */
static inline void bp_plant_letra(uint8_t c, uint8_t *base, uint8_t *rango) {
    if (c < 0x0Eu) return; /* igual */
    *base = c < '(' ? 0x0Eu : c < '\\' ? ')' + 1u : '\\' + 1u;
    *rango = (uint8_t)((c < '(' ? '(' : c < '\\' ? '\\' : 0x100u) - 1u - *base);
}

/* Aprende en t el registro que empieza en p, donde no hay ninguna orden a medias. false si no puede ser. Con los mismos
 * límites que bp_pbin_leer_trozo para lo que va en una sola orden. Hay LARGO + 64 bytes legibles desde p. */
__attribute__((noinline))
static bool bp_plant_aprender(bp_plantilla *t, const uint8_t *p) {
    static const double d10[8] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7};
    const uint8_t *const fin = p + BP_PLANT_LARGO - 1; /* cabe el byte que sigue al último operador */
    const uint8_t *q = p;
    bp_plant_orden o = {0};
    size_t largo = 0;
    t->bloques = t->nn = t->no = 0;
    memcpy(t->base, p, sizeof(t->base));
    memset(t->rango, 0, sizeof(t->rango));
    for (;;) {
        while (q < fin && (bp_cc[*q] & BP_CC_WS)) q++;
        if (q >= fin) return false;
        if (bp_cc[*q] & BP_CC_NUM0) {
            const bool neg = *q == '-';
            if (neg || *q == '+') q++;
            const unsigned ne = bp_num_cuenta(q);
            const bool punto = ne < 8 && q[ne] == '.';
            const unsigned nd = punto ? bp_num_cuenta(q + ne + 1) : 0;
            const size_t de = (size_t)(q - p), n = ne + punto + nd;
            if (ne == 8 || nd == 8 || ne + nd == 0 || q + n >= fin || !(bp_cc[q[n]] & BP_CC_STOP) || o.cmd.n_args == 16 ||
                o.cmd.kind > BP_PBIN_NAME || t->nn == BP_PLANT_NUMS) {
                return false;
            }
            for (size_t k = 0; k < n; k++) {
                if (k == ne) continue; /* el punto */
                t->base[de + k] = '0';
                t->rango[de + k] = 9;
            }
            bp_plant_num *const u = &t->num[t->nn++];
            *u = (bp_plant_num){.por = d10[nd], .entre = neg ? -d10[nd] : d10[nd], .de = (uint16_t)de, .ne = (uint8_t)ne,
                                .nd = (uint8_t)nd};
            memset(u->cifras, 0xFF, sizeof(u->cifras));
            for (unsigned k = 0; k < ne; k++) u->cifras[8 - ne + k] = (uint8_t)k;
            for (unsigned k = 0; k < nd; k++) u->cifras[16 - nd + k] = (uint8_t)(ne + 1 + k);
            u[1] = u[0];
            o.cmd.n_args++;
            q += n;
        } else if (*q == '/' || *q == '(' || *q == '[') {
            const bool nombre = *q == '/', vector = *q == '[';
            const uint8_t *const tope_v = q + 62;
            if (o.cmd.kind != BP_PBIN_NUMS || o.cmd.n_args != 0 || fin - q <= 64) return false;
            q++;
            if (vector) { /* de una sola cadena */
                while (q < tope_v && (bp_cc[*q] & BP_CC_WS)) q++;
                if (*q++ != '(') return false;
            }
            const size_t de = (size_t)(q - p), tope = nombre ? 47 : 55;
            size_t n = 0;
            if (nombre) {
                while (n < tope && !(bp_cc[q[n]] & BP_CC_STOP) && q[n] != '#') n++;
                if (n == tope || q[n] == '#') return false;
            } else {
                while (n < tope && q[n] != ')' && q[n] != '(' && q[n] != '\\' && q[n] != '\r') n++;
                if (n == tope || q[n] != ')') return false;
                for (size_t k = 0; k < n; k++) bp_plant_letra(q[k], &t->base[de + k], &t->rango[de + k]);
            }
            o.cmd.kind = nombre ? BP_PBIN_NAME : vector ? BP_PBIN_STR_ARR : BP_PBIN_STR;
            o.cmd.str_off = (uint32_t)de;
            o.cmd.str_len = (uint16_t)n;
            q += n + !nombre;
            if (vector) {
                while (q < tope_v && (bp_cc[*q] & BP_CC_WS)) q++;
                if (q >= tope_v || *q++ != ']') return false;
            }
        } else {
            const uint32_t op = bp_plant_op(q, &largo);
            if (op == 0 || q + largo >= fin || t->no == BP_PLANT_ORDENES) return false;
            q += largo;
            o.cmd.op_code = op;
            o.fin = (uint16_t)(q - p);
            t->orden[t->no++] = o;
            if (!bp_op_mira(op)) {
                for (int k = t->no - 1; k >= 0 && (k == t->no - 1 || t->orden[k].seguidas != 0); k--) t->orden[k].seguidas++;
            }
            if (bp_op_cierra(op)) {
                /* `h f` o `ET Q` van en el mismo registro; detrás de los que pintan mira bp_pbin_tras_pintar */
                const uint8_t *r = q;
                while (r < fin && (bp_cc[*r] & BP_CC_WS)) r++;
                if (bp_op_pinta(op) || r >= fin || !bp_op_cierra(bp_plant_op(r, &largo))) break;
            }
            o = (bp_plant_orden){.cmd.arg_off = (uint32_t)t->nn};
        }
    }
    const int n = (int)(q - p) + 1;
    t->bloques = (n + 31) & ~31;
    memset(t->base + n, 0, (size_t)(t->bloques - n));
    memset(t->rango + n, 0xFF, (size_t)(t->bloques - n));
    return true;
}

/* ¿Es lo que empieza en p un registro como el de t? */
static inline bool bp_plant_encaja(const bp_plantilla *t, const uint8_t *p) {
    for (int i = 0; i < t->bloques; i += 32) {
        uint8_t mal = 0;
        for (int k = 0; k < 32; k++) mal |= (uint8_t)(p[i + k] - t->base[i + k]) > t->rango[i + k];
        if (mal) return false;
    }
    return t->bloques != 0;
}

#if defined(__x86_64__)
/* Las cuentas de arm64 en bp_plant_numeros: de los dos números de u, [enteras, decimales, enteras, decimales]. */
BP_X86_AVX2 static inline __m128i bp_plant_cifras(const bp_plant_num *u, const uint8_t *p) {
    const __m128i valor = _mm_set1_epi8(0x0F), diez = _mm_set1_epi16(10 + 256), cien = _mm_set1_epi32(100 + 65536);
    __m128i m[2]; /* de cada uno, 4 grupos de 4 cifras */
    for (int j = 0; j < 2; j++) {
        const __m128i c = _mm_and_si128(_mm_loadu_si128((const __m128i *)(const void *)(p + u[j].de)), valor);
        const __m128i o = _mm_shuffle_epi8(c, _mm_loadu_si128((const __m128i *)(const void *)u[j].cifras));
        m[j] = _mm_madd_epi16(_mm_maddubs_epi16(o, diez), cien);
    }
    return _mm_madd_epi16(_mm_packs_epi32(m[0], m[1]), _mm_set1_epi32(10000 + 65536));
}
BP_X86_AVX2 static void bp_plant_numeros_avx2(const bp_plant_num *u, const uint8_t *p, size_t n, double *v) {
    for (size_t k = 0; k < n; k += 2, u += 2) {
        const __m128i g = bp_plant_cifras(u, p);
        const __m128d ent = _mm_cvtepi32_pd(_mm_shuffle_epi32(g, _MM_SHUFFLE(3, 1, 2, 0)));
        const __m128d dec = _mm_cvtepi32_pd(_mm_shuffle_epi32(g, _MM_SHUFFLE(2, 0, 3, 1)));
        const __m128d a = _mm_loadu_pd(&u[0].por), b = _mm_loadu_pd(&u[1].por);
        _mm_storeu_pd(v + k, _mm_div_pd(_mm_fmadd_pd(ent, _mm_unpacklo_pd(a, b), dec), _mm_unpackhi_pd(a, b)));
    }
}
#define BP_PLANT_AVX2(u, p, n, v) (bp_x86_v3() ? (bp_plant_numeros_avx2(u, p, n, v), true) : false)
#else
#define BP_PLANT_AVX2(u, p, n, v) false
#endif

/* Los n números desde el de del registro p, que encaja en t, con el valor de bp_num_corto: el numerador y el denominador son
 * exactos y el cociente es el double más cercano. En v sobra sitio para uno. */
static inline void bp_plant_numeros(const bp_plantilla *t, const uint8_t *p, size_t de, size_t n, double *v) {
#if defined(__aarch64__)
    const uint8x16_t valor = vdupq_n_u8(0x0F), diez = vreinterpretq_u8_u16(vdupq_n_u16(10 + 256));
    const uint16x8_t cien = vreinterpretq_u16_u32(vdupq_n_u32(100 + 65536));
    for (size_t k = 0; k < n; k += 2) {
        const bp_plant_num *u = t->num + de + k;
        uint32x4_t m[2]; /* de cada uno, 4 grupos de 4 cifras */
        for (int j = 0; j < 2; j++) {
            const uint8x16_t c = vqtbl1q_u8(vandq_u8(vld1q_u8(p + u[j].de), valor), vld1q_u8(u[j].cifras));
            const uint16x8_t d = vpaddq_u16(vmull_u8(vget_low_u8(c), vget_low_u8(diez)), vmull_high_u8(c, diez));
            m[j] = vpaddq_u32(vmull_u16(vget_low_u16(d), vget_low_u16(cien)), vmull_high_u16(d, cien));
        }
        /* las enteras y las decimales de los dos */
        const uint32x4_t g = vmlaq_n_u32(vuzp2q_u32(m[0], m[1]), vuzp1q_u32(m[0], m[1]), 10000);
        const float64x2_t ent = vcvtq_f64_u64(vmovl_u32(vget_low_u32(vuzp1q_u32(g, g))));
        const float64x2_t dec = vcvtq_f64_u64(vmovl_u32(vget_low_u32(vuzp2q_u32(g, g))));
        const float64x2_t a = vld1q_f64(&u[0].por), b = vld1q_f64(&u[1].por);
        vst1q_f64(v + k, vdivq_f64(vfmaq_f64(dec, ent, vuzp1q_f64(a, b)), vuzp2q_f64(a, b)));
    }
#else
    if (BP_PLANT_AVX2(t->num + de, p, n, v)) return;
    for (size_t k = 0; k < n; k++) {
        const bp_plant_num *u = t->num + de + k;
        const double ent = bp_num_natural(bp_num_grupo(p + u->de, u->ne));
        const double dec = bp_num_natural(bp_num_grupo(p + u->de + u->ne + 1, u->nd));
        v[k] = (ent * u->por + dec) / u->entre;
    }
#endif
}

/* La plantilla del registro que empieza en p, detrás de op; NULL si no encaja en ninguna y hay que leerlo, y entonces
 * se aprende para el que venga. El registro acaba antes de fin, y hay 64 bytes legibles desde ahí. */
static inline const bp_plantilla *bp_plant_buscar(bp_plantillas *l, uint32_t op, const uint8_t *p, const uint8_t *fin) {
    if (p < l->desde || fin - p < BP_PLANT_LARGO || !bp_op_cierra(op)) return NULL;
    for (int k = 0; k < BP_PLANT_N; k++) {
        bp_plantilla *t = l->t[k];
        if (!bp_plant_encaja(t, p)) continue;
        for (; k > 0; k--) l->t[k] = l->t[k - 1];
        l->t[0] = t;
        if (l->credito < BP_PLANT_CREDITO) l->credito++;
        else l->salto = BP_PLANT_SALTO;
        return t;
    }
    bp_plantilla *t = l->t[BP_PLANT_N - 1]; /* la que hace más que no sirve */
    if (bp_plant_aprender(t, p)) {
        for (int k = BP_PLANT_N - 1; k > 0; k--) l->t[k] = l->t[k - 1];
        l->t[0] = t;
        l->desde = p + t->orden[t->no - 1].fin;
    }
    l->credito -= 2;
    if (l->credito < 0) {
        l->credito = 0;
        l->desde = (size_t)(fin - p) > l->salto ? p + l->salto : fin;
        if (l->salto < BP_PLANT_SALTO_MAX) l->salto *= 2;
    }
    return NULL;
}
