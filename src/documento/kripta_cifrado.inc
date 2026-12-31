/* SPDX-License-Identifier: AGPL-3.0-only */
/* Manejador de seguridad estándar (ISO 32000-2, 7.6.4) con la contraseña de usuario vacía o, si no vale, la de
 * propietario vacía (Kripta Studios, 2026): RC4 de 40 a 128 bits (/V 1 y 2), filtros de cifrado /V2 y /AESV2 (/V 4)
 * y /AESV3 (/V 5, /R 5 y 6). Primitivas en kripta_cifra.c. Solo lo incluye src/documento/bp_pdf.c.
 *
 * Al abrir, si sale la clave, el fichero entero se copia a memoria con los datos de cada flujo de objeto suelto ya
 * descifrados en su mismo sitio, y doc->data pasa a ser esa copia: el resto del motor lee los flujos como siempre.
 * Así los object streams se descifran como flujo y lo que llevan dentro ya no (7.6.2), y el flujo XRef, que nunca va
 * cifrado, se queda como está. AES acorta los datos (vector inicial y relleno): la longitud en claro de esos flujos
 * se guarda aparte y parse_dict_and_stream la usa en lugar de /Length. Las cadenas se descifran al cargar cada
 * objeto suelto (cargar_objeto), salvo las del propio diccionario de cifrado.
 *
 * Si el documento usa otro manejador o una versión que no conocemos, o no vale ninguna de las dos contraseñas
 * vacías, no se toca nada: el documento se abre como venía. */

enum { BP_CM_NADA = 0, BP_CM_RC4, BP_CM_AES };

typedef struct bp_cifra_largo_t {
    size_t off; /* comienzo de los datos del flujo en doc->data */
    size_t len; /* longitud en claro */
} bp_cifra_largo_t;

typedef struct bp_cifra {
    uint8_t clave[32];
    int n_clave;
    int v;                    /* /V: 1, 2, 4 o 5 */
    int cm_flujo, cm_cadena;  /* BP_CM_*: métodos de /StmF y /StrF */
    bool metadatos;           /* /EncryptMetadata */
    int obj_encrypt;          /* número de objeto del diccionario de cifrado; 0 si va directo en el tráiler */
    bp_cifra_largo_t *largos; /* flujos cuya longitud en claro no es /Length, por off */
    size_t n_largos;
    uint8_t *copia;           /* la copia en claro (doc->data) */
    size_t copia_len;
} bp_cifra;

/* Relleno de las contraseñas (7.6.4.3.2, algoritmo 2, paso a) */
static const uint8_t bp_cifra_relleno[32] = {
    0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08,
    0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A,
};

static void bp_cifra_liberar(bp_cifra *c) {
    if (!c) return;
    bp_vm_free(c->copia, c->copia_len);
    free(c->largos);
    free(c);
}

/* Clave de un objeto (algoritmo 1; en /V 5, la del fichero tal cual). Devuelve su longitud en bytes. */
static int bp_cifra_clave_obj(const bp_cifra *c, int cm, int num, int gen, uint8_t out[32]) {
    if (c->v == 5) {
        memcpy(out, c->clave, 32);
        return 32;
    }
    const uint8_t s[9] = {(uint8_t)num, (uint8_t)(num >> 8), (uint8_t)(num >> 16), (uint8_t)gen, (uint8_t)(gen >> 8),
                          's', 'A', 'l', 'T'};
    bp_cf_md5_ctx m;
    bp_cf_md5_ini(&m);
    bp_cf_md5_mas(&m, c->clave, (size_t)c->n_clave);
    bp_cf_md5_mas(&m, s, cm == BP_CM_AES ? 9u : 5u);
    uint8_t h[16];
    bp_cf_md5_fin(&m, h);
    int n = c->n_clave + 5 < 16 ? c->n_clave + 5 : 16;
    memcpy(out, h, (size_t)n);
    return n;
}

/* Descifra d[0..n) en su sitio con la clave del objeto; devuelve la longitud en claro, que en AES queda al principio
 * de d. AES: los 16 primeros bytes son el vector inicial; un último bloque incompleto se descarta y el relleno
 * PKCS#7 se quita solo si es válido. */
