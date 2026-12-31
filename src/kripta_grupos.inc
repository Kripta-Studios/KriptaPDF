/* SPDX-License-Identifier: AGPL-3.0-only */
/* Grupos de transparencia no aislados y knockout (ISO 32000-1, 11.4). Kripta Studios, 2026-12-22.
 * Incluido por bp_render.c antes del intérprete de contenido; bp_render_form_xobject_ex llama a bp_grupo_modo y,
 * si el grupo lo pide, a bp_grupo_pintar en lugar de su camino de siempre (que trata todo formulario como un grupo
 * aislado y sin knockout).
 *
 * No aislado (/I false, el valor por omisión). El grupo empieza con el fondo que tiene debajo (11.4.5): sus
 * objetos se funden con él. Al acabar se quita la contribución del fondo (11.4.8):
 *     C = Cn + (Cn - C0) * (a0 / ag - a0),   alfa = ag,
 * con (C0, a0) el fondo, Cn el color al final y ag la unión de los alfas de los objetos, que es el alfa que daría
 * el mismo contenido pintado aislado: los modos de fusión no cambian el alfa. El resultado se compone después
 * como siempre (con el alfa, la máscara y el modo de fusión del Do). Si ningún objeto del grupo usa un modo de
 * fusión que no sea Normal, aislado y no aislado dan lo mismo (la composición Normal es asociativa): esos grupos,
 * casi todos los de los documentos corrientes, siguen por el camino de siempre (bp_grupo_funde lo decide mirando
 * los /BM de los recursos).
 *
 * Knockout (/K true, 11.4.6). Cada objeto se compone contra el fondo inicial del grupo, no contra los anteriores,
 * y sustituye a lo que había en proporción a su forma fs:
 *     R = (1 - fs) * R + fs * K,   K = el objeto, con su opacidad q y su modo de fusión, sobre el fondo inicial
 * (en premultiplicado), y alfa del grupo ag = (1 - fs) * ag + fs * q. El intérprete (bp_exec_content_stream_impl)
 * pinta cada objeto en una superficie aparte con alfa 1, Normal y sin máscara suave: su alfa es la forma (la
 * cobertura con el recorte) salvo con una máscara suave propia de la imagen. El alfa constante (/ca o /CA) y la
 * máscara suave son opacidad q, o forma si /AIS es true (11.6.4). Un formulario tiene la suya: su fondo es el inicial del
 * knockout (bp_ko_debajo), y si dentro lleva alfas, máscaras o imágenes con alfa, su forma se pinta aparte (bp_ko_silueta_empezar) y su
 * alfa partido por ella es opacidad. Lo mismo con una celda de mosaico (11.6.7) o un glifo Type 3. Relleno y trazo a la vez
 * (B, o texto con Tr 2 y 6) son un solo objeto en el que el trazo sustituye al relleno (11.7.4.4): con opacidades distintas
 * se componen uno detrás de otro, cada uno con su constante
 * (bp_ko_relleno_trazo).
 *
 * Coste: estos grupos se dibujan a la resolución del destino, sin caché, y el knockout recorre el grupo una vez
 * por objeto. Cada pasada por el contenido (sus píxeles más sus bytes) y cada objeto del knockout (bp_ko_coste) se
 * descuentan de un presupuesto por página (bp_grupos_pagina); si se acaba, o si sus superficies pasan de la
 * cuarta parte de la memoria del documento, el grupo sigue por el camino de siempre. Donde los knockouts llevan la forma de lo de dentro no se
 * acaba: antes del primero se ha contado que cabe todo lo de la página (kripta_grupos_cota.inc). Como en los demás se puede acabar, la textura de un
 * formulario que gasta presupuesto solo vale para la página que la dibujó (bp_form_cache_entry.pagina): en otra puede
 * quedar más, o menos, y la imagen dependería de qué páginas se hayan visto antes. */

#define BP_GRUPO_PINTURA_PAGINA 16
#define BP_GRUPO_PINTURA_MIN (1LL << 22)
#define BP_GRUPO_MAX_RECURSOS 4096
#define BP_GRUPO_MAX_RECURSOS_SIN 512 /* de un formulario sin /Group */
#define BP_GRUPO_MAX_HEREDADOS 512    /* /ExtGState heredados que se miran en cada Do */
#define BP_GRUPO_GS_BYTES 512         /* de los nombres que pone con gs un formulario que hereda sus recursos */
#define BP_GRUPO_MAX_PROF 16
#define BP_KO_RECURSOS 32          /* los que se miran cada vez que se pinta un formulario en un knockout, por si su alfa ya es su forma */
#define BP_PATRON_MAX_RECURSOS 128 /* de una celda de patrón, con los de lo que lleva dentro */

/* Intervalos que pueden marcar los rellenos muy densos de una página con más líneas por fila que las de siempre (ku_lineas). La prueba lo
 * cambia; el motor, nunca. */
static double bp_densos_pagina = 17179869184.0;

/* Presupuesto de la página de wpx x hpx píxeles: BP_GRUPO_PINTURA_PAGINA veces sus píxeles, al menos
 * BP_GRUPO_PINTURA_MIN. */
static void bp_grupos_pagina(bp_doc *doc, int pagina, int wpx, int hpx) {
    bp_cota_pagina = (struct bp_cota_de){.doc = doc, .pagina = pagina};
    int64_t tope = (int64_t)wpx * (int64_t)hpx * BP_GRUPO_PINTURA_PAGINA;
    bp_cupo.tope = tope > BP_GRUPO_PINTURA_MIN ? tope : BP_GRUPO_PINTURA_MIN;
    bp_cupo.grupos = bp_cupo.heredados = bp_cupo.formas = 0;
    tope = (int64_t)wpx * (int64_t)hpx * BP_SMASK_PAGINAS;
    bp_cupo.smask_tope = tope > BP_SMASK_PINTURA_MIN ? tope : BP_SMASK_PINTURA_MIN;
    bp_cupo.smask = 0;
    bp_cupo.guiones = 0.0;
    bp_cupo.densos = bp_densos_pagina;
    do bp_cupo.pagina = __atomic_add_fetch(&doc->grupos_pagina, 1u, __ATOMIC_RELAXED);
    while (bp_cupo.pagina == 0u);
}

/* Descuenta n unidades de trabajo de la página, de cuenta (bp_cupo.grupos o bp_cupo.heredados); false si ya no quedan. Si ya se ha contado que
 * cabe todo lo de la página (bp_cota_formas), siempre quedan. */
static bool bp_grupos_cobrar_de(int64_t *cuenta, size_t n) {
    bp_cupo.usos++;
    return (*cuenta += (int64_t)n) <= bp_cupo.tope || bp_cota_formas();
}

static bool bp_grupos_cobrar(size_t n) { return bp_grupos_cobrar_de(&bp_cupo.grupos, n); }
/* Lo mismo, pero si no cabe no se queda cobrado: quien lo pide lo pinta de otra manera, y el resto es para los grupos. */
static bool bp_grupos_cobrar_si_cabe(size_t n) {
    bp_cupo.usos++;
    if (bp_cupo.grupos + (int64_t)n > bp_cupo.tope) return false;
    bp_cupo.grupos += (int64_t)n;
    return true;
}

/* El /Group de un formulario, si es de transparencia; si no, NULL. */
static bp_val *bp_grupo_dic(bp_doc *doc, bp_arena *arena, const bp_val *fdict) {
    bp_val *g = bp_dict_get_resolved(doc, arena, fdict, "Group");
    return g && g->type == BP_VAL_DICT && bp_val_is_name(bp_dict_get_resolved(doc, arena, g, "S"), "Transparency") ? g : NULL;
}

/* ¿Pide /BM un modo de fusión que no sea Normal? Con una lista, cualquier entrada que no sea Normal o Compatible
 * cuenta (sin resolverla). */
static bool bp_grupo_bm_funde(const bp_val *bm) {
    if (!bm) return false;
    if (bm->type == BP_VAL_NAME) return bp_parse_blend_mode(bm) != BP_BM_NORMAL;
    if (bm->type != BP_VAL_ARRAY) return false;
    for (int i = 0; i < bm->u.arr.len; i++) {
        const bp_val *it = bm->u.arr.items[i];
        if (!it || !(bp_val_is_name(it, "Normal") || bp_val_is_name(it, "Compatible"))) return true;
    }
    return false;
}

/* ¿Es el formulario de diccionario fdict un grupo de transparencia aislado? */
static bool bp_grupo_aislado(bp_doc *doc, bp_arena *arena, const bp_val *fdict) {
    const bp_val *g = bp_dict_get_resolved(doc, arena, fdict, "Group");
    if (!g || g->type != BP_VAL_DICT || !bp_val_is_name(bp_dict_get_resolved(doc, arena, g, "S"), "Transparency")) return false;
    const bp_val *vi = bp_dict_get_resolved(doc, arena, g, "I");
    return vi && vi->type == BP_VAL_BOOL && vi->u.b;
}

/* Las tablas por número de objeto (doc->grupo_memo, grupo_hojas y grupo_gs), con elementos de tam bytes, se crean la primera
 * vez; NULL sin memoria. */