static size_t bp_cifra_datos(int cm, const uint8_t *k, int nk, uint8_t *d, size_t n) {
    if (cm == BP_CM_RC4) {
        bp_cf_rc4(k, (size_t)nk, d, n);
        return n;
    }
    if (cm != BP_CM_AES) return n;
    bp_cf_aes a;
    if (n < 32 || !bp_cf_aes_clave(&a, k, (size_t)nk)) return 0;
    uint8_t iv[16];
    memcpy(iv, d, 16);
    size_t m = (n - 16) & ~(size_t)15;
    bp_cf_aes_cbc_descifra(&a, iv, d + 16, m);
    memmove(d, d + 16, m);
    uint8_t p = d[m - 1];
    if (p >= 1 && p <= 16) {
        size_t i = 1;
        while (i < p && d[m - 1 - i] == p) i++;
        if (i == p) m -= p;
    }
    return m;
}

static int bp_cifra_cmp_largo(const void *a, const void *b) {
    size_t x = ((const bp_cifra_largo_t *)a)->off, y = ((const bp_cifra_largo_t *)b)->off;
    return (x > y) - (x < y);
}

static void bp_cifra_largo(const bp_cifra *c, size_t data_off, size_t *len) {
    size_t lo = 0, hi = c->n_largos;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (c->largos[mid].off < data_off) lo = mid + 1;
        else hi = mid;
    }
    if (lo < c->n_largos && c->largos[lo].off == data_off && c->largos[lo].len < *len) *len = c->largos[lo].len;
}

typedef struct bp_cifra_obj {
    const bp_cifra *c;
    int num, gen;
    uint8_t k[32];
    int nk; /* 0: aún sin calcular */
} bp_cifra_obj;

static void bp_cifra_cadenas_rec(bp_cifra_obj *o, bp_val *v, int depth) {
    if (!v || depth > 64) return;
    if (v->type == BP_VAL_STR) {
        uint8_t *s = (uint8_t *)(uintptr_t)v->u.str.s;
        if (!s) return;
        if (!o->nk) o->nk = bp_cifra_clave_obj(o->c, o->c->cm_cadena, o->num, o->gen, o->k);
        size_t n = bp_cifra_datos(o->c->cm_cadena, o->k, o->nk, s, v->u.str.len);
        s[n] = '\0';
        v->u.str.len = n;
    } else if (v->type == BP_VAL_ARRAY) {
        for (int i = 0; i < v->u.arr.len; i++) bp_cifra_cadenas_rec(o, v->u.arr.items[i], depth + 1);
    } else if (v->type == BP_VAL_DICT) {
        for (int i = 0; i < v->u.dict.len; i++) bp_cifra_cadenas_rec(o, v->u.dict.kvs[i].val, depth + 1);
    } else if (v->type == BP_VAL_STREAM) {
        bp_cifra_cadenas_rec(o, v->u.stream.dict, depth + 1);
    }
}

static void bp_cifra_cadenas(const bp_cifra *c, bp_val *v, int num, int gen) {
    if (c->cm_cadena == BP_CM_NADA || num == c->obj_encrypt) return;
    bp_cifra_obj o = {.c = c, .num = num, .gen = gen};
    bp_cifra_cadenas_rec(&o, v, 0);
}

/* Diccionario del filtro de cifrado con ese nombre en /CF, o NULL. */
static const bp_val *bp_cifra_filtro(bp_doc *doc, bp_arena *ar, const bp_val *enc, const bp_val *nombre) {
    if (!nombre || nombre->type != BP_VAL_NAME) return NULL;
    const bp_val *cf = bp_dict_get_resolved(doc, ar, enc, "CF");
    const bp_val *f = (cf && cf->type == BP_VAL_DICT) ? bp_dict_get_resolved(doc, ar, cf, nombre->u.str.s) : NULL;
    return (f && f->type == BP_VAL_DICT) ? f : NULL;
}

/* Método de un filtro de cifrado por su nombre (7.6.6); -1 si no lo conocemos. */
static int bp_cifra_metodo(bp_doc *doc, bp_arena *ar, const bp_val *enc, int v, const bp_val *nombre) {
    if (v < 4) return BP_CM_RC4;
    if (!nombre || bp_val_is_name(nombre, "Identity")) return BP_CM_NADA;
    const bp_val *f = bp_cifra_filtro(doc, ar, enc, nombre);
    if (!f) return -1;
    const bp_val *cfm = bp_dict_get_resolved(doc, ar, f, "CFM");
    if (!cfm || bp_val_is_name(cfm, "None")) return BP_CM_NADA;
    if (v == 4 && bp_val_is_name(cfm, "V2")) return BP_CM_RC4;
    if (v == 4 && bp_val_is_name(cfm, "AESV2")) return BP_CM_AES;
    if (v == 5 && bp_val_is_name(cfm, "AESV3")) return BP_CM_AES;
    return -1;
}

/* Algoritmo 2: clave del fichero a partir de la contraseña de usuario ya rellenada a 32 bytes (/R 2 a 4). */
static void bp_cifra_alg2(const uint8_t pw[32], const uint8_t o[32], uint32_t p, const uint8_t *id, size_t n_id,
                          int r, bool metadatos, int n, uint8_t clave[16]) {
    static const uint8_t sin_meta[4] = {0xff, 0xff, 0xff, 0xff};
    const uint8_t pb[4] = {(uint8_t)p, (uint8_t)(p >> 8), (uint8_t)(p >> 16), (uint8_t)(p >> 24)};
    bp_cf_md5_ctx m;
    bp_cf_md5_ini(&m);
    bp_cf_md5_mas(&m, pw, 32);
    bp_cf_md5_mas(&m, o, 32);
    bp_cf_md5_mas(&m, pb, 4);
    bp_cf_md5_mas(&m, id, n_id);
    if (r >= 4 && !metadatos) bp_cf_md5_mas(&m, sin_meta, 4);
    uint8_t h[16];
    bp_cf_md5_fin(&m, h);
    if (r >= 3) {
        for (int i = 0; i < 50; i++) bp_cf_md5(h, (size_t)n, h);
    }
    memcpy(clave, h, (size_t)n);
}

/* RC4 de x[0..nx) con la clave dada (/R 2) o con las 20 variantes clave XOR i (/R 3 y 4), en orden creciente o
 * decreciente de i (algoritmos 5 y 7). */
static void bp_cifra_rc4_veces(const uint8_t *clave, int n, int r, bool decreciente, uint8_t *x, size_t nx) {
    if (r == 2) {
        bp_cf_rc4(clave, (size_t)n, x, nx);
        return;
    }
    for (int j = 0; j < 20; j++) {
        int i = decreciente ? 19 - j : j;
        uint8_t k[16];
        for (int b = 0; b < n; b++) k[b] = (uint8_t)(clave[b] ^ i);
        bp_cf_rc4(k, (size_t)n, x, nx);
    }
}

/* Algoritmos 4 y 5: ¿es clave la del fichero, según /U? */
static bool bp_cifra_usuario_ok(const uint8_t *clave, int n, int r, const uint8_t u[32], const uint8_t *id,
                                size_t n_id) {
    uint8_t x[32];
    if (r == 2) {
        memcpy(x, bp_cifra_relleno, 32);
        bp_cifra_rc4_veces(clave, n, r, false, x, 32);
        return memcmp(x, u, 32) == 0;
    }
    bp_cf_md5_ctx m;
    bp_cf_md5_ini(&m);
    bp_cf_md5_mas(&m, bp_cifra_relleno, 32);
    bp_cf_md5_mas(&m, id, n_id);
    bp_cf_md5_fin(&m, x);
    bp_cifra_rc4_veces(clave, n, r, false, x, 16);
    return memcmp(x, u, 16) == 0;
}