static void *bp_grupo_tabla(bp_doc *doc, void **tabla, int *n, size_t tam) {
    if (bp_leyendo_propia()) return NULL; /* como sin memoria: se mira otra vez, sin lo que hayan dejado otras páginas */
    void *m = __atomic_load_n(tabla, __ATOMIC_ACQUIRE);
    if (m || doc->xref_cap <= 0) return m;
    pthread_mutex_lock(&doc->cache_mu);
    m = *tabla;
    if (!m) {
        m = calloc((size_t)doc->xref_cap, tam);
        *n = m ? doc->xref_cap : 0;
        __atomic_store_n(tabla, m, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&doc->cache_mu);
    return m;
}

/* ¿Puede algún objeto pintado con los recursos res fundirse con un modo que no sea Normal? Mira los /BM de sus
 * ExtGState y, por debajo, los recursos de los formularios, los patrones y las fuentes Type3. Si se acaban la
 * profundidad o el presupuesto de objetos, responde que sí: el camino de los grupos no aislados vale siempre. Con pagina
 * no entra en los grupos aislados, que se pintan aparte: lo que se funde dentro no ve la página; y de cada patrón mira lo
 * que dice bp_patron_funde, hasta los *patrones que se citen en toda la página: los demás se dan por aislados.
 * Unos recursos que se citan a sí mismos se miran hasta BP_GRUPO_MAX_PROF, y no se ha mirado todo.
 * Los recursos que ni funden ni llevan otros debajo se recuerdan por objeto y clase (doc->grupo_hojas, un bit por clase)
 * para no volver a leerlos: hay documentos con cientos de formularios que citan todos la misma lista. Gastan el mismo
 * presupuesto, así que la respuesta es la misma. */
static bool bp_patron_citado(bp_doc *doc, bp_val *v);
static bool bp_grupo_funde(bp_doc *doc, bp_arena *arena, const bp_val *res, int *presupuesto, int prof, int *patrones) {
    if (!res || res->type != BP_VAL_DICT) return false;
    if (prof > BP_GRUPO_MAX_PROF) {
        *presupuesto = -1; /* no se ha mirado todo */
        return true;
    }
    static const char *const claves[] = {"ExtGState", "XObject", "Pattern", "Font"};
    for (int c = 0; c < 4; c++) {
        if (patrones && c == 2 && *patrones <= 0) continue;
        bp_val *d = bp_dict_get_resolved(doc, arena, res, claves[c]);
        if (!d || d->type != BP_VAL_DICT || !d->u.dict.len) continue;
        if (patrones && c == 2) {
            for (int i = 0; i < d->u.dict.len && --*patrones >= 0; i++) {
                if (bp_patron_citado(doc, d->u.dict.kvs[i].val)) return true;
            }
            continue;
        }
        uint8_t *hojas = (uint8_t *)bp_grupo_tabla(doc, &doc->grupo_hojas, &doc->grupo_hojas_n, 1);
        for (int i = 0; i < d->u.dict.len; i++) {
            if (--*presupuesto < 0) return true;
            bp_val *v = d->u.dict.kvs[i].val;
            const int num = hojas && v && v->type == BP_VAL_REF && v->u.ref.num > 0 && v->u.ref.num < doc->grupo_hojas_n
                ? v->u.ref.num : 0;
            if (num && (__atomic_load_n(&hojas[num], __ATOMIC_RELAXED) & (1u << c))) continue;
            bp_val *o = bp_resolve(doc, arena, v);
            if (!o) continue;
            const bp_val *od = o->type == BP_VAL_STREAM ? o->u.stream.dict : o;
            if (!od || od->type != BP_VAL_DICT) continue;
            const bp_val *sub = NULL;
            switch (c) {
            case 0:
                if (bp_grupo_bm_funde(bp_dict_get_resolved(doc, arena, od, "BM"))) return true;
                break;
            case 1:
                if (!bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Form")) break;
                if (patrones && bp_grupo_aislado(doc, arena, od)) continue; /* no es una hoja: puede fundir por dentro */
                sub = bp_dict_get_resolved(doc, arena, od, "Resources");
                break;
            case 2: { /* de mosaico: sus recursos; de sombreado: su /ExtGState */
                bp_val *g = bp_dict_get_resolved(doc, arena, od, "ExtGState");
                if (g && g->type == BP_VAL_DICT && bp_grupo_bm_funde(bp_dict_get_resolved(doc, arena, g, "BM")))
                    return true;
                sub = bp_dict_get_resolved(doc, arena, od, "Resources");
                break;
            }
            default:
                if (!bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Type3")) break;
                sub = bp_dict_get_resolved(doc, arena, od, "Resources");
                break;
            }
            /* con unos /Resources que ahora no se pueden leer no se sabe */
            if (!sub && num && !(c && bp_dict_get(od, "Resources")) && !bp_dec_dudar(doc))
                __atomic_fetch_or(&hojas[num], (uint8_t)(1u << c), __ATOMIC_RELAXED);
            if (sub && bp_grupo_funde(doc, arena, sub, presupuesto, prof + 1, patrones)) return true;
        }
    }
    return false;
}

/* La página es un grupo aislado, con /Group o sin él (11.4.7): su contenido se funde sobre transparente y el papel va
 * debajo al final. Si nada de lo suyo usa un modo que no sea Normal da lo mismo pintar sobre el papel, que es más barato.
 * El /K del /Group no se mira. */
static bool bp_pagina_funde(bp_doc *doc, bp_arena *arena, const bp_val *res) {
    int presupuesto = BP_GRUPO_MAX_RECURSOS_SIN, patrones = BP_GRUPO_MAX_RECURSOS_SIN;
    return bp_grupo_funde(doc, arena, res, &presupuesto, 0, &patrones);
}

/* Pone el papel (RGBA recto) debajo de los píxeles [i0, i1) de la página, una fila. */
static void bp_pagina_papel(float *p, const float papel[4], size_t i0, size_t i1) {
    p += i0 * 4u;
    float menor = 1.0f; /* lo corriente: el contenido ya tapa el papel */
    for (size_t i = 0; i < i1 - i0; i++) menor = p[i * 4u + 3u] < menor ? p[i * 4u + 3u] : menor;
    if (menor >= 1.0f) return;
    for (size_t i = i0; i < i1; i++, p += 4) {
        const float a = p[3];
        if (a >= 1.0f) continue;
        const float b = papel[3] * (1.0f - a), ar = a + b;
        for (int c = 0; c < 3; c++) p[c] = ar > 1e-7f ? (p[c] * a + papel[c] * b) / ar : papel[c];
        p[3] = ar;
    }
}

/* Busca en el contenido d el siguiente /Nombre gs desde *i, y deja el nombre en nom. Una cadena que lo lleve cuenta como si
 * lo fuera. */
static bool bp_grupo_gs_siguiente(const uint8_t *d, size_t n, size_t *i, char nom[128]) {
    for (size_t k = *i; k + 2 <= n; k++) {
        if (d[k] != 'g' || d[k + 1] != 's' || (k + 2 < n && !(bp_cc[d[k + 2]] & BP_CC_STOP))) continue;
        size_t b = k;
        while (b > 0 && (bp_cc[d[b - 1]] & BP_CC_WS)) b--;
        size_t a = b;
        while (a > 0 && b - a < 127 && !(bp_cc[d[a - 1]] & BP_CC_STOP)) a--;
        if (a == 0 || d[a - 1] != '/') continue;
        int m = 0;
        for (; a < b; a++) {
            unsigned v;
            const char hex[3] = {(char)d[a + 1 < b ? a + 1 : a], (char)d[a + 2 < b ? a + 2 : a], 0};
            if (d[a] == '#' && a + 2 < b && isxdigit((unsigned char)hex[0]) && isxdigit((unsigned char)hex[1]) &&
                sscanf(hex, "%2x", &v) == 1 && v) {
                nom[m++] = (char)v;
                a += 2;
            } else {
                nom[m++] = (char)d[a];
            }
        }
        nom[m] = '\0';
        *i = k + 2;
        return true;
    }
    return false;
}

/* Los nombres que pone con gs el contenido del formulario, sin repetir: 'l' y los nombres, cada uno con su 0, y otro 0; o
 * 'm' si no caben en BP_GRUPO_GS_BYTES. Se recuerda por objeto, hasta cerrar el documento: no depende de quién lo dibuja.
 * NULL si ahora no se puede leer (una página que ya ha descodificado demasiado), que no se recuerda. */
static const char *bp_grupo_gs(bp_doc *doc, bp_arena *arena, const bp_val *form_stm) {
    const int num = form_stm->u.stream.obj_num;
    char **memo = num > 0 ? (char **)bp_grupo_tabla(doc, &doc->grupo_gs, &doc->grupo_gs_n, sizeof(char *)) : NULL;
    if (!memo || num >= doc->grupo_gs_n) return NULL;
    char *l = __atomic_load_n(&memo[num], __ATOMIC_ACQUIRE);
    if (l) return l;
    size_t n = 0, i = 0, m = 1;
    uint8_t *d = bp_decode_contenido(doc, arena, form_stm, &n);
    if (!d) return NULL;
    char b[BP_GRUPO_GS_BYTES] = "l", nom[128];
    while (b[0] == 'l' && bp_grupo_gs_siguiente(d, n, &i, nom)) {
        const char *q = b + 1;
        while (*q && strcmp(q, nom) != 0) q += strlen(q) + 1;
        if (*q) continue;
        const size_t k = strlen(nom) + 1;
        if (k == 1 || m + k >= sizeof(b)) {
            b[0] = 'm';
            m = 1;
        } else {
            memcpy(b + m, nom, k);
            m += k;
            b[m] = '\0';
        }
    }
    free(d);
    b[m] = '\0';
    l = (char *)malloc(m + 1);
    if (!l) return NULL;
    memcpy(l, b, m + 1);
    char *otro = NULL;
    if (!__atomic_compare_exchange_n(&memo[num], &otro, l, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        free(l); /* otro hilo lo ha leído a la vez */
        l = otro;
    }
    return l;
}

/* ¿Funde ese /ExtGState? Si es un objeto, se recuerda en doc->grupo_hojas: el bit 0, que no; el 4, que sí. */
static bool bp_grupo_gs_funde(bp_doc *doc, bp_arena *arena, bp_val *v) {
    uint8_t *memo = v && v->type == BP_VAL_REF && v->u.ref.num > 0
        ? (uint8_t *)bp_grupo_tabla(doc, &doc->grupo_hojas, &doc->grupo_hojas_n, 1) : NULL;
    if (memo && v->u.ref.num >= doc->grupo_hojas_n) memo = NULL;
    const uint8_t antes = memo ? __atomic_load_n(&memo[v->u.ref.num], __ATOMIC_RELAXED) & 17u : 0;
    if (antes) return antes == 16u;
    const bp_val *o = bp_resolve(doc, arena, v);
    const bool funde = o && o->type == BP_VAL_DICT && bp_grupo_bm_funde(bp_dict_get_resolved(doc, arena, o, "BM"));
    if (memo && o && !bp_dec_dudar(doc)) __atomic_fetch_or(&memo[v->u.ref.num], (uint8_t)(funde ? 16u : 1u), __ATOMIC_RELAXED);
    return funde;
}

/* ¿Pone con gs un modo de fusión un formulario que hereda sus recursos, res? No se miran los formularios que dibuje él. Esto
 * se pregunta en cada Do: el contenido se lee una vez, y lo demás no se queda en la memoria de la página. */
static bool bp_grupo_funde_heredado(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *res) {
    bp_val *de = res && res->type == BP_VAL_DICT ? bp_dict_get(res, "ExtGState") : NULL;
    const char *l = de ? bp_grupo_gs(doc, arena, form_stm) : NULL;
    if (!l || (l[0] == 'l' && !l[1])) return false;
    bp_arena t;
    bp_arena_init(&t, 4096);
    const bp_val *d = bp_resolve(doc, &t, de);
    bool funde = false;
    if (d && d->type == BP_VAL_DICT && d->u.dict.len <= BP_GRUPO_MAX_HEREDADOS) {
        for (const char *q = l + 1; !funde && *q; q += strlen(q) + 1) funde = bp_grupo_gs_funde(doc, &t, bp_dict_get(d, q));
        for (int i = 0; l[0] == 'm' && !funde && i < d->u.dict.len; i++) funde = bp_grupo_gs_funde(doc, &t, d->u.dict.kvs[i].val);
    }
    bp_arena_free(&t);
    return funde;
}

/* La tabla de bp_grupo_modo y bp_patron_funde si tiene sitio para el objeto num; NULL si no. */
static uint8_t *bp_grupo_memo(bp_doc *doc, int num) {
    uint8_t *m = num > 0 ? (uint8_t *)bp_grupo_tabla(doc, &doc->grupo_memo, &doc->grupo_memo_n, 1) : NULL;
    return m && num < doc->grupo_memo_n ? m : NULL;
}

/* Pone valor en la mitad de memo[num] que dice mitad (0x0f o 0xf0), sin tocar la otra. */
static void bp_grupo_apuntar(uint8_t *memo, int num, uint8_t mitad, int valor) {
    uint8_t v = __atomic_load_n(&memo[num], __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(&memo[num], &v, (uint8_t)((v & ~mitad) | valor), true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

/* ¿Se funde con lo que tiene debajo la celda del patrón de mosaico stm (11.6.7)? Con los de dentro de otro patrón se mira
 * una vez cada uno, y con más de BP_PATRON_MAX_RECURSOS objetos en total se queda en que no: la celda se pinta aislada. Se
 * recuerda en la mitad alta de la tabla de bp_grupo_modo. */
static bool bp_patron_funde_dentro(bp_doc *doc, bp_arena *arena, const bp_val *res, int *presupuesto, int prof) {
    if (!res || res->type != BP_VAL_DICT) return false;
    if (prof > BP_GRUPO_MAX_PROF) {
        *presupuesto = -1;
        return false;
    }
    static const char *const claves[] = {"ExtGState", "XObject", "Pattern", "Font"};
    for (int c = 0; c < 4; c++) {
        const bp_val *d = bp_dict_get_resolved(doc, arena, res, claves[c]);
        for (int i = 0; d && d->type == BP_VAL_DICT && i < d->u.dict.len; i++) {
            if (--*presupuesto < 0) return false;
            const bp_val *o = bp_resolve(doc, arena, d->u.dict.kvs[i].val);
            const bp_val *od = o && o->type == BP_VAL_STREAM ? o->u.stream.dict : o;
            if (!od || od->type != BP_VAL_DICT) continue;
            if (c == 0) {
                if (bp_grupo_bm_funde(bp_dict_get_resolved(doc, arena, od, "BM"))) return true;
                continue;
            }
            if (c == 1 && (!bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Form") ||
                           bp_grupo_aislado(doc, arena, od))) continue;
            if (c == 3 && !bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Type3")) continue;
            const bp_val *sub = bp_dict_get_resolved(doc, arena, od, "Resources");
            if (sub && bp_patron_funde_dentro(doc, arena, sub, presupuesto, prof + 1)) return true;
            if (*presupuesto < 0) return false;
        }
    }
    return false;
}

/* Un /BM en /Resources solo actúa si se pone con gs (8.4.5). Para descartar su uso basta que
 * /Nombre no aparezca en la celda. Una mención en una cadena o un comentario da un sí de más,
 * igual que un posible escape #xx. No hace falta interpretar el contenido ni saltar imágenes. */
static bool bp_patron_nombra(bp_doc *doc, bp_arena *arena, const bp_val *stm, const char *nombre, size_t *quedan) {
    size_t m = 0, n = 0;
    while (m < 128 && nombre[m]) m++;
    if (!m || m == 128 || !*quedan) return true;
    uint8_t *d = bp_decode_breve(doc, arena, stm, *quedan, &n);
    if (!d) return true;
    *quedan -= n > stm->u.stream.data_len ? n : stm->u.stream.data_len;
    bool si = memchr(d, '#', n) != NULL;
    for (size_t i = 0; !si && i + m < n; i++) {
        if (d[i] == '/' && (i + m + 1 == n || (bp_cc[d[i + m + 1]] & BP_CC_STOP)) && !memcmp(d + i + 1, nombre, m)) si = true;
    }
    free(d);
    return si;
}

/* Solo para árboles de mosaicos con recursos propios. Un formulario o una letra podrían usar
 * el estado por herencia. Si falta algo o no se llega al final se conserva la vía con fondo. */
static bool bp_patron_solo_normal(bp_doc *doc, bp_arena *arena, const bp_val *stm, int *recursos, size_t *quedan, int prof) {
    if (!stm || stm->type != BP_VAL_STREAM || prof > BP_GRUPO_MAX_PROF) return false;
    const bp_val *dic = stm->u.stream.dict;
    if (bp_val_int(bp_dict_get_resolved(doc, arena, dic, "PatternType"), 0) != 1) return false;
    const bp_val *res = bp_dict_get_resolved(doc, arena, dic, "Resources");
    if (!res || res->type != BP_VAL_DICT || bp_dict_get(res, "XObject") || bp_dict_get(res, "Font")) return false;
    for (int c = 0; c < 2; c++) {
        bp_val *v = bp_dict_get(res, c ? "Pattern" : "ExtGState");
        if (!v) continue;
        const bp_val *d = bp_resolve(doc, arena, v);
        if (!d || d->type != BP_VAL_DICT || d->u.dict.len > *recursos) return false;
        *recursos -= d->u.dict.len;
        for (int i = 0; i < d->u.dict.len; i++) {
            const bp_val *o = bp_resolve(doc, arena, d->u.dict.kvs[i].val);
            if (c) {
                if (!bp_patron_solo_normal(doc, arena, o, recursos, quedan, prof + 1)) return false;
            } else {
                if (!o || o->type != BP_VAL_DICT || bp_dict_get(o, "Font") || bp_dict_get(o, "SMask")) return false;
                const bp_val *bm = bp_dict_get_resolved(doc, arena, o, "BM");
                if (!bm && bp_dict_get(o, "BM")) return false;
                if (bp_grupo_bm_funde(bm) && bp_patron_nombra(doc, arena, stm, d->u.dict.kvs[i].key, quedan)) return false;
            }
        }
    }
    return true;
}

enum { BP_PATRON_NO = 0x10, BP_PATRON_SI = 0x20, BP_PATRON_SIN_USO = 0x30, BP_PATRON_VISTO = BP_PATRON_NO | BP_PATRON_SI };

/* Para decidir si la página necesita transparencia seguimos contando todos los modos declarados.
 * Al pintar la celda, se ahorra repetirla sobre cada fondo si se sabe que ninguno se usa. */
static int bp_patron_modos(bp_doc *doc, const bp_val *stm) {
    const int num = stm->u.stream.obj_num;
    uint8_t *memo = bp_grupo_memo(doc, num);
    const int antes = memo ? __atomic_load_n(&memo[num], __ATOMIC_RELAXED) & BP_PATRON_VISTO : 0;
    if (antes) return antes;
    int presupuesto = BP_PATRON_MAX_RECURSOS;
    bp_arena t; /* lo que se lee para mirarlo no se queda en la memoria de la página */
    bp_arena_init(&t, 4096);
    const bool r = bp_patron_funde_dentro(doc, &t, bp_dict_get_resolved(doc, &t, stm->u.stream.dict, "Resources"), &presupuesto, 0);
    int modo = r ? BP_PATRON_SI : BP_PATRON_NO;
    if (r && !bp_dec_dudar(doc)) {
        /* La comprobación no descuenta de la página ni depende de los objetos que ya se hayan leído. */
        enum { TOPE = 64 * 1024 };
        size_t quedan = TOPE;
        presupuesto = BP_PATRON_MAX_RECURSOS;
        bp_cuenta propia = {.dec_pagina = bp_dec_para(doc, TOPE), .dec_objstm = bp_dec_para(doc, TOPE)};
        bp_cuenta *const fuera = bp_cuenta_abrir(&propia);
        const bool antes_propia = bp_leer_propia(true);
        if (bp_patron_solo_normal(doc, &t, stm, &presupuesto, &quedan, 0) && !t.falta &&
            !bp_dec_dudar(doc) && !bp_propia_falto() && !propia.dudosa) modo = BP_PATRON_SIN_USO;
        bp_leer_propia(antes_propia);
        bp_cuenta_abrir(fuera);
        bp_cuenta_pasar(&propia);
    }
    bp_arena_free(&t);
    if (memo && !bp_dec_dudar(doc) && !bp_pagina_a_medias()) bp_grupo_apuntar(memo, num, BP_PATRON_VISTO, modo);
    return modo;
}

static bool bp_patron_funde(bp_doc *doc, const bp_val *stm) {
    const int modo = bp_patron_modos(doc, stm);
    if (modo != BP_PATRON_SIN_USO) return modo == BP_PATRON_SI;
    /* Si el presupuesto puede cortar un grupo posterior, cambiarle lo que queda movería el corte
     * en la página y sus ventanas. Solo se ahorra el fundido donde la cota cubre todos los grupos. */
    bp_cupo.usos++; /* las texturas que lo contienen son de esta página */
    bp_cota_formas();
    return !bp_cota_pagina.caben;
}

/* Lo mismo del patrón que cita v en unos /Resources; uno que ya se ha mirado, o que no es de mosaico, no se vuelve a traer. */
static bool bp_patron_citado(bp_doc *doc, bp_val *v) {
    const int num = v && v->type == BP_VAL_REF ? v->u.ref.num : 0;
    uint8_t *memo = bp_grupo_memo(doc, num);
    const int antes = memo ? __atomic_load_n(&memo[num], __ATOMIC_RELAXED) & BP_PATRON_VISTO : 0;
    if (antes) return antes != BP_PATRON_NO;
    bp_arena t;
    bp_arena_init(&t, 4096);
    const bp_val *o = bp_resolve(doc, &t, v);
    const bool mosaico = o && o->type == BP_VAL_STREAM;
    const bool r = mosaico && bp_patron_modos(doc, o) != BP_PATRON_NO;
    bp_arena_free(&t);
    if (memo && o && !mosaico && !bp_dec_dudar(doc)) bp_grupo_apuntar(memo, num, 0xf0, BP_PATRON_NO);
    return r;
}

/* ¿Es opaco todo lo que se puede pintar con los recursos res? Ni /ca ni /CA distintos de 1, ni máscaras suaves, ni modos de fusión, ni
 * imágenes con alfa, ni letra puesta por un estado; por debajo, lo mismo. En la duda (recursos que faltan, demasiados o demasiado hondos), que no.
 * Con funde, los modos de fusión valen: no cambian el alfa. */
static bool bp_grupo_opaco(bp_doc *doc, bp_arena *arena, const bp_val *res, int *presupuesto, int prof, bool funde) {
    if (!res || res->type != BP_VAL_DICT || prof > BP_GRUPO_MAX_PROF) return false;
    static const char *const claves[] = {"ExtGState", "XObject", "Pattern", "Font"};
    for (int c = 0; c < 4; c++) {
        const bp_val *d = bp_dict_get_resolved(doc, arena, res, claves[c]);
        for (int i = 0; d && d->type == BP_VAL_DICT && i < d->u.dict.len; i++) {
            if (--*presupuesto < 0) return false;
            const bp_val *o = bp_resolve(doc, arena, d->u.dict.kvs[i].val);
            const bp_val *od = o && o->type == BP_VAL_STREAM ? o->u.stream.dict : o;
            if (!od || od->type != BP_VAL_DICT) return false;
            const bp_val *gs = c == 0 ? od : c == 2 ? bp_dict_get_resolved(doc, arena, od, "ExtGState") : NULL;
            if (gs && gs->type == BP_VAL_DICT) {
                const bp_val *sm = bp_dict_get_resolved(doc, arena, gs, "SMask");
                if (bp_dict_get(gs, "Font") || /* puede ser una Type 3, con lo suyo */
                    (sm && !bp_val_is_name(sm, "None")) || (!funde && bp_grupo_bm_funde(bp_dict_get_resolved(doc, arena, gs, "BM"))) ||
                    bp_val_num(bp_dict_get_resolved(doc, arena, gs, "ca"), 1.0) != 1.0 ||
                    bp_val_num(bp_dict_get_resolved(doc, arena, gs, "CA"), 1.0) != 1.0) return false;
            }
            const bp_val *sub = bp_dict_get_resolved(doc, arena, od, "Resources");
            bool mira = c == 2 && o->type == BP_VAL_STREAM; /* de quién se miran los recursos; sin ellos, no se sabe */
            if (c == 1) {
                mira = bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Form");
                if (!mira && (!bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Image") || bp_dict_get(od, "SMask") ||
                              bp_dict_get(od, "SMaskInData"))) return false;
            } else if (c == 3) {
                mira = bp_val_is_name(bp_dict_get_resolved(doc, arena, od, "Subtype"), "Type3");
            }
            if (mira && !bp_grupo_opaco(doc, arena, sub, presupuesto, prof + 1, funde)) return false;
        }
    }
    return true;
}

/* ¿Sobra el /K del formulario form_stm? Con todos sus objetos opacos, sustituir a los de debajo o ponerse encima es lo mismo,
 * R = (1 - fs) * R + fs * C. Se recuerda por objeto, en los dos bits altos de la tabla de bp_grupo_modo. */
static bool bp_grupo_knockout_sobra(bp_doc *doc, const bp_val *form_stm) {
    enum { NO = 0x40, SI = 0x80 };
    const int num = form_stm->u.stream.obj_num;
    uint8_t *memo = bp_grupo_memo(doc, num);
    const int antes = memo ? __atomic_load_n(&memo[num], __ATOMIC_RELAXED) & (NO | SI) : 0;
    if (antes) return antes == SI;
    int presupuesto = BP_GRUPO_MAX_RECURSOS_SIN;
    bp_arena t;
    bp_arena_init(&t, 4096);
    const bool sobra = bp_grupo_opaco(doc, &t, bp_dict_get_resolved(doc, &t, form_stm->u.stream.dict, "Resources"), &presupuesto, 0, false);
    bp_arena_free(&t);
    if (memo && !bp_dec_dudar(doc)) bp_grupo_apuntar(memo, num, NO | SI, sobra ? SI : NO);
    return sobra;
}

/* Qué pide el /Group del formulario form_stm: 0 (el camino de siempre) o BP_GRUPO_NO_AISLADO | BP_GRUPO_KNOCKOUT. Un
 * formulario sin /Group no es un grupo: sus objetos se funden con lo que hay debajo, como en uno no aislado. Si hereda los
 * /Resources basta con bp_grupo_funde_heredado, y con más de BP_GRUPO_MAX_RECURSOS_SIN sigue el camino de siempre.
 * Lo que dice bp_grupo_funde se recuerda por objeto: el de los /Resources si van aparte, que pueden ser de muchos
 * formularios, o el del formulario (si los hereda, depende de quién lo dibuja y no se recuerda). */
static int bp_grupo_modo(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res) {
    const bp_val *fdict = form_stm->u.stream.dict;
    const bp_val *propios = bp_dict_get(fdict, "Resources");
    bp_val *g = bp_grupo_dic(doc, arena, fdict);
    if (!g && !propios) return bp_grupo_funde_heredado(doc, arena, form_stm, form_res) ? BP_GRUPO_NO_AISLADO : 0;
    bp_val *vi = g ? bp_dict_get_resolved(doc, arena, g, "I") : NULL;
    bp_val *vk = g ? bp_dict_get_resolved(doc, arena, g, "K") : NULL;
    bool aislado = vi && vi->type == BP_VAL_BOOL && vi->u.b;
    bool knockout = vk && vk->type == BP_VAL_BOOL && vk->u.b;
    bool funde = false;
    if (!aislado) {
        /* NO y SI, con los primeros BP_GRUPO_MAX_RECURSOS_SIN; MUCHOS: no bastan, y con /Group se miran más. Son
         * respuestas distintas para que ninguna dependa de qué formulario preguntó antes. */
        enum { NO = 1, SI, MUCHOS, MUCHOS_NO, MUCHOS_SI };
        int num = propios && propios->type == BP_VAL_REF ? propios->u.ref.num : form_stm->u.stream.obj_num;
        uint8_t *memo = propios ? bp_grupo_memo(doc, num) : NULL;
        const int antes = memo ? __atomic_load_n(&memo[num], __ATOMIC_RELAXED) & 0x0f : 0;
        int visto = antes;
        if (!visto) {
            int presupuesto = BP_GRUPO_MAX_RECURSOS_SIN;
            visto = bp_grupo_funde(doc, arena, form_res, &presupuesto, 0, NULL) ? SI : NO;
            if (presupuesto < 0) visto = MUCHOS;
        }
        if (visto == MUCHOS && g) {
            int presupuesto = BP_GRUPO_MAX_RECURSOS;
            visto = bp_grupo_funde(doc, arena, form_res, &presupuesto, 0, NULL) ? MUCHOS_SI : MUCHOS_NO;
        }
        if (memo && visto != antes && !bp_dec_dudar(doc)) bp_grupo_apuntar(memo, num, 0x0f, visto);
        funde = visto == SI || (g && visto == MUCHOS_SI);
    }
    return (funde ? BP_GRUPO_NO_AISLADO : 0) | (knockout ? BP_GRUPO_KNOCKOUT : 0);
}

/* El modo de un grupo de bp_fj_compone que cae en el rectángulo de surf sx0..sy1: si ahí no hay nada pintado, el no aislado es como uno
 * aislado (11.4.8 con a0 = 0), que se sobremuestrea. */
static const float *bp_ko_debajo(const bp_surface *surf);
static __attribute__((unused)) int bp_grupo_sin_fondo(const bp_surface *surf, double sx0, double sy0, double sx1, double sy1, int modo) {
    if (!(modo & BP_GRUPO_NO_AISLADO) || !surf->rgba) return modo;
    const int x0 = (int)bp_clampd(floor(sx0) - 1.0, 0.0, surf->w), x1 = (int)bp_clampd(ceil(sx1) + 1.0, 0.0, surf->w);
    const int y0 = (int)bp_clampd(floor(sy0) - 1.0, 0.0, surf->h), y1 = (int)bp_clampd(ceil(sy1) + 1.0, 0.0, surf->h);
    const float *const inicial = bp_ko_debajo(surf);
    for (int y = y0; y < y1; y++) {
        const float *p = (inicial ? inicial : surf->rgba) + (size_t)y * (size_t)surf->w * 4u;
        for (int x = x0; x < x1; x++) {
            if (p[(size_t)x * 4u + 3u] > 0.0f) return modo;
        }
    }
    return modo & ~BP_GRUPO_NO_AISLADO;
}

/* Estado de un grupo knockout mientras el intérprete ejecuta su contenido. */
/* Lo gastado en la página de lo que tiene su propio tope, aparte de los grupos y las máscaras. */
typedef struct bp_ko_gasto {
    int64_t inl, patrones, rt;
    double guiones, sobre, hojas;
    int repetidos;
    uint32_t tramos, cruces, copias; /* de las hojas */
    int64_t texto, sueltas, bytes; /* de bp_cuenta; de los dos primeros, lo que queda */
    bp_t3_cupo t3;                 /* lo que queda, dentro de un glifo Type3 */
    size_t mirado;                 /* bp_vt_mirado, por ventanas */
    int leido;                     /* bp_her_leido */
    int64_t imagenes, capas, pasos_capas; /* de bp_cuenta */
    int rehechas;                  /* bp_memo */
    long pasos, baratas;           /* de bp_cuenta, lo que queda: una letra que no cabe guardada se paga cada vez */
} bp_ko_gasto;
/* No van, a propósito: los object streams (dec_objstm), que se pagan una vez; grupos, heredados, formas y
 * smask, que lleva bp_ko_cupos; bp_cupo.trabajo, que no tiene tope; bp_cupo.her_px, que es un tope;
 * bp_cupo.densos, que solo gasta el contenido de la página. Con una cuenta más, decidir aquí si se gasta dos veces. */
_Static_assert(sizeof(void *) != 8 || sizeof(long) != 8 || (sizeof(bp_cupo_pagina) == 112 && sizeof(bp_cuenta) == 128), "¿la repone bp_ko_gasto?");
static bp_ko_gasto bp_ko_gastado(bp_doc *doc) {
    const bp_cuenta *const c = bp_cuenta_de(doc);
    return (bp_ko_gasto){bp_cupo.inl, bp_cupo.patrones, bp_rt_cupo.pintura, bp_cupo.guiones, bp_form_trabajo, bp_form_hojas, bp_form_n_repetidos,
                         bp_form_hojas_tramos, bp_form_hojas_cruces, bp_form_hojas_copias,
                         __atomic_load_n(&c->pintura, __ATOMIC_RELAXED), __atomic_load_n(&c->sueltas, __ATOMIC_RELAXED), __atomic_load_n(&c->dec_pagina, __ATOMIC_RELAXED),
                         bp_t3_presupuesto ? *bp_t3_presupuesto : (bp_t3_cupo){0, 0}, bp_vt_mirado, bp_her_leido,
                         __atomic_load_n(&c->dec_imagenes, __ATOMIC_RELAXED), __atomic_load_n(&c->dec_capas, __ATOMIC_RELAXED),
                         __atomic_load_n(&c->pasos_capas, __ATOMIC_RELAXED), bp_memo.rehechas,
                         __atomic_load_n(&c->pasos, __ATOMIC_RELAXED), __atomic_load_n(&c->baratas, __ATOMIC_RELAXED)};
}
static void bp_ko_gasto_poner(bp_doc *doc, const bp_ko_gasto *g) {
    bp_cuenta *const c = bp_cuenta_de(doc);
    __atomic_store_n(&c->pintura, g->texto, __ATOMIC_RELAXED);
    __atomic_store_n(&c->sueltas, g->sueltas, __ATOMIC_RELAXED);
    __atomic_store_n(&c->dec_pagina, g->bytes, __ATOMIC_RELAXED);
    __atomic_store_n(&c->dec_imagenes, g->imagenes, __ATOMIC_RELAXED);
    __atomic_store_n(&c->dec_capas, g->capas, __ATOMIC_RELAXED);
    __atomic_store_n(&c->pasos_capas, g->pasos_capas, __ATOMIC_RELAXED);
    __atomic_store_n(&c->pasos, g->pasos, __ATOMIC_RELAXED);
    __atomic_store_n(&c->baratas, g->baratas, __ATOMIC_RELAXED);
    bp_memo.rehechas = g->rehechas;
    if (bp_t3_presupuesto) *bp_t3_presupuesto = g->t3;
    bp_vt_mirado = g->mirado;
    bp_her_leido = g->leido;
    bp_cupo.inl = g->inl;
    bp_cupo.patrones = g->patrones;
    bp_rt_cupo.pintura = g->rt;
    bp_cupo.guiones = g->guiones;
    bp_form_trabajo = g->sobre;
    bp_form_n_repetidos = g->repetidos;
    bp_form_hojas = g->hojas;
    bp_form_hojas_tramos = g->tramos;
    bp_form_hojas_cruces = g->cruces;
    bp_form_hojas_copias = g->copias;
}

/* Lo que gastan los grupos y las máscaras suaves, y lo que se hereda. */
typedef struct bp_ko_cupos {
    int64_t grupos, heredados, smask, smask_tope;
    double herencias;
    int64_t her_px;
} bp_ko_cupos;
static bp_ko_cupos bp_ko_cupos_ahora(void) {
    return (bp_ko_cupos){bp_cupo.grupos, bp_cupo.heredados, bp_cupo.smask, bp_cupo.smask_tope, (double)bp_hc.gastado, bp_hc.px};
}
static void bp_ko_cupos_poner(const bp_ko_cupos *c) {
    bp_cupo.grupos = c->grupos;
    bp_cupo.heredados = c->heredados;
    bp_cupo.smask = c->smask;
    bp_cupo.smask_tope = c->smask_tope;
}

typedef struct bp_ko {
    bp_doc *doc;
    bp_arena *arena;
    bp_surface elem;     /* el objeto en curso, pintado con forma; fuera de él, ceros */
    const float *fondo;  /* fondo inicial del grupo (RGBA recto); NULL: transparente (grupo aislado) */
    float *alfa_g;       /* alfa del grupo sin el fondo, si hay fondo */
    bool agotado;        /* se acabó el presupuesto: el grupo se rehace por el camino de siempre */
    size_t todo;         /* si es un tramo de un grupo, los píxeles del entero */
    float *silueta;      /* la del objeto en curso si no es su alfa (bp_ko_silueta_empezar), en el alfa de un RGBA; o NULL */
    float *hoja;         /* la superficie donde se pintan, a ceros entre objeto y objeto; NULL: ninguna aún */
    double pintado[4];   /* la caja de los objetos que ya ha compuesto; vacía si pintado[0] >= pintado[2] */
    bool partes;         /* relleno y trazo separados: el segundo ya tiene algo que tapar */
    bool en_caja;        /* el objeto en curso ya está en ella */
    bool acotado;        /* se sabe la caja del objeto en curso, suya: fuera de ella no pinta nada */
    int suya[4];
    bool letras;         /* es una cadena, y suya va juntando la caja de lo que pinta (bp_ko_letras) */
    bool medida;         /* es un Do, y suya es su caja: solo para componerlo (bp_ko_caja_do) */
    bool sigue;          /* ya hay tramos pintados: se acaba aunque no quede, que son los mismos objetos que en el primero */
    float ca, CA, q;     /* lo que bp_ko_forma quita del estado gráfico */
    bp_blend_mode bm;
    bp_val *smask;
    bp_mat smask_ctm;
    /* Para componer desde dentro del objeto (bp_ko_relleno_trazo): el grupo y su intérprete. */
    bp_surface *grupo;
    bp_func_cache *fc;
    int num_threads, depth;
    /* Antes del objeto en curso, por si se dibuja otra vez. */
    int directos, movidos, trozos;
    unsigned memo;
    bp_ko_gasto gasto;
    bp_ko_cupos cupos;
} bp_ko;

/* La segunda pasada del objeto en curso: donde se pinta su forma, y cómo estaba todo después de la primera. */
typedef struct bp_ko_otra {
    bp_surface surf;
    bp_ko_sin solo;
    bp_ko_gasto gasto;
    bp_ko_cupos cupos;
    bp_hc_estado herencias;
    int directos, movidos, trozos;
    int de[BP_FORM_DIRECTOS];
} bp_ko_otra;

/* El bp_ko del siguiente bp_exec_content_stream (lo recoge y lo borra el intérprete, como bp_t3_semilla). */
static __thread bp_ko *bp_ko_semilla;
/* El del objeto en curso, si su estado gráfico tiene ko_partes. Al pintar un objeto puede dibujarse otro grupo knockout (en su
 * máscara suave o su patrón): bp_grupo_pintar lo deja como estaba. */
static __thread bp_ko *bp_ko_actual;

/* Lo que tiene debajo un grupo que se dibuja en surf, si es el objeto en curso de un knockout: el fondo inicial de este, no lo que el
 * knockout lleva pintado (11.4.6). NULL: lo que haya en surf, también si en la página no van con su forma (bp_cota_formas). */
static const float *bp_ko_debajo(const bp_surface *surf) {
    return bp_cota_pagina.formas > 0 && bp_ko_actual && surf->rgba == bp_ko_actual->elem.rgba ? bp_ko_actual->fondo : NULL;
}

/* Operadores que pintan un objeto. */
static inline bool bp_ko_pinta(uint32_t op) {
    switch (op) {
    case BP_OP1('f'): case BP_OP1('F'): case BP_OP2('f', '*'): case BP_OP1('S'): case BP_OP1('s'):
    case BP_OP1('B'): case BP_OP2('B', '*'): case BP_OP1('b'): case BP_OP2('b', '*'):
    case BP_OP2('s', 'h'): case BP_OP2('D', 'o'): case BP_OP2('B', 'I'):
    case BP_OP2('T', 'j'): case BP_OP2('T', 'J'): case BP_OP1('\''): case BP_OP1('"'):
        return true;
    default:
        return false;
    }
}

/* Antes de pintar el objeto op: alfa 1, Normal y sin máscara suave, para que su alfa sea su forma. */
static void bp_ko_forma(bp_ko *ko, bp_gstate *gs, uint32_t op, bp_surface *grupo, bp_func_cache *fc, int num_threads,
                        int depth) {
    ko->ca = gs->fill_alpha;
    ko->CA = gs->stroke_alpha;
    ko->bm = gs->bm;
    ko->smask = gs->smask_dict;
    ko->smask_ctm = gs->smask_ctm;
    ko->grupo = grupo;
    ko->fc = fc;
    ko->num_threads = num_threads;
    ko->depth = depth;
    ko->directos = bp_form_n_directos;
    ko->movidos = bp_vt_n_movidos;
    ko->trozos = bp_vt_trozos;
    ko->cupos = bp_ko_cupos_ahora();
    ko->memo = bp_memo_orden();
    ko->gasto = bp_ko_gastado(ko->doc);
    ko->acotado = ko->letras = ko->medida = false;
    bool trazo = op == BP_OP1('S') || op == BP_OP1('s'), ambos = bp_rt_op(op);
    if (op == BP_OP2('T', 'j') || op == BP_OP2('T', 'J') || op == BP_OP1('\'') || op == BP_OP1('"')) {
        trazo = gs->render_mode == 1 || gs->render_mode == 5;
        ambos = !gs->t3_font && (gs->render_mode == 2 || gs->render_mode == 6);
        ko->letras = !gs->t3_font && gs->fill_cs != BP_CS_PATTERN && gs->stroke_cs != BP_CS_PATTERN;
        memset(ko->suya, 0, sizeof(ko->suya));
    }
    ko->q = trazo ? ko->CA : ko->ca;
    /* Un trazo con opacidad dentro de la celda también quita el relleno, incluso con /ca y /CA iguales. */
    ko->partes = gs->ko_partes = ambos && (ko->ca != ko->CA || (gs->stroke_cs == BP_CS_PATTERN && bp_ko_con_forma() && !bp_cota_pagina.sin_directas));
    bp_ko_actual = ko;
    gs->bm = BP_BM_NORMAL;
    gs->fill_alpha = 1.0f;
    gs->stroke_alpha = 1.0f;
    gs->smask_dict = NULL;
}

/* La caja del objeto en curso de ko es t, con un margen de m píxeles. */
static void bp_ko_acotar(bp_ko *ko, const double t[4], double m) {
    const int w = ko->grupo->w, h = ko->grupo->h;
    if (!isfinite(t[0] + t[1] + t[2] + t[3] + m)) return;
    ko->suya[0] = (int)floor(bp_clampd(t[0] - m, 0.0, w));
    ko->suya[1] = (int)floor(bp_clampd(t[1] - m, 0.0, h));
    ko->suya[2] = (int)ceil(bp_clampd(t[2] + m, 0.0, w));
    ko->suya[3] = (int)ceil(bp_clampd(t[3] + m, 0.0, h));
    ko->acotado = true;
}

/* La caja del objeto en curso, un Do de nombre: el cuadrado de la imagen o el /BBox del formulario. */
static void bp_ko_caja_do(bp_ko *ko, bp_res_cache *rc, const bp_val *res, const char *nombre, const bp_gstate *gs) {
    const bp_val *x = bp_res_lookup(rc, ko->doc, ko->arena, res, "XObject", nombre);
    if (!x || x->type != BP_VAL_STREAM) return;
    const bp_val *tipo = bp_dict_get_resolved(ko->doc, ko->arena, x->u.stream.dict, "Subtype");
    double t[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    if (bp_val_is_name(tipo, "Image")) {
        for (int k = 0; k < 4; k++) {
            double u, v;
            bp_mat_apply(gs->ctm, k & 1, k >> 1, &u, &v);
            t[0] = fmin(t[0], u);
            t[1] = fmin(t[1], v);
            t[2] = fmax(t[2], u);
            t[3] = fmax(t[3], v);
        }
    } else if (bp_val_is_name(tipo, "Form")) {
        bp_form_bbox_screen_bounds(ko->doc, ko->arena, x->u.stream.dict, gs->ctm, 0, 0, &t[0], &t[1], &t[2], &t[3]);
    } else {
        return;
    }
    bp_ko_acotar(ko, t, 4.0);
    ko->medida = ko->acotado;
    ko->acotado = false;
}

/* Se va a pintar en surf el contorno ruta de una cadena: si es el objeto en curso de un knockout, lo apunta en su caja. Si va a otra superficie,
 * no se sabe dónde acaba y se mira el grupo entero. */
static void bp_ko_letras(const bp_surface *surf, const bp_gstate *gs, const bp_path *ruta, bool traza, double grosor) {
    bp_ko *const ko = bp_ko_actual;
    if (!ko || !ko->letras) return;
    if (surf->rgba != ko->elem.rgba) {
        ko->letras = false;
        return;
    }
    int c[4], *const s = ko->suya;
    double m = 3.0; /* de los bordes, en píxeles */
    if (traza) { /* como bp_caja_trazo; con grosor 0, el de la superficie, que no llega a 8 */
        const bp_mat t = gs->ctm;
        const double inglete = gs->miter_limit > 0.0 ? gs->miter_limit : 10.0;
        m += 0.5 * fmax(8.0, fabs(grosor) * sqrt(t.a * t.a + t.b * t.b + t.c * t.c + t.d * t.d)) * fmax(1.5, inglete) + 2.0;
    }
    bp_caja_ruta_margen(ruta, gs->ctm, m, surf->w, surf->h, c);
    if (c[0] >= c[2] || c[1] >= c[3]) return;
    const bool vacia = s[0] >= s[2];
    for (int k = 0; k < 4; k++) {
        if (vacia || (k < 2 ? c[k] < s[k] : c[k] > s[k])) s[k] = c[k];
    }
}

/* Las filas de bp_ko_fundir, que se reparten entre los hilos: cada píxel sale solo de los suyos. */
typedef struct bp_ko_filas {
    const bp_ko *ko;
    const bp_gstate *gs;
    const float *lum; /* la máscara suave del objeto, o NULL */
    const int *caja;
    float q_obj;
    bool opacidad_imagen;
    bp_mat inv;
} bp_ko_filas;
enum { BP_KO_TROZO = 32 }; /* filas */

static inline __attribute__((always_inline)) void bp_ko_trozo_con(const bp_ko_filas *t, int trozo, float *const silueta) {
    const bp_ko *ko = t->ko;
    const bp_gstate *gs = t->gs;
    const bp_surface *grupo = ko->grupo;
    const float *lum = t->lum;
    const int *caja = t->caja;
    const bool opacidad_imagen = t->opacidad_imagen;
    const int y0 = caja[1] + trozo * BP_KO_TROZO, y1 = caja[3] - y0 > BP_KO_TROZO ? y0 + BP_KO_TROZO : caja[3];
    for (int y = y0; y < y1; y++) {
        size_t i = (size_t)y * (size_t)grupo->w + (size_t)caja[0];
        float *e = ko->elem.rgba + i * 4u, *r = grupo->rgba + i * 4u;
        for (int x = caja[0]; x < caja[2]; x++, i++, e += 4, r += 4) {
            float *const f = silueta ? silueta + i * 4u : NULL;
            if (!opacidad_imagen && caja[2] - x >= 4 && e[3] <= 0.0f && e[7] <= 0.0f && e[11] <= 0.0f && e[15] <= 0.0f &&
                (!f || (f[3] <= 0.0f && f[7] <= 0.0f && f[11] <= 0.0f && f[15] <= 0.0f))) { /* nada en estos cuatro */
                x += 3, i += 3, e += 12, r += 12;
                continue;
            }
            float fs = e[3];
            float q = lum ? t->q_obj * lum[i] : t->q_obj;
            if (opacidad_imagen) {
                if (fs <= 0.0f) {
                    double u, v;
                    bp_mat_apply(t->inv, (double)x + 0.5, (double)y + 0.5, &u, &v);
                    if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;
                }
                fs = gs->clip_mask ? gs->clip_mask[i] * (1.0f / 255.0f) : 1.0f;
                if (fs > 0.0f) q *= bp_clampf(e[3] / fs, 0.0f, 1.0f);
            } else if (f) { /* lo que tapa es la silueta; lo que lleva de más, sin opacidad */
                const float suya = f[3] > fs ? fs / f[3] : 1.0f;
                if (suya < 1.0f) fs = f[3];
                f[0] = f[1] = f[2] = f[3] = 0.0f;
                if (gs->alfa_forma) {
                    fs *= q;
                    q = 1.0f;
                }
                q *= suya;
            } else if (gs->alfa_forma) {
                fs *= q;
                q = 1.0f;
            }
            if (fs <= 0.0f) {
                if (e[3] > 0.0f) e[0] = e[1] = e[2] = e[3] = 0.0f;
                continue;
            }
            if (fs > 1.0f) fs = 1.0f;
            float k[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            if (ko->fondo) memcpy(k, ko->fondo + i * 4u, sizeof(k));
            const bool cubre = q >= 0.9999f && ko->bm == BP_BM_NORMAL;
            if (!grupo->premul && (k[3] <= 1e-7f || cubre)) { /* lo que da bp_composite_pixel si no hay nada debajo o lo tapa entero */
                if (q > 1e-7f) {
                    memcpy(k, e, 3u * sizeof(float));
                    k[3] = cubre || q > 1.0f ? 1.0f : q;
                }
            } else {
                bp_surface kp = *grupo;
                kp.w = kp.h = 1;
                kp.rgba = k;
                bp_composite_pixel(&kp, 0, e[0], e[1], e[2], q, ko->bm);
            }
            if (fs == 1.0f && k[3] > 1e-7f && (r[3] < 0.9999f || k[3] < 0.9999f)) memcpy(r, k, sizeof(k)); /* lo mismo que da bp_rt_sustituir */
            else bp_rt_sustituir(r, k, fs);
            if (ko->alfa_g) ko->alfa_g[i] = ko->alfa_g[i] * (1.0f - fs) + q * fs;
            e[0] = e[1] = e[2] = e[3] = 0.0f;
        }
    }
}

static void bp_ko_trozo(void *ctx, int trozo) {
    const bp_ko_filas *t = (const bp_ko_filas *)ctx;
    if (t->ko->silueta) bp_ko_trozo_con(t, trozo, t->ko->silueta);
    else bp_ko_trozo_con(t, trozo, NULL); /* casi siempre: sin mirarla en cada píxel */
}

/* Los n píxeles de surf de un grupo que en ella va de sx0 a sy1, y en un tramo de otro (bp_vt_en_tramo), los que tendría con ese entero. */
static size_t bp_grupo_pixeles(const bp_surface *surf, double sx0, double sy0, double sx1, double sy1, size_t n) {
    int e[4];
    if (!bp_vt_en_tramo || !bp_vt_entera(surf, e)) return n;
    const double x0 = fmax(e[0], floor(sx0) - 1.0), y0 = fmax(e[1], floor(sy0) - 1.0);
    const double x1 = fmin((double)e[0] + e[2], ceil(sx1) + 1.0), y1 = fmin((double)e[1] + e[3], ceil(sy1) + 1.0);
    return x1 > x0 && y1 > y0 ? (size_t)((x1 - x0) * (y1 - y0)) : n;
}

/* Lo que se cobra por componer un objeto de un knockout que va en n píxeles. Pintarlo ya cuesta lo suyo, que en los demás grupos no se cobra, y
 * componerlo es como pintarlo otra vez o dos: solo hay que pararlo cuando son cientos de objetos del tamaño de la página. */
#define BP_KO_PARTE 16
static size_t bp_ko_coste(size_t n) { return n / BP_KO_PARTE + (n % BP_KO_PARTE != 0); }

/* Compone en el grupo, con la constante q_obj, lo pintado en ko->elem con el estado gs, que no sale de la caja, y lo deja
 * limpio. mascara: la propia del objeto, si es una imagen; entonces la caja es todo el grupo. false si se acabó el
 * presupuesto (ko->agotado). */
static bool bp_ko_fundir(bp_ko *ko, const bp_gstate *gs, float q_obj, const int caja[4], const bp_val *res,
                         bp_mascara_imagen mascara) {
    bp_surface *grupo = ko->grupo;
    if (caja[0] >= caja[2] || caja[1] >= caja[3]) return true;
    size_t n = (size_t)(caja[2] - caja[0]) * (size_t)(caja[3] - caja[1]);
    const bool entero = n == (size_t)grupo->w * (size_t)grupo->h, suyo = bp_vt_libro.suyo;
    if (entero) n = ko->todo > 0 ? ko->todo : bp_grupo_pixeles(grupo, -INFINITY, -INFINITY, INFINITY, INFINITY, n);
    else bp_vt_anotar(true); /* cada tramo cobra su parte */
    const bool queda = !ko->agotado && bp_grupos_cobrar(bp_ko_coste(n));
    if (!entero) bp_vt_anotar(suyo);
    if (ko->agotado || (!queda && !ko->sigue)) {
        ko->agotado = true;
        return false;
    }
    float *lum = NULL;
    if (ko->smask && mascara == BP_IM_SIN_MASCARA) {
        lum = bp_render_smask_lum(ko->doc, ko->arena, ko->fc, ko->smask, res, ko->smask_ctm, NULL, grupo, caja,
                                  ko->num_threads, ko->depth);
    }
    if (entero && ko->acotado && mascara == BP_IM_SIN_MASCARA) { /* en lo demás no hay nada que componer */
        caja = ko->suya;
        if (caja[0] >= caja[2] || caja[1] >= caja[3]) {
            free(lum);
            return true;
        }
    }
    /* Un /Mask explícito o por color ya forma parte de fs. Con /SMask o alfa JPX y /AIS false, en cambio,
     * e[3] es el producto de la forma por la máscara. Reconstruye la forma en esta misma pasada, sin otra
     * superficie: el rectángulo de la imagen (mismos centros que bp_render_masked_worker) por el recorte.
     * También donde el alfa es cero se quita la contribución del objeto anterior. */
    bp_ko_filas t = {.ko = ko, .gs = gs, .lum = lum, .caja = caja, .q_obj = q_obj};
    t.opacidad_imagen = mascara == BP_IM_ALFA && !gs->alfa_forma && bp_mat_invert(gs->ctm, &t.inv);
    const int filas = caja[3] - caja[1], nt = (size_t)filas * (size_t)(caja[2] - caja[0]) < 1u << 15 ? 1 : ko->num_threads;
    bp_p_repartir(bp_ko_trozo, &t, (filas + BP_KO_TROZO - 1) / BP_KO_TROZO, nt);
    free(lum);
    return true;
}

/* Los recursos que se leen solo para decidir si hace falta la forma no se quedan en la arena de la página. */
static bool bp_ko_recursos_opacos(bp_doc *doc, const bp_val *dic) {
    int pocos = BP_KO_RECURSOS;
    bp_arena t;
    bp_arena_init(&t, 4096);
    const bool r = bp_grupo_opaco(doc, &t, bp_dict_get_resolved(doc, &t, dic, "Resources"), &pocos, 0, true);
    bp_arena_free(&t);
    return r;
}

/* ¿Es el alfa del formulario o mosaico stm su forma? Sin nada translúcido, aunque funda. Se recuerda en doc->ko_memo: 1, no; 2, sí. */
static bool bp_ko_alfa_es_forma(bp_doc *doc, const bp_val *stm) {
    const int num = stm->u.stream.obj_num;
    uint8_t *memo = num > 0 ? (uint8_t *)bp_grupo_tabla(doc, &doc->ko_memo, &doc->ko_memo_n, 1) : NULL;
    if (memo && num >= doc->ko_memo_n) memo = NULL;
    const int ya = memo ? __atomic_load_n(&memo[num], __ATOMIC_RELAXED) : 0;
    if (ya) return ya == 2;
    const bool r = bp_ko_recursos_opacos(doc, stm->u.stream.dict);
    if (memo && !bp_dec_dudar(doc)) __atomic_store_n(&memo[num], (uint8_t)(1 + r), __ATOMIC_RELAXED);
    return r;
}

/* ¿Pisa el formulario stm, objeto en curso de ko, la caja de alguno de los anteriores? Lo apunta con ellos. Donde no hay nada pintado, quitar lo que
 * tapa no cambia nada: da igual cuál sea su forma. */
static bool bp_ko_pisa(bp_ko *ko, const bp_val *stm, const bp_gstate *gs) {
    enum { MARGEN = 3 }; /* de los bordes, en píxeles */
    double t[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY}, *const p = ko->pintado;
    bp_form_bbox_screen_bounds(ko->doc, ko->arena, stm->u.stream.dict, gs->ctm, 0, 0, &t[0], &t[1], &t[2], &t[3]);
    bp_ko_acotar(ko, t, MARGEN);
    const bool vacio = !(p[0] < p[2]), pisa = !vacio && t[0] - MARGEN < p[2] && t[2] + MARGEN > p[0] && t[1] - MARGEN < p[3] && t[3] + MARGEN > p[1];
    for (int k = 0; k < 2; k++) {
        p[k] = vacio ? t[k] - MARGEN : fmin(p[k], t[k] - MARGEN);
        p[2 + k] = vacio ? t[2 + k] + MARGEN : fmax(p[2 + k], t[2 + k] + MARGEN);
    }
    ko->en_caja = true;
    return pisa;
}

/* Se vuelve a pintar el objeto en o->surf sin opacidad (bp_ko_solo_forma), y después bp_ko_silueta_acabar.
 * Todo empieza como la primera vez, para que los bordes de la forma sean los del dibujo. Con mosaicos y Type 3
 * el coste interior solo se sabe al pintarlos: manda el tope de formas aunque quepan los grupos de la página.
 * Si no hay presupuesto o memoria, el alfa vale por la forma. */
static bool bp_ko_silueta_empezar(bp_ko *ko, size_t bytes, bp_ko_otra *o) {
    bp_doc *doc = ko->doc;
    bp_mg_libro.mal = true; /* gasta de lo suyo y deja lo demás como estaba */
    if (bp_cota_pagina.tramas) {
        /* La cota de la página ya incluye las superficies y el contenido. Cobrarlos otra vez aquí
         * agotaría antes una ventana donde el grupo ocupa más. El coste interior sí tiene su tope. */
        if (bp_cupo.formas >= bp_cupo.tope) return false;
        bp_cupo.usos++;
    } else {
        const size_t n = ko->acotado ? (size_t)(ko->suya[2] - ko->suya[0]) * (size_t)(ko->suya[3] - ko->suya[1]) : (size_t)ko->elem.w * (size_t)ko->elem.h;
        if (!bp_grupos_cobrar_de(&bp_cupo.formas, n + bytes)) return false;
    }
    if (!ko->hoja) ko->hoja = (float *)calloc((size_t)ko->elem.w * (size_t)ko->elem.h * 4u, sizeof(float));
    if (!ko->hoja) {
        bp_pintura_dudosa();
        return false;
    }
    o->surf = ko->elem;
    o->surf.rgba = ko->hoja;
    o->solo = bp_ko_solo;
    o->gasto = bp_ko_gastado(doc);
    o->cupos = bp_ko_cupos_ahora();
    o->herencias = bp_hc_ahora();
    o->directos = bp_form_n_directos;
    o->movidos = bp_vt_n_movidos;
    o->trozos = bp_vt_trozos;
    memcpy(o->de, bp_form_directos, sizeof(o->de));
    if (!bp_grupo_en_pasada) { /* si no, el trabajo se doblaría con cada nivel */
        bp_form_n_directos = ko->directos;
        bp_memo_volver(ko->memo);
    }
    bp_vt_n_movidos = ko->movidos;
    bp_vt_trozos = ko->trozos;
    bp_ko_gasto_poner(doc, &ko->gasto);
    bp_ko_cupos_poner(&ko->cupos);
    bp_hc.gastado = ko->cupos.herencias;
    bp_hc.px = ko->cupos.her_px;
    bp_ko_solo = (bp_ko_sin){true, bp_smask_n};
    return true;
}

/* El formulario de un Do solo necesita su silueta si tapa algo y puede llevar opacidad dentro. */
static bool bp_ko_silueta_formulario(bp_ko *ko, bp_res_cache *rc, const bp_val *res, const char *nombre, const bp_gstate *gs, bp_ko_otra *o) {
    bp_doc *doc = ko->doc;
    if (bp_cota_pagina.formas <= 0 || bp_ko_solo_forma()) return false;
    const bp_val *stm = bp_res_lookup(rc, doc, ko->arena, res, "XObject", nombre);
    if (!stm || stm->type != BP_VAL_STREAM || !bp_val_is_name(bp_dict_get_resolved(doc, ko->arena, stm->u.stream.dict, "Subtype"), "Form") ||
        (doc->oc_hay && !bp_oc_visible(doc, ko->arena, bp_dict_get(stm->u.stream.dict, "OC")))) return false;
    if (!bp_ko_pisa(ko, stm, gs) || bp_grupo_knockout_sobra(doc, stm) || bp_ko_alfa_es_forma(doc, stm)) return false;
    return bp_ko_silueta_empezar(ko, stm->u.stream.data_len, o);
}

/* Solo el mosaico o la cadena que el intérprete del knockout pinta directamente en su objeto. Dentro de un
 * formulario, una celda o un glifo se repite el contenido de fuera, una sola vez, por toda su silueta. */
static bool bp_ko_trama(const bp_surface *surf, const bp_func_cache *fc) {
    const bp_ko *ko = bp_ko_actual;
    return ko && surf == &ko->elem && fc == ko->fc && bp_cota_pagina.formas > 0 && !bp_cota_pagina.sin_directas && !bp_ko_solo.en &&
           (ko->pintado[0] < ko->pintado[2] || ko->partes) && bp_cupo.formas < bp_cupo.tope;
}

/* Solo el exceso de la segunda pasada, sin que ahorrar en una cuenta dé margen en otra.
 * También con contadores sin signo (copias, bytes de Type 3), de ahí la conversión antes de restar. */
static inline double bp_ko_mas(double gastado, double cubierto) {
    return gastado > cubierto ? gastado - cubierto : 0.0;
}

/* Con mosaicos o glifos, la cota ya incluye repetir los grupos y cada presupuesto del color acota
 * también una repetición del mismo trabajo. Cobrarlo entero otra vez en píxeles de la ventana cortaba
 * antes que en la página, aun con la misma celda. La cuenta de formas pone tope a lo que la segunda
 * pasada gaste de más. Al salir, todo queda como tras la primera. */
static void bp_ko_silueta_acabar(bp_ko *ko, const bp_ko_otra *o) {
    bp_doc *doc = ko->doc;
    bp_ko_solo = o->solo;
    const bp_ko_gasto g = bp_ko_gastado(doc);
    const bp_ko_gasto *a = bp_cota_pagina.tramas ? &o->gasto : &ko->gasto;
    const bp_ko_cupos *c = bp_cota_pagina.tramas ? &o->cupos : &ko->cupos;
    const double parte = (bp_ko_mas(g.inl, a->inl) + bp_ko_mas(g.patrones, a->patrones)) / BP_INL_MAX_PINTURA +
                         bp_ko_mas(g.rt, a->rt) / (double)bp_rt_cupo.tope + bp_ko_mas(bp_hc.gastado, c->herencias) / BP_HER_TRABAJO +
                         bp_ko_mas(bp_hc.px, c->her_px) / (double)(bp_cupo.her_px + BP_HER_PX_MIN) +
                         bp_ko_mas(a->texto, g.texto) / KF_MAX_PINTURA + bp_ko_mas(a->sueltas, g.sueltas) / KF_MAX_SUELTAS +
                         bp_ko_mas(g.bytes, a->bytes) / (double)bp_dec_para(doc, 0) +
                         bp_ko_mas(g.copias, a->copias) / BP_FORM_HOJAS_COPIAS + bp_ko_mas(g.hojas, a->hojas) / BP_FORM_HOJAS_TOPE +
                         bp_ko_mas(a->t3.glifos, g.t3.glifos) / BP_T3_PRESUPUESTO + bp_ko_mas(a->t3.bytes, g.t3.bytes) / BP_T3_BYTES +
                         bp_ko_mas(g.imagenes, a->imagenes) / (double)BP_DEC_IMAGENES + bp_ko_mas(g.capas, a->capas) / (double)BP_OC_BYTES +
                         bp_ko_mas(g.pasos_capas, a->pasos_capas) / (double)BP_OC_PASOS + bp_ko_mas(g.rehechas, a->rehechas) / BP_MEMO_REPETIR +
                         bp_ko_mas(a->pasos, g.pasos) / (double)KF_MAX_PASOS + bp_ko_mas(a->baratas, g.baratas) / (double)KF_MAX_PASOS;
    bp_cupo.formas += (int64_t)(parte * (double)bp_cupo.tope + bp_ko_mas(g.guiones, a->guiones) + bp_ko_mas(bp_cupo.grupos, c->grupos) +
                               bp_ko_mas(bp_cupo.heredados, c->heredados) + bp_ko_mas(bp_cupo.smask, c->smask));
    if (bp_cota_pagina.tramas) {
        /* En un objeto con varias partes, lo pagado por una no se descuenta otra vez en la siguiente. */
        ko->gasto = o->gasto;
        ko->cupos = o->cupos;
    }
    bp_ko_gasto_poner(doc, &o->gasto);
    bp_ko_cupos_poner(&o->cupos);
    bp_hc_volver(&o->herencias);
    memcpy(bp_form_directos, o->de, sizeof(o->de));
    bp_form_n_directos = o->directos;
    bp_vt_n_movidos = o->movidos;
    bp_vt_trozos = o->trozos;
    bp_ko_actual = ko;
    ko->silueta = o->surf.rgba;
}

/* Después: devuelve el estado gráfico y compone el objeto (ko->elem) en el grupo, que deja limpio para el
 * siguiente. false si se acabó el presupuesto (ko->agotado). */
static bool bp_ko_componer(bp_ko *ko, bp_gstate *gs, const bp_val *res, bp_mascara_imagen mascara) {
    gs->fill_alpha = ko->ca;
    gs->stroke_alpha = ko->CA;
    gs->bm = ko->bm;
    gs->smask_dict = ko->smask;
    gs->ko_partes = false;
    const int toda[4] = {0, 0, ko->grupo->w, ko->grupo->h};
    if ((ko->letras || ko->medida) && !ko->silueta) ko->acotado = true;
    const bool hecho = bp_ko_fundir(ko, gs, ko->q, toda, res, mascara);
    ko->silueta = NULL;
    if (!ko->en_caja) { /* no es un formulario: puede estar en todo el grupo */
        ko->pintado[0] = ko->pintado[1] = 0.0;
        ko->pintado[2] = ko->grupo->w;
        ko->pintado[3] = ko->grupo->h;
    }
    ko->en_caja = false;
    return hecho;
}

/* bp_relleno_trazo en un grupo knockout, con /ca y /CA distintos: el relleno se compone solo, y el trazo, detrás. */
static void bp_ko_relleno_trazo(bp_res_cache *rc, const bp_val *resources, const bp_gstate *gs, bp_path *path,
                                bool even_odd, bp_mat base_ctm) {
    bp_ko *ko = bp_ko_actual;
    bp_gstate g = *gs;
    g.ko_partes = false;
    bp_path_asentar(path);
    int caja[4];
    bp_paint_fill(ko->doc, ko->arena, rc, ko->fc, resources, &g, path, even_odd, base_ctm, &ko->elem, ko->num_threads,
                  ko->depth);
    bp_caja_ruta(path, g.ctm, ko->elem.w, ko->elem.h, caja);
    if (!bp_ko_fundir(ko, &g, ko->ca, caja, resources, BP_IM_SIN_MASCARA)) return;
    ko->silueta = NULL;
    bp_trazo_color(ko->doc, ko->arena, rc, ko->fc, resources, &g, path, &base_ctm, &ko->elem, ko->num_threads, ko->depth);
    bp_caja_trazo(path, &g, &ko->elem, caja);
    bp_ko_fundir(ko, &g, ko->CA, caja, resources, BP_IM_SIN_MASCARA);
    ko->silueta = NULL;
}

/* Quita del píxel g de un grupo no aislado la contribución de su fondo (11.4.8); a es su alfa sin el fondo. */
static inline void bp_grupo_quitar_fondo_px(float g[4], const float fondo[4], float a) {
    if (a <= 1e-7f) {
        g[0] = g[1] = g[2] = g[3] = 0.0f;
        return;
    }
    if (a > 1.0f) a = 1.0f;
    const float k = fondo[3] / a - fondo[3];
    for (int c = 0; c < 3; c++) g[c] = bp_clampf(g[c] + (g[c] - fondo[c]) * k, 0.0f, 1.0f);
    g[3] = a;
}

/* Quita del grupo no aislado g la contribución de su fondo. ag: alfa del grupo sin el fondo, con
 * paso paso_ag entre píxeles. */
static void bp_grupo_quitar_fondo(float *g, const float *fondo, const float *ag, size_t paso_ag, size_t n) {
    for (size_t i = 0; i < n; i++, g += 4, fondo += 4) {
        bp_grupo_quitar_fondo_px(g, fondo, ag[i * paso_ag]);
    }
}

/* Lo que se hace con todos los píxeles de un grupo no aislado de tw x th antes y después de dibujarlo, por trozos de filas. */
typedef struct bp_grupo_filas {
    float *g;
    const float *fondo; /* su primer píxel, de paso píxeles por fila */
    size_t paso;
    float *copia;    /* antes: otra copia del fondo, sin huecos entre filas, o NULL */
    const float *ag; /* después: como en bp_grupo_quitar_fondo; NULL, antes */
    size_t paso_ag;
    int tw, th;
} bp_grupo_filas;
enum { BP_GRUPO_TROZO = 32 }; /* filas */
enum { BP_GRUPO_TRAMOS = 16 }; /* como mucho, de un grupo que no cabe entero (bp_grupo_pintar): cada uno lee también los formularios de dentro */

static void bp_grupo_filas_trozo(void *arg, int k) {
    const bp_grupo_filas *f = (const bp_grupo_filas *)arg;
    const size_t tw = (size_t)f->tw;
    const int y0 = k * BP_GRUPO_TROZO, y1 = y0 + BP_GRUPO_TROZO < f->th ? y0 + BP_GRUPO_TROZO : f->th;
    for (int y = y0; y < y1; y++) {
        const float *de = f->fondo + (size_t)y * f->paso * 4u;
        const size_t en = (size_t)y * tw;
        if (f->ag) {
            bp_grupo_quitar_fondo(f->g + 4u * en, de, f->ag + en * f->paso_ag, f->paso_ag, tw);
            continue;
        }
        if (f->copia) memcpy(f->copia + 4u * en, de, tw * 4u * sizeof(float));
        memcpy(f->g + 4u * en, de, tw * 4u * sizeof(float));
    }
}

static void bp_grupo_por_filas(bp_grupo_filas *f, int num_threads) {
    const int nt = (size_t)f->tw * (size_t)f->th < 16384u ? 1 : num_threads;
    bp_p_repartir(bp_grupo_filas_trozo, f, (f->th + BP_GRUPO_TROZO - 1) / BP_GRUPO_TROZO, nt);
}

/* El fondo de un grupo no aislado, los tw x th píxeles de f, de paso píxeles por fila. */
enum { BP_FONDO_MIXTO, BP_FONDO_VACIO, BP_FONDO_OPACO };
static int bp_grupo_fondo(const float *f, size_t paso, int tw, int th) {
    const bool opaco = f[3] == 1.0f;
    if (!opaco && f[3] != 0.0f) return BP_FONDO_MIXTO;
    for (int y = 0; y < th; y++, f += paso * 4u) {
        int otro = 0;
        if (opaco) for (size_t i = 0; i < (size_t)tw; i++) otro |= f[4u * i + 3u] != 1.0f;
        else for (size_t i = 0; i < (size_t)tw * 4u; i++) otro |= f[i] != 0.0f;
        if (otro) return BP_FONDO_MIXTO;
    }
    return opaco ? BP_FONDO_OPACO : BP_FONDO_VACIO;
}

/* Lo que queda de pintura de texto (bp_kf_gastar), los bytes descodificados en la página y las texturas guardadas que han gastado
 * en grupos o en máscaras. */
typedef struct bp_grupo_leido {
    int64_t texto, bytes;
    unsigned texturas;
} bp_grupo_leido;
static bp_grupo_leido bp_grupo_leer_cupos(bp_doc *doc) {
    const bp_cuenta *const c = bp_cuenta_de(doc);
    return (bp_grupo_leido){__atomic_load_n(&c->pintura, __ATOMIC_RELAXED), __atomic_load_n(&c->dec_pagina, __ATOMIC_RELAXED),
                            bp_grupos_texturas + bp_smask_texturas};
}

/* Un grupo no aislado se acaba de dibujar sobre su fondo, desde antes, trabajo y rt, y la pasada aislada no haría falta: ¿se puede dejar la
 * página como si se hubiera hecho? Es que no si en ella se podría acabar un presupuesto, o si gastaría menos que la primera: las texturas que
 * esta ha guardado o pagado ya no gastan. marcas: las que había en bp_mg_libro. */
static bool bp_grupo_sobra_pasada(bp_doc *doc, const bp_form_cuenta *antes, int64_t trabajo, int64_t rt, const bp_grupo_leido *leido,
                                  int marcas) {
    const bp_grupo_leido ya = bp_grupo_leer_cupos(doc);
    if (leido->texto - ya.texto > ya.texto || ya.bytes - leido->bytes >= bp_dec_para(doc, ya.bytes) - 4096 || leido->texturas != ya.texturas) return false;
    const bp_form_gasto a = antes->gasto, b = bp_form_cuenta_abrir().gasto;
    const bp_form_gasto mas = {.grupos = b.grupos - a.grupos, .heredados = b.heredados - a.heredados, .smask = b.smask - a.smask,
                               .smask_tope = b.smask_tope - a.smask_tope, .formas = b.formas - a.formas};
    if ((bp_cota_pagina.formas <= 0 && (b.grupos + mas.grupos > bp_cupo.tope || b.heredados + mas.heredados > bp_cupo.tope)) || b.smask + mas.smask > bp_cupo.smask_tope ||
        b.inl != a.inl || b.patrones != a.patrones || b.guiones != a.guiones || b.trabajo != a.trabajo || b.repetidos != a.repetidos ||
        bp_rt_cupo.pintura != rt || bp_hc_ahora().gastado != antes->her.gastado || bp_dec_a_medias(doc) || bp_dec_agotada(doc)) return false;
    bp_form_gasto_poner(&mas, true);
    bp_cupo.trabajo += bp_cupo.trabajo - trabajo;
    bp_mg_libro.marcas += bp_mg_libro.marcas - marcas;
    return true;
}

/* bp_grupo_pintar en el rectángulo [ix0, ix1) x [iy0, iy1) de surf, con el contenido del grupo ya leído. false: no se ha pintado. */
static bool bp_grupo_tramo(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const uint8_t *fdata, size_t flen,
                           const bp_val *form_res, bp_mat form_ctm, const double caja[4], int ix0, int iy0, int ix1, int iy1, bp_vt_filas todo,
                           const bp_her_quien *quien, const float *smask_lum, const uint8_t *clip_mask,
                           float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads, int depth, int modo) {
    const int tw = ix1 - ix0, th = iy1 - iy0;
    const bool no_aislado = (modo & BP_GRUPO_NO_AISLADO) != 0, knockout = (modo & BP_GRUPO_KNOCKOUT) != 0;
    const size_t n = (size_t)tw * (size_t)th;
    float *g = (float *)calloc(n * 4u, sizeof(float));
    /* Nadie escribe en surf mientras se dibuja el grupo: su fondo se lee de ahí. El knockout lo quiere del tamaño del grupo. */
    const float *const inicial = no_aislado ? bp_ko_debajo(surf) : NULL;
    const float *const en_surf = (inicial ? inicial : surf->rgba) + ((size_t)iy0 * (size_t)surf->w + (size_t)ix0) * 4u;
    float *fondo = no_aislado && knockout ? (float *)malloc(n * 4u * sizeof(float)) : NULL;
    float *elem = knockout ? (float *)calloc(n * 4u, sizeof(float)) : NULL;
    float *alfa_g = no_aislado && knockout ? (float *)calloc(n, sizeof(float)) : NULL;
    const bool dentro = bp_grupo_en_pasada, dos = no_aislado && !knockout; /* dos: con la pasada aislada */
    int de = dos && !dentro && todo.y1 == 0 ? bp_grupo_fondo(en_surf, (size_t)surf->w, tw, th) : BP_FONDO_MIXTO;
    if ((de == BP_FONDO_VACIO && bp_vt.w != 0) || (de == BP_FONDO_OPACO && (bm != BP_BM_NORMAL || inicial))) de = BP_FONDO_MIXTO; /* inicial: se compone en otra superficie */
    float *iso = dos && de == BP_FONDO_MIXTO ? (float *)calloc(n * 4u, sizeof(float)) : NULL;
    bool hecho = g && (!no_aislado || (knockout ? fondo && alfa_g : de != BP_FONDO_MIXTO || iso != NULL)) && (!knockout || elem);
    if (!hecho) bp_pintura_dudosa(); /* se pintará sin ser un grupo */
    bp_surface gs_surf = *surf; /* con sus muestras por píxel */
    gs_surf.w = tw;
    gs_surf.h = th;
    gs_surf.rgba = g;
    bp_mat sub_ctm = form_ctm;
    sub_ctm.e -= (double)ix0;
    sub_ctm.f -= (double)iy0;
    bp_rs_memoria bordes = {.en_sitio = true, .x0 = ix0, .y0 = iy0, .bbox = caja, .bbox_ctm = sub_ctm}, primeros = bordes; /* de la pasada aislada y de la primera */
    if (hecho) {
        if (no_aislado && de != BP_FONDO_VACIO) {
            bp_grupo_filas f = {.g = g, .fondo = en_surf, .paso = (size_t)surf->w, .copia = fondo, .tw = tw, .th = th};
            bp_grupo_por_filas(&f, num_threads);
        }
        bp_ko ko = {.doc = doc, .arena = arena, .elem = gs_surf, .fondo = fondo, .alfa_g = alfa_g, .sigue = todo.y1 > 0 && iy0 > todo.y0,
                    .todo = (size_t)(todo.y1 - todo.y0) * (size_t)tw};
        ko.elem.rgba = elem;
        const bp_herencia *her = bp_her_semilla; /* lo recoge cada pasada */
        const int directos = bp_form_n_directos, marcas = bp_mg_libro.marcas;
        const unsigned memo = bp_memo_orden();
        const bp_form_cuenta cuenta = bp_form_cuenta_abrir();
        const int64_t trabajo = bp_cupo.trabajo, rt = bp_rt_cupo.pintura;
        const bp_grupo_leido leido = bp_grupo_leer_cupos(doc);
        bp_ko *const ko_fuera = bp_ko_actual;
        if (knockout && ko_fuera && !bp_ko_solo.en && !ko_fuera->silueta) { /* está limpia: con muchos niveles, solo una a la vez */
            free(ko_fuera->hoja);
            ko_fuera->hoja = NULL;
        }
        const bool en_ko = bp_ko_dentro;
        bp_ko_dentro |= knockout;
        bp_grupo_en_pasada = dentro || dos;
        bp_ko_semilla = knockout ? &ko : NULL;
        bp_rs_prestada = &primeros;
        bp_vt_tramo = todo;
        bp_sitio_grupo(doc, arena, form_stm, fdata, flen, form_res, sub_ctm, &gs_surf, surf, ix0, iy0, num_threads, depth + 1);
        bp_rs_prestada = NULL;
        bp_ko_semilla = NULL;
        bool sin_memoria = false; /* para la pasada aislada */
        if (de == BP_FONDO_OPACO && (primeros.n > 0 || !bp_grupo_sobra_pasada(doc, &cuenta, trabajo, rt, &leido, marcas))) {
            de = BP_FONDO_MIXTO;
            if (!ko.agotado && !(iso = (float *)calloc(n * 4u, sizeof(float)))) sin_memoria = true;
        }
        if (de == BP_FONDO_VACIO) { /* lo mismo que la pasada aislada (11.4.8 con a0 = 0) */
            const bool sobra = bp_grupo_sobra_pasada(doc, &cuenta, trabajo, rt, &leido, marcas);
            if (!sobra || primeros.n > 0) iso = (float *)calloc(n * 4u, sizeof(float));
            if (sobra) { /* sus bordes son los de esta */
                const bp_rs_memoria esta = primeros;
                primeros = bordes;
                bordes = esta;
                if (iso) memcpy(iso, g, n * 4u * sizeof(float));
                else bordes.n = 0; /* sin memoria para juntarlos con otros */
                if (!iso && primeros.n + esta.n > 0) bp_pintura_dudosa();
            } else {
                de = BP_FONDO_MIXTO;
                if (!iso) sin_memoria = true;
            }
        }
        if (sin_memoria) {
            ko.agotado = true;
            bp_pintura_dudosa(); /* se pintará sin ser un grupo */
        }
        if (dos && de == BP_FONDO_MIXTO && !ko.agotado) { /* el mismo contenido aislado: su alfa es el del grupo sin el fondo */
            /* Con los bordes de la otra pasada: un formulario que allí se dibujó directo, aquí también. En un grupo dentro de
             * otro no se repite, porque el trabajo se doblaría con cada nivel. */
            if (!dentro) {
                bp_form_n_directos = directos;
                bp_memo_volver(memo);
            }
            bp_surface iso_surf = gs_surf;
            iso_surf.rgba = iso;
            bp_her_semilla = her;
            bp_rs_prestada = &bordes;
            bp_vt_tramo = todo;
            bp_sitio_grupo(doc, arena, form_stm, fdata, flen, form_res, sub_ctm, &iso_surf, surf, ix0, iy0, num_threads, depth + 1);
            bp_rs_prestada = NULL;
        }
        bp_grupo_en_pasada = dentro;
        free(ko.hoja);
        bp_ko_actual = ko_fuera;
        bp_ko_dentro = en_ko;
        hecho = !ko.agotado;
    }
    if (hecho) {
        /* Sobre un fondo opaco c0 no hay que quitarlo: con la opacidad que sea, a, la del grupo sin él y el peso w de la composición, sale
         * c0 + w * (g - c0), que es g puesto encima como si fuera opaco (11.4.8 con a0 = 1). */
        if (no_aislado && de != BP_FONDO_OPACO) {
            bp_grupo_filas f = {.g = g, .fondo = en_surf, .paso = (size_t)surf->w, .tw = tw, .th = th,
                                .ag = knockout ? alfa_g : (de == BP_FONDO_VACIO ? g : iso) + 3, .paso_ag = knockout ? 1u : 4u};
            bp_grupo_por_filas(&f, num_threads);
        }
        bordes.imagen |= primeros.imagen;
        bp_recorte rec;
        double borde[4];
        memcpy(borde, caja, sizeof(borde));
        if (bordes.imagen && quien) bp_ib_ensanchar_bbox(quien->gs, &bordes, surf, borde);
        if (bp_recorte_de_caja(borde, sub_ctm, tw, th, &rec)) bp_recorte_filas(&gs_surf, &rec, 0, tw, 0, th);
        clip_mask = bp_form_clip_de(surf, &bordes, quien, clip_mask);
        const bool suave = bp_rs_componer(&bordes, iso, &gs_surf, surf, ix0, iy0);
        bp_form_poner(surf, &gs_surf, ix0, iy0, smask_lum, clip_mask, alpha, bm, num_threads);
        if (suave) bp_rs_patron_acabar();
    }
    bp_rs_memoria_soltar(&bordes);
    bp_rs_memoria_soltar(&primeros);
    free(g);
    free(fondo);
    free(elem);
    free(alfa_g);
    free(iso);
    return hecho;
}

/* Dibuja el formulario form_stm como grupo no aislado o knockout (modo de bp_grupo_modo) y lo compone en surf con
 * smask_lum, clip_mask, alpha y bm. Se dibuja en el rectángulo de surf que cubre su /BBox (caja; en surf, sx0..sy1) y se recorta a
 * ella, como la ruta directa de bp_render_form_xobject_ex. false si no se ha hecho nada (sin presupuesto o sin
 * memoria): el llamador sigue por el camino de siempre. */
static bool bp_grupo_pintar(bp_doc *doc, bp_arena *arena, const bp_val *form_stm, const bp_val *form_res,
                            bp_mat form_ctm, const double caja[4], double sx0, double sy0, double sx1, double sy1,
                            const bp_her_quien *quien, const float *smask_lum, const uint8_t *clip_mask,
                            float alpha, bp_blend_mode bm, bp_surface *surf, int num_threads, int depth, int modo) {
    if (!surf->rgba || surf->premul) return false;
    int ix0 = (int)floor(bp_clampd(sx0, -2.0, surf->w + 2.0)) - 1;
    int iy0 = (int)floor(bp_clampd(sy0, -2.0, surf->h + 2.0)) - 1;
    int ix1 = (int)ceil(bp_clampd(sx1, -2.0, surf->w + 2.0)) + 1;
    int iy1 = (int)ceil(bp_clampd(sy1, -2.0, surf->h + 2.0)) + 1;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > surf->w) ix1 = surf->w;
    if (iy1 > surf->h) iy1 = surf->h;
    const int tw = ix1 - ix0, th = iy1 - iy0;
    if (tw <= 0 || th <= 0) return true;
    const bool no_aislado = (modo & BP_GRUPO_NO_AISLADO) != 0, knockout = (modo & BP_GRUPO_KNOCKOUT) != 0;
    const size_t n = (size_t)tw * (size_t)th;
    if (knockout) bp_cota_formas(); /* antes de gastar */
    /* Superficies RGBA de n píxeles: el grupo y el fondo con la pasada aislada o el objeto del knockout. */
    const size_t ancho = (no_aislado ? 3u : 2u) * (size_t)tw * 4u * sizeof(float), cuarto = doc->mem_budget_bytes / 4u;
    /* Si pasan de un cuarto del presupuesto, por tramos de filas: el contenido se lee en cada uno. */
    const int filas = doc->mem_budget_bytes == 0 || ancho * (size_t)th <= cuarto ? th
                      : cuarto / ancho > BP_GRUPO_TROZO ? (int)(cuarto / ancho) : BP_GRUPO_TROZO;
    const size_t tramos = (size_t)((th + filas - 1) / filas);
    if (tramos > BP_GRUPO_TRAMOS) return false;
    const size_t pasadas = no_aislado && !knockout ? 2u : 1u;
    /* Los que heredan sus /Resources no son grupos: por muchos que haya, a los que sí lo son les queda lo suyo. */
    int64_t *cuenta = bp_grupo_dic(doc, arena, form_stm->u.stream.dict) || bp_dict_get(form_stm->u.stream.dict, "Resources")
        ? &bp_cupo.grupos : &bp_cupo.heredados;
    if (!bp_grupos_cobrar_de(cuenta, pasadas * bp_grupo_pixeles(surf, sx0, sy0, sx1, sy1, n))) return false;
    size_t flen = 0;
    uint8_t *fdata = bp_sitio_leer(doc, arena, form_stm, bp_her_semilla, &flen);
    if (flen == 0) { /* sin contenido el grupo es transparente */
        free(fdata);
        return true;
    }
    if (!bp_grupos_cobrar_de(cuenta, tramos * pasadas * flen)) {
        free(fdata);
        return false;
    }
    const bp_herencia *her = bp_her_semilla; /* la recoge cada tramo */
    const int directos = bp_form_n_directos, repetidos = bp_form_n_repetidos, movidos = bp_vt_n_movidos, trozos = bp_vt_trozos;
    const int64_t grupos = bp_cupo.grupos, heredados = bp_cupo.heredados, formas = bp_cupo.formas;
    const unsigned memo = bp_memo_orden();
    const bool cobra = tramos > 1 && (bp_vt.w == 0 || bp_vt_en_tramo); /* cada tramo, como el entero, y se agota donde él */
    const bp_vt_apuntes libro = bp_vt_libro;
    int salidos[BP_FORM_DIRECTOS], n_salidos = 0, reps = repetidos; /* lo que apuntan entre todos: el último puede no verlo */
    int64_t mas_grupos = 0, mas_heredados = 0, mas_formas = 0; /* lo del tramo que más gasta: lo menos que se cobra */
    if (cobra) memset(&bp_vt_libro, 0, sizeof(bp_vt_libro));
    const bp_vt_filas todo = tramos > 1 ? (bp_vt_filas){iy0, iy1} : (bp_vt_filas){0, 0};
    bool hecho = true;
    for (int y = iy0; y < iy1 && hecho; y += filas) {
        bp_her_semilla = her;
        if (y > iy0) bp_mg_libro.mal = true;
        if (y > iy0 && !bp_grupo_en_pasada) { /* cada tramo decide lo mismo que el primero */
            bp_form_n_directos = directos;
            bp_form_n_repetidos = repetidos;
            bp_memo_volver(memo);
        }
        if (tramos > 1) {
            bp_vt_n_movidos = movidos;
            bp_vt_trozos = trozos;
        }
        if (cobra) {
            bp_cupo.grupos = grupos;
            bp_cupo.heredados = heredados;
            bp_cupo.formas = formas;
            bp_vt_anotar(y == iy0);
        }
        hecho = bp_grupo_tramo(doc, arena, form_stm, fdata, flen, form_res, form_ctm, caja, ix0, y, ix1, y + filas < iy1 ? y + filas : iy1, todo,
                               quien, smask_lum, clip_mask, alpha, bm, surf, num_threads, depth, modo);
        if (!hecho && y > iy0) hecho = true; /* sin memoria a medias: lo ya pintado no se repite */
        for (int k = directos; tramos > 1 && k < bp_form_n_directos; k++) {
            int veces = 0; /* alguno puede ir dos (bp_form_marcar_otra) */
            for (int j = directos; j <= k; j++) veces += bp_form_directos[j] == bp_form_directos[k];
            for (int j = 0; j < n_salidos; j++) veces -= salidos[j] == bp_form_directos[k];
            if (veces > 0 && directos + n_salidos < BP_FORM_DIRECTOS) salidos[n_salidos++] = bp_form_directos[k];
        }
        if (bp_form_n_repetidos > reps) reps = bp_form_n_repetidos;
        if (cobra) {
            bp_vt_anotar(false);
            if (bp_cupo.grupos - grupos > mas_grupos) mas_grupos = bp_cupo.grupos - grupos;
            if (bp_cupo.heredados - heredados > mas_heredados) mas_heredados = bp_cupo.heredados - heredados;
            if (bp_cupo.formas - formas > mas_formas) mas_formas = bp_cupo.formas - formas;
        }
    }
    if (cobra) {
        const bp_vt_gasto suma = bp_vt_libro.suma;
        bp_cupo.grupos = grupos + (suma.grupos > mas_grupos ? suma.grupos : mas_grupos);
        bp_cupo.heredados = heredados + (suma.heredados > mas_heredados ? suma.heredados : mas_heredados);
        bp_cupo.formas = formas + (suma.formas > mas_formas ? suma.formas : mas_formas);
        bp_vt_libro = libro;
    }
    if (tramos > 1) {
        memcpy(bp_form_directos + directos, salidos, (size_t)n_salidos * sizeof(int));
        bp_form_n_directos = directos + n_salidos;
        bp_form_n_repetidos = reps;
    }
    free(fdata);
    return hecho;
}