/* Algoritmo 2.B con la contraseña vacía (/R 6): hash de sal (8 bytes) y, para el propietario, /U (48 bytes). Cada
 * ronda cifra 64 copias de K (+ /U) con AES-128 en CBC y resume el resultado con SHA-256, 384 o 512 según la suma de
 * sus 16 primeros bytes módulo 3; se para tras 64 rondas en cuanto el último byte no pasa de rondas - 32, así que
 * como mucho en la ronda 288. */
static void bp_cifra_hash_r6(const uint8_t sal[8], const uint8_t *u48, uint8_t out[32]) {
    size_t n_u = u48 ? 48u : 0u;
    uint8_t ini[8 + 48];
    memcpy(ini, sal, 8);
    if (u48) memcpy(ini + 8, u48, 48);
    uint8_t k[64];
    size_t nk = 32;
    bp_cf_sha256(ini, 8 + n_u, k);
    uint8_t e[64 * (64 + 48)];
    for (int ronda = 1;; ronda++) {
        size_t l = nk + n_u, ne = 64 * l;
        for (int i = 0; i < 64; i++) {
            memcpy(e + (size_t)i * l, k, nk);
            if (u48) memcpy(e + (size_t)i * l + nk, u48, 48);
        }
        bp_cf_aes a;
        (void)bp_cf_aes_clave(&a, k, 16);
        bp_cf_aes_cbc_cifra(&a, k + 16, e, ne);
        unsigned suma = 0;
        for (int i = 0; i < 16; i++) suma += e[i];
        switch (suma % 3u) {
        case 0: bp_cf_sha256(e, ne, k); nk = 32; break;
        case 1: bp_cf_sha384(e, ne, k); nk = 48; break;
        default: bp_cf_sha512(e, ne, k); nk = 64; break;
        }
        if (ronda >= 64 && (int)e[ne - 1] <= ronda - 32) break;
    }
    memcpy(out, k, 32);
}

static void bp_cifra_hash_r56(int r, const uint8_t sal[8], const uint8_t *u48, uint8_t out[32]) {
    if (r == 6) {
        bp_cifra_hash_r6(sal, u48, out);
        return;
    }
    uint8_t ini[8 + 48];
    memcpy(ini, sal, 8);
    if (u48) memcpy(ini + 8, u48, 48);
    bp_cf_sha256(ini, u48 ? 56u : 8u, out);
}

/* /R 5 y 6 (algoritmos 2.A, 11 y 12): clave del fichero con la contraseña de usuario vacía o, si no, la de
 * propietario vacía. */
static bool bp_cifra_clave_r56(int r, const bp_val *o, const bp_val *u, const bp_val *oe, const bp_val *ue,
                               uint8_t clave[32]) {
    const uint8_t *uu = (const uint8_t *)u->u.str.s, *oo = (const uint8_t *)o->u.str.s;
    uint8_t h[32];
    const uint8_t *e = NULL;
    bp_cifra_hash_r56(r, uu + 32, NULL, h);
    if (memcmp(h, uu, 32) == 0 && ue->u.str.len >= 32) {
        bp_cifra_hash_r56(r, uu + 40, NULL, h);
        e = (const uint8_t *)ue->u.str.s;
    } else {
        bp_cifra_hash_r56(r, oo + 32, uu, h);
        if (memcmp(h, oo, 32) != 0 || oe->u.str.len < 32) return false;
        bp_cifra_hash_r56(r, oo + 40, uu, h);
        e = (const uint8_t *)oe->u.str.s;
    }
    static const uint8_t iv0[16] = {0};
    bp_cf_aes a;
    (void)bp_cf_aes_clave(&a, h, 32);
    memcpy(clave, e, 32);
    bp_cf_aes_cbc_descifra(&a, iv0, clave, 32);
    return true;
}

static bool bp_es_cadena(const bp_val *v, size_t min) { return v && v->type == BP_VAL_STR && v->u.str.len >= min; }

/* Lee el diccionario de cifrado y saca la clave del fichero. */
static bool bp_cifra_clave(bp_doc *doc, bp_arena *ar, const bp_val *enc, const bp_val *id, bp_cifra *c) {
    if (!bp_val_is_name(bp_dict_get_resolved(doc, ar, enc, "Filter"), "Standard")) return false;
    int64_t v = bp_val_int(bp_dict_get_resolved(doc, ar, enc, "V"), 0);
    int64_t r = bp_val_int(bp_dict_get_resolved(doc, ar, enc, "R"), 0);
    if (!((v == 1 || v == 2) && r >= 2 && r <= 3) && !(v == 4 && r == 4) && !(v == 5 && (r == 5 || r == 6))) {
        return false;
    }
    c->v = (int)v;
    const bp_val *em = bp_dict_get_resolved(doc, ar, enc, "EncryptMetadata");
    c->metadatos = !(v >= 4 && em && em->type == BP_VAL_BOOL && !em->u.b);
    const bp_val *stmf = bp_dict_get_resolved(doc, ar, enc, "StmF");
    int sf = bp_cifra_metodo(doc, ar, enc, c->v, stmf);
    int ss = bp_cifra_metodo(doc, ar, enc, c->v, bp_dict_get_resolved(doc, ar, enc, "StrF"));
    if (sf < 0 || ss < 0) return false;
    c->cm_flujo = sf;
    c->cm_cadena = ss;

    const bp_val *o = bp_dict_get_resolved(doc, ar, enc, "O");
    const bp_val *u = bp_dict_get_resolved(doc, ar, enc, "U");
    if (v == 5) {
        const bp_val *oe = bp_dict_get_resolved(doc, ar, enc, "OE");
        const bp_val *ue = bp_dict_get_resolved(doc, ar, enc, "UE");
        if (!bp_es_cadena(o, 48) || !bp_es_cadena(u, 48) || !bp_es_cadena(oe, 0) || !bp_es_cadena(ue, 0)) {
            return false;
        }
        c->n_clave = 32;
        return bp_cifra_clave_r56((int)r, o, u, oe, ue, c->clave);
    }
    if (!bp_es_cadena(o, 32) || !bp_es_cadena(u, 32)) return false;

    /* En /V 4 manda la /Length del filtro de /StmF, que algunos escriben en bytes. */
    const bp_val *f = (v == 4) ? bp_cifra_filtro(doc, ar, enc, stmf) : NULL;
    int64_t bits = f ? bp_val_int(bp_dict_get_resolved(doc, ar, f, "Length"), 0) : 0;
    if (bits > 0 && bits < 40) bits *= 8;
    if (bits < 40 || bits > 128 || bits % 8 != 0) bits = bp_val_int(bp_dict_get_resolved(doc, ar, enc, "Length"), 0);
    if (bits < 40 || bits > 128 || bits % 8 != 0) bits = (v == 4) ? 128 : 40;
    if (v == 1 || r == 2) bits = 40;
    if (sf == BP_CM_AES || ss == BP_CM_AES) bits = 128;
    c->n_clave = (int)(bits / 8);
    uint32_t p = (uint32_t)bp_val_int(bp_dict_get_resolved(doc, ar, enc, "P"), 0);
    const uint8_t *idb = (const uint8_t *)(id ? id->u.str.s : "");
    size_t n_id = id ? id->u.str.len : 0;
    const uint8_t *oo = (const uint8_t *)o->u.str.s, *uu = (const uint8_t *)u->u.str.s;

    bp_cifra_alg2(bp_cifra_relleno, oo, p, idb, n_id, (int)r, c->metadatos, c->n_clave, c->clave);
    if (bp_cifra_usuario_ok(c->clave, c->n_clave, (int)r, uu, idb, n_id)) return true;

    /* Algoritmo 7: la contraseña de propietario vacía da, descifrando /O, la de usuario. */
    uint8_t h[16], pw[32];
    bp_cf_md5(bp_cifra_relleno, 32, h);
    if (r >= 3) {
        for (int i = 0; i < 50; i++) bp_cf_md5(h, 16, h);
    }
    memcpy(pw, oo, 32);
    bp_cifra_rc4_veces(h, c->n_clave, (int)r, true, pw, 32);
    bp_cifra_alg2(pw, oo, p, idb, n_id, (int)r, c->metadatos, c->n_clave, c->clave);
    return bp_cifra_usuario_ok(c->clave, c->n_clave, (int)r, uu, idb, n_id);
}

/* Método con que va cifrado un flujo: el de /StmF, ninguno para el flujo XRef ni para los metadatos si
 * /EncryptMetadata es false, o el del filtro /Crypt si es el primero de /Filter (7.4.10). */
static int bp_cifra_metodo_flujo(bp_doc *doc, bp_arena *ar, const bp_val *enc, const bp_cifra *c,
                                 const bp_val *dict) {
    const bp_val *tipo = bp_dict_get_resolved(doc, ar, dict, "Type");
    if (bp_val_is_name(tipo, "XRef")) return BP_CM_NADA;
    if (!c->metadatos && bp_val_is_name(tipo, "Metadata")) return BP_CM_NADA;
    const bp_val *f = bp_dict_get_resolved(doc, ar, dict, "Filter");
    const bp_val *dp = bp_dict_get_resolved(doc, ar, dict, "DecodeParms");
    if (f && f->type == BP_VAL_ARRAY) {
        f = f->u.arr.len > 0 ? bp_resolve(doc, ar, f->u.arr.items[0]) : NULL;
        dp = (dp && dp->type == BP_VAL_ARRAY) ? (dp->u.arr.len > 0 ? bp_resolve(doc, ar, dp->u.arr.items[0]) : NULL)
                                              : dp;
    }
    if (!bp_val_is_name(f, "Crypt") || c->v < 4) return c->cm_flujo;
    const bp_val *nombre = (dp && dp->type == BP_VAL_DICT) ? bp_dict_get_resolved(doc, ar, dp, "Name") : NULL;
    int cm = bp_cifra_metodo(doc, ar, enc, c->v, nombre);
    return cm < 0 ? BP_CM_NADA : cm;
}

/* Un flujo por descifrar. */
typedef struct bp_cifra_flujo {
    size_t off, n, m; /* sus datos y, al acabar, su longitud en claro */
    size_t turno;     /* en el orden de la tabla de objetos */
    int cm, num, gen;
} bp_cifra_flujo;

typedef struct bp_cifra_faena {
    const bp_cifra *c;
    const uint8_t *de; /* el fichero */
    bp_cifra_flujo *f;
    size_t n, sig;
} bp_cifra_faena;

static void bp_cifra_un_flujo(const bp_cifra *c, bp_cifra_flujo *f) {
    uint8_t k[32];
    const int nk = bp_cifra_clave_obj(c, f->cm, f->num, f->gen, k);
    f->m = bp_cifra_datos(f->cm, k, nk, c->copia + f->off, f->n);
    memset(c->copia + f->off + f->m, 0, f->n - f->m);
}

enum { BP_CIFRA_BANDA = 1 << 19, BP_CIFRA_MIN = 1 << 16 }; /* lo que copia cada tarea; con menos de MIN no compensan los hilos */

static void bp_cifra_copia_banda(void *arg, int k) {
    const bp_cifra_faena *t = (const bp_cifra_faena *)arg;
    const size_t de = (size_t)k * BP_CIFRA_BANDA, hay = t->c->copia_len - de;
    memcpy(t->c->copia + de, t->de + de, hay < BP_CIFRA_BANDA ? hay : BP_CIFRA_BANDA);
}

static void bp_cifra_hilo(void *arg, int sin_uso) {
    (void)sin_uso;
    bp_cifra_faena *t = (bp_cifra_faena *)arg;
    for (size_t i; (i = __atomic_fetch_add(&t->sig, 1, __ATOMIC_RELAXED)) < t->n;) bp_cifra_un_flujo(t->c, &t->f[i]);
}

static int bp_cifra_cmp_sitio(const void *a, const void *b) {
    const bp_cifra_flujo *x = (const bp_cifra_flujo *)a, *y = (const bp_cifra_flujo *)b;
    return x->off != y->off ? (x->off > y->off) - (x->off < y->off) : (x->turno > y->turno) - (x->turno < y->turno);
}

static int bp_cifra_cmp_turno(const void *a, const void *b) {
    const size_t x = ((const bp_cifra_flujo *)a)->turno, y = ((const bp_cifra_flujo *)b)->turno;
    return (x > y) - (x < y);
}

/* Descifra en la copia los n flujos, cada uno en su sitio: entre hilos, y en el orden de la tabla si dos se pisan, que solo pasa
 * en un PDF roto y ahí el orden se nota. Apunta las longitudes que cambian. */
static bool bp_cifra_flujos(const bp_doc *doc, bp_cifra *c, bp_cifra_flujo *f, size_t n) {
    size_t total = 0, cambian = 0;
    bool aparte = true;
    qsort(f, n, sizeof(*f), bp_cifra_cmp_sitio);
    for (size_t i = 0; i < n; i++) {
        total += f[i].n;
        if (i + 1 < n && f[i].n > f[i + 1].off - f[i].off) aparte = false;
    }
    if (!aparte) qsort(f, n, sizeof(*f), bp_cifra_cmp_turno);
    bp_cifra_faena t = {.c = c, .f = f, .n = n};
    int hilos = aparte && total >= BP_CIFRA_MIN ? doc->num_threads : 1;
    if ((size_t)hilos > n) hilos = (int)n;
    if (hilos > 1) bp_p_repartir(bp_cifra_hilo, &t, hilos, hilos);
    else bp_cifra_hilo(&t, 0);
    for (size_t i = 0; i < n; i++) cambian += f[i].m != f[i].n;
    if (!cambian) return true;
    c->largos = (bp_cifra_largo_t *)malloc(cambian * sizeof(*c->largos));
    if (!c->largos) return false;
    for (size_t i = 0; i < n; i++)
        if (f[i].m != f[i].n) c->largos[c->n_largos++] = (bp_cifra_largo_t){f[i].off, f[i].m};
    qsort(c->largos, c->n_largos, sizeof(*c->largos), bp_cifra_cmp_largo);
    return true;
}

/* Copia el fichero con los flujos de todos los objetos sueltos ya descifrados en su sitio. */
static bool bp_cifra_copiar(bp_doc *doc, const bp_val *enc, bp_cifra *c) {
    const uint8_t *buf = doc->data;
    size_t len = doc->data_len;
    uint8_t *cp = (uint8_t *)bp_vm_alloc(len);
    if (!cp) return false;
    c->copia = cp;
    c->copia_len = len;
    bp_cifra_faena copia = {.c = c, .de = buf};
    const size_t bandas = (len + BP_CIFRA_BANDA - 1) / BP_CIFRA_BANDA;
    if (bandas > 1 && bandas <= INT_MAX) bp_p_repartir(bp_cifra_copia_banda, &copia, (int)bandas, doc->num_threads);
    else memcpy(cp, buf, len);
    size_t cap = 0, n_flujos = 0;
    bp_cifra_flujo *flujos = NULL;
    uint8_t *ajenos = NULL; /* un bit por posición del fichero: las de los ya descifrados cuya cabecera lleva otro número */
    for (int num = 1; num < doc->xref_cap; num++) {
        bp_xref_entry e = bp_xref_get(doc, num);
        if (BP_XREF_TYPE(e) != 1) continue;
        size_t pos = (size_t)BP_XREF_HIGH(e);
        int64_t onum = 0, ogen = 0;
        if (pos >= len) continue;
        skip_ws_comments(buf, len, &pos);
        const size_t cab = pos;
        if (!parse_uint_token(buf, len, &pos, &onum)) continue;
        if (onum != num) { /* un flujo no se descifra dos veces: ni por su propia entrada y esta, ni por dos como esta */
            const bp_xref_entry suya = onum > 0 && onum < doc->xref_cap ? bp_xref_get(doc, (int)onum) : e;
            size_t p = BP_XREF_TYPE(suya) == 1 ? (size_t)BP_XREF_HIGH(suya) : len;
            if (p < len) skip_ws_comments(buf, len, &p);
            if (onum > 0 && onum < doc->xref_cap && p == cab) continue;
            if (!ajenos && !(ajenos = (uint8_t *)calloc(len / 8u + 1u, 1))) {
                free(flujos);
                return false;
            }
            if (ajenos[cab / 8u] & (1u << (cab % 8u))) continue;
            ajenos[cab / 8u] |= (uint8_t)(1u << (cab % 8u));
        }
        skip_ws_comments(buf, len, &pos);
        if (!parse_uint_token(buf, len, &pos, &ogen)) continue;
        skip_ws_comments(buf, len, &pos);
        if (pos + 3 > len || memcmp(buf + pos, "obj", 3) != 0) continue;
        pos += 3;
        bp_arena t;
        bp_arena_init(&t, 4096);
        const bp_val *v = parse_obj_depth(doc, &t, buf, len, &pos, 0, num);
        int cm = (v && v->type == BP_VAL_STREAM) ? bp_cifra_metodo_flujo(doc, &t, enc, c, v->u.stream.dict)
                                                 : BP_CM_NADA;
        if (cm != BP_CM_NADA) {
            if (n_flujos == cap) {
                const size_t nc = cap ? cap * 2 : 64;
                bp_cifra_flujo *nf = (bp_cifra_flujo *)realloc(flujos, nc * sizeof(*nf));
                if (!nf) {
                    bp_arena_free(&t);
                    free(ajenos);
                    free(flujos);
                    return false;
                }
                flujos = nf;
                cap = nc;
            }
            flujos[n_flujos] = (bp_cifra_flujo){.off = v->u.stream.data_off, .n = v->u.stream.data_len, .turno = n_flujos,
                                                .cm = cm, .num = num, .gen = (int)ogen};
            n_flujos++;
        }
        bp_arena_free(&t);
    }
    free(ajenos);
    const bool bien = !n_flujos || bp_cifra_flujos(doc, c, flujos, n_flujos);
    free(flujos);
    return bien;
}

/* Tras load_xref: si el documento va cifrado y sabemos abrirlo, pasa a leerse de la copia en claro. */
static void bp_cifra_abrir(bp_doc *doc) {
    if (!doc->cifra_tr || doc->cifra_tr > doc->data_len) return;
    bp_trozos_todo(doc->data);
    bp_arena ar;
    bp_arena_init(&ar, 4096);
    size_t pos = doc->cifra_tr - 1;
    const bp_val *tr = bp_parse_obj_at(doc, &ar, doc->data, doc->data_len, &pos);
    if (tr && tr->type == BP_VAL_STREAM) tr = tr->u.stream.dict;
    const bp_val *er = (tr && tr->type == BP_VAL_DICT) ? bp_dict_get(tr, "Encrypt") : NULL;
    const bp_val *enc = bp_resolve(doc, &ar, (bp_val *)(uintptr_t)er);
    const bp_val *ids = tr ? bp_dict_get_resolved(doc, &ar, tr, "ID") : NULL;
    const bp_val *id = (ids && ids->type == BP_VAL_ARRAY && ids->u.arr.len > 0)
                           ? bp_resolve(doc, &ar, ids->u.arr.items[0]) : NULL;
    if (id && id->type != BP_VAL_STR) id = NULL;
    bp_cifra *c = (bp_cifra *)calloc(1, sizeof(bp_cifra));
    if (c && enc && enc->type == BP_VAL_DICT && bp_cifra_clave(doc, &ar, enc, id, c) && bp_cifra_copiar(doc, enc, c)) {
        c->obj_encrypt = (er->type == BP_VAL_REF) ? er->u.ref.num : 0;
        bp_soltar_fichero(doc);
        doc->data = c->copia;
        doc->cifra = c;
        /* lo leído hasta aquí de un object stream venía cifrado */
        for (int i = 0; i < BP_OBJSTM_CACHE_SLOTS; i++) free_objstm_slot(&doc->objstm_cache[i]);
        objstm_olvidar_nulos(doc);
    } else {
        bp_cifra_liberar(c);
    }
    bp_arena_free(&ar);
}
