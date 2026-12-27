/* SPDX-License-Identifier: AGPL-3.0-only */
/* Formularios hoja colocados en la página: directos (Kripta Studios, 2026-12-25; ISO 32000-1, 8.10.1). Incluido por bp_render.c.
 *
 * Un formulario se dibuja en una textura para no repetir su contenido en cada copia, pero la página la lee con una sola toma por
 * píxel: girado, los bordes y las líneas finas se emborronan. Una hoja, un dibujo suelto de pocos trayectos y sombreados, cuesta poco
 * de repetir: girada y con cierto tamaño, va directa, a la densidad de la página, como si su contenido estuviera en ella. Lo deciden
 * la copia y su contenido, no lo que haya antes, para que salga igual con cualquier reparto en hilos, bandas o ventanas. De ese
 * tamaño caben pocas en una página; si se amontonan 16 páginas de ellas, 256 KiB de contenido o el trabajo de más abajo, las demás
 * van por la textura. */
#define BP_FORM_HOJA_BYTES 65536u    /* con más contenido, por su textura */
#define BP_FORM_HOJA_PINTADOS 8      /* con más rellenos, trazos, recortes y sombreados, también */
#define BP_FORM_HOJA_PARTE 32.0      /* la caja de la copia ocupa al menos esta parte de la página */
#define BP_FORM_HOJAS_TOPE 16.0      /* en páginas; una vale por BP_FORM_HOJAS_BYTES de contenido */
#define BP_FORM_HOJAS_BYTES 16384.0
/* El área exacta de un trazo (kripta_trazo_area.inc) mira en cada fila los tramos que la cruzan, y cada cruce entre dos la parte
 * varias veces: entre 4 y 10 microsegundos por par contado aquí. Los topes salen del contenido, no de lo que se tarda, para que el
 * dibujo no dependa de la máquina, de los hilos ni de la ventana. */
#define BP_FORM_HOJAS_TRAMOS 8192u   /* entre todas las de la página */
#define BP_FORM_HOJAS_CRUCES 4096u   /* y pares de tramos de un mismo trazo cuyas cajas se pisan: los que pueden cruzarse */
#define BP_FORM_HOJA_CURVA 8         /* los tramos en que se parte una curva para contar */
#define BP_FORM_HOJA_CAJAS 1024      /* con más rectas o curvas en un trazo, por su textura */
#define BP_FORM_HOJA_MIRADAS 262144u /* también si hay que comparar más pares para contarlos, que cuesta */
#define BP_FORM_HOJAS_COPIAS 256u    /* las copias de la página que se miran: leer cada formulario también cuesta */
static _Thread_local double bp_form_hojas; /* lo gastado en la página en curso */
static _Thread_local uint32_t bp_form_hojas_tramos, bp_form_hojas_cruces, bp_form_hojas_copias;

/* Las cajas de los tramos del trayecto en curso, sin transformar: que dos se pisen no depende de la matriz de la copia. */
typedef struct bp_hoja_cajas {
    double caja[BP_FORM_HOJA_CAJAS][4];                    /* de cada recta o curva: x0, y0, x1, y1 */
    double trozo[BP_FORM_HOJA_CAJAS][BP_FORM_HOJA_CURVA][4]; /* de cada tramo suyo */
    int trozos[BP_FORM_HOJA_CAJAS];
    double x, y, ix, iy; /* el punto actual y el inicio del subtrayecto */
    int n;
    uint32_t pisan;           /* sus pares que se pisan; al llegar al tope no se cuenta más */
    uint32_t tramos, miradas; /* de todos los trayectos */
    uint32_t cruces;          /* de los que se trazan */
} bp_hoja_cajas;

static inline bool bp_hoja_pisan(const double *a, const double *b) {
    return (a[0] < b[2]) & (b[0] < a[2]) & (a[1] < b[3]) & (b[1] < a[3]);
}

/* Añade la recta (np 1) o la curva (3) que va del punto actual al último de p. */
static void bp_hoja_tramo(bp_hoja_cajas *h, const double *p, int np) {
    const int trozos = np > 1 ? BP_FORM_HOJA_CURVA : 1;
    h->tramos += (uint32_t)trozos;
    h->miradas += (uint32_t)h->n;
    if (h->n == BP_FORM_HOJA_CAJAS || h->miradas > BP_FORM_HOJA_MIRADAS) h->pisan = UINT32_MAX;
    if (h->pisan > BP_FORM_HOJAS_CRUCES) return;
    double *c = h->caja[h->n], (*t)[4] = h->trozo[h->n], ax = h->x, ay = h->y;
    for (int i = 0; i < trozos; i++) {
        double x = p[2 * np - 2], y = p[2 * np - 1];
        if (i + 1 < trozos) {
            const double u = (double)(i + 1) / trozos, w = 1.0 - u, k0 = w * w * w, k1 = 3.0 * w * w * u, k2 = 3.0 * w * u * u;
            x = k0 * h->x + k1 * p[0] + k2 * p[2] + u * u * u * p[4];
            y = k0 * h->y + k1 * p[1] + k2 * p[3] + u * u * u * p[5];
        }
        t[i][0] = fmin(ax, x);
        t[i][1] = fmin(ay, y);
        t[i][2] = fmax(ax, x);
        t[i][3] = fmax(ay, y);
        for (int k = 0; k < 4; k++) c[k] = i == 0 ? t[i][k] : k < 2 ? fmin(c[k], t[i][k]) : fmax(c[k], t[i][k]);
        ax = x;
        ay = y;
    }
    for (int i = 0; i < h->n; i++) {
        if (!bp_hoja_pisan(c, h->caja[i])) continue;
        for (int j = 0; j < trozos; j++) {
            for (int k = 0; bp_hoja_pisan(t[j], h->caja[i]) && k < h->trozos[i]; k++) h->pisan += bp_hoja_pisan(t[j], h->trozo[i][k]);
        }
        if (h->pisan > BP_FORM_HOJAS_CRUCES) return;
    }
    h->trozos[h->n++] = trozos;
    h->x = ax;
    h->y = ay;
}

/* ¿Acaba ahí una palabra para el motor? Un blanco (también el nulo, que cierra la cadena) o un delimitador (7.2.2). */
static inline bool bp_hoja_separa(uint8_t c) { return strchr("\t\n\f\r /%()<>[]{}", c) != NULL; }

/* Un operador, con sus nv operandos: los de trayecto lo alargan y los que lo pintan lo acaban. false si un trazo tiene demasiados
 * cruces, si el formulario tiene demasiados tramos o si a un trayecto le faltan o le sobran operandos. */
static bool bp_hoja_operador(bp_hoja_cajas *h, const char *op, const double *v, int nv) {
    const bool solo = op[2] == ' ', re = op[1] == 'r' && op[2] == 'e';
    const int pide = re || (solo && (op[1] == 'v' || op[1] == 'y')) ? 4 : solo && op[1] == 'c' ? 6 : solo && (op[1] == 'm' || op[1] == 'l') ? 2 : 0;
    if (pide > 0 && nv != pide) return false;
    if (re) {
        const double e[8] = {v[0] + v[2], v[1], v[0] + v[2], v[1] + v[3], v[0], v[1] + v[3], v[0], v[1]};
        h->x = h->ix = v[0];
        h->y = h->iy = v[1];
        for (int i = 0; i < 4; i++) bp_hoja_tramo(h, e + 2 * i, 1);
        return true;
    }
    if (solo && op[1] == 'm') {
        h->x = h->ix = v[0];
        h->y = h->iy = v[1];
    } else if (solo && op[1] == 'l') {
        bp_hoja_tramo(h, v, 1);
    } else if (solo && op[1] == 'c') {
        bp_hoja_tramo(h, v, 3);
    } else if (solo && (op[1] == 'v' || op[1] == 'y')) { /* el control que falta es el punto actual o el último */
        const double e[6] = {op[1] == 'v' ? h->x : v[0], op[1] == 'v' ? h->y : v[1], op[1] == 'v' ? v[0] : v[2],
                             op[1] == 'v' ? v[1] : v[3], v[2], v[3]};
        bp_hoja_tramo(h, e, 3);
    }
    if ((solo && (op[1] == 'h' || op[1] == 's')) || op[1] == 'b') {
        const double e[2] = {h->ix, h->iy};
        bp_hoja_tramo(h, e, 1);
    }
    const bool trazo = (solo && (op[1] == 'S' || op[1] == 's')) || op[1] == 'B' || op[1] == 'b';
    if (trazo) {
        if (h->pisan > BP_FORM_HOJAS_CRUCES - h->cruces) return false;
        h->cruces += h->pisan;
    }
    if (trazo || (op[1] == 'f' || op[1] == 'F' || (solo && op[1] == 'n'))) h->n = 0, h->pisan = 0;
    return h->tramos <= BP_FORM_HOJAS_TRAMOS;
}

/* ¿Son solo trayectos, colores y sombreados, y pocos? Nada que traiga otro contenido (Do, texto, patrones, estados
 * gráficos con máscara, imágenes) ni que cambie la opacidad. En sh, si usa sombreados; en h, los tramos y cruces. */
static bool bp_form_hoja_sencilla(const uint8_t *d, size_t n, bool *sh, bp_hoja_cajas *h) {
    static const char trayecto[] = " q Q cm w J j M i ri m l c v y h re n g G rg RG k K cs CS sc SC scn SCN ";
    static const char pinta[] = " S s f F f* B B* b b* W W* sh ";
    int pintados = 0, nv = 0;
    double v[6] = {0.0}; /* los últimos operandos */
    *sh = false;
    bool nombre = false; /* el último operando es un nombre: con scn, un patrón */
    for (size_t i = 0; i < n;) {
        const uint8_t c = d[i];
        if (c <= ' ' && bp_hoja_separa(c)) {
            i++;
        } else if (c == '%') {
            while (i < n && d[i] != '\n' && d[i] != '\r') i++;
        } else if (c == '/' || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') { /* un número, o el nombre de un sombreado */
            nombre = c == '/';
            const size_t i0 = i;
            for (i++; i < n && d[i] > ' ' && !strchr("/%()<>[]{}", d[i]) && (c == '/' || !isalpha(d[i])); i++) {}
            if (nv == 6) return false; /* más operandos de los que lleva ningún trayecto; un nombre cuenta, como en el motor */
            if (nombre) {
                nv++;
            } else {
                bool cifras;
                const uint8_t *q = bp_leer_numero(d + i0, d + n, &v[nv++], &cifras);
                if (!cifras || (q < d + n && !bp_hoja_separa(*q)) || !(fabs(v[nv - 1]) <= 1e9)) return false; /* 1-2 y 3l son raros */
                i = (size_t)(q - d);
            }
        } else {
            char op[6] = " ";
            int l = 1;
            for (; i < n && l < 4 && (isalpha(d[i]) || d[i] == '*'); i++) op[l++] = (char)d[i];
            op[l] = ' ';
            if (l == 1 || (i < n && !bp_hoja_separa(d[i]))) return false;
            if (strstr(pinta, op)) {
                if (++pintados > BP_FORM_HOJA_PINTADOS) return false;
                *sh |= op[1] == 's' && op[2] == 'h';
            } else if (!strstr(trayecto, op) || (nombre && op[1] == 's' && op[2] == 'c') || (nombre && op[1] == 'S' && op[2] == 'C')) {
                return false;
            }
            if (!bp_hoja_operador(h, op, v, nv)) return false;
            for (nv = 6; nv > 0;) v[--nv] = 0.0;
            nombre = false;
        }
    }
    return pintados > 0;
}

/* ¿Son sus sombreados de los que se calculan por píxel (tipos 1 a 3)? Una malla puede tener millones de triángulos.
 * Han de ser suyos: sin recursos propios usa los de quien lo coloca, que en otra página son otros. */
static bool bp_form_hoja_sin_mallas(bp_doc *doc, bp_arena *arena, const bp_val *stm) {
    const bp_val *res = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Resources");
    const bp_val *sh = res && res->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, res, "Shading") : NULL;
    if (!sh || sh->type != BP_VAL_DICT) return false;
    for (int i = 0; i < sh->u.dict.len; i++) {
        const bp_val *s = bp_resolve(doc, arena, sh->u.dict.kvs[i].val);
        if (!s || s->type != BP_VAL_DICT) return false; /* las mallas son flujos */
    }
    return true;
}

/* ¿Queda la rejilla de su textura torcida respecto a la del destino? No, si solo cambia de escala o gira cuartos de vuelta. */
static bool bp_form_sin_casar(bp_mat m) {
    const double recto = fabs(m.a) + fabs(m.d), cruzado = fabs(m.b) + fabs(m.c);
    return fmin(recto, cruzado) > 1e-3 * fmax(recto, cruzado);
}

/* ¿Va directa la copia que coloca un Do con esa matriz? La descuenta del tope. Se pregunta una vez por Do y antes de descartar lo que
 * no se ve: así lo gastado es lo mismo por ventanas, y si la copia se dibuja dos veces porque falló la primera. */
static bool bp_form_hoja_directa(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_gstate *gs, const bp_surface *surf) {
    const bp_mat ctm = gs->ctm;
    if (surf->muestras > 0.0f || gs->dash_len > 0) return false; /* con guiones, cada recta son miles de trazos */
    double b[4] = {0.0, 0.0, 1000.0, 1000.0};
    bp_mat m = bp_mat_identity();
    bp_val *caja = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "BBox");
    bp_val *matriz = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Matrix");
    if (caja) bp_read_rect(doc, arena, caja, b);
    if (matriz) bp_read_matrix(doc, arena, matriz, &m);
    m = bp_mat_mul(m, ctm);
    if (!bp_form_sin_casar(m)) return false;
    const double w = hypot(m.a, m.b) * fabs(b[2] - b[0]), h = hypot(m.c, m.d) * fabs(b[3] - b[1]);
    const double pagina = (bp_c1_pagina[2] - bp_c1_pagina[0]) * (bp_c1_pagina[3] - bp_c1_pagina[1]); /* entera, también por ventanas */
    const int num = stm->u.stream.obj_num;
    if (num <= 0 || !(pagina > 0.0) || !(w * h * BP_FORM_HOJA_PARTE >= 0.9999 * pagina)) return false;
    if (bp_form_hojas_copias >= BP_FORM_HOJAS_COPIAS) return false;
    bp_form_hojas_copias++;
    uint64_t *tabla = (uint64_t *)bp_grupo_tabla(doc, &doc->form_hojas, &doc->form_hojas_n, sizeof(uint64_t));
    if (!tabla || num >= doc->form_hojas_n) return false;
    /* 0, sin mirar; 1, no; si es una hoja, sus bytes más 1 y, desde los bits 20 y 40, sus tramos y sus cruces */
    uint64_t v = __atomic_load_n(&tabla[num], __ATOMIC_RELAXED);
    if (v == 0) {
        size_t n = 0;
        uint8_t *d = stm->u.stream.data_len <= BP_FORM_HOJA_BYTES ? bp_decode_stream(doc, arena, stm, &n) : NULL;
        bp_hoja_cajas *h = d ? (bp_hoja_cajas *)calloc(1, sizeof *h) : NULL;
        bool sh = false;
        const bool hoja = h && n <= BP_FORM_HOJA_BYTES && bp_form_hoja_sencilla(d, n, &sh, h) &&
                          (!sh || bp_form_hoja_sin_mallas(doc, arena, stm));
        v = hoja ? (uint64_t)h->cruces << 40 | (uint64_t)h->tramos << 20 | (uint64_t)(n + 1u) : 1u;
        free(h);
        free(d);
        if (!bp_dec_agotada(doc)) __atomic_store_n(&tabla[num], v, __ATOMIC_RELAXED); /* si lo está, puede no haberlo leído entero */
    }
    if (v == 1u) return false;
    const double parte = w * h / pagina + (double)((v & 0xFFFFFu) - 1u) / BP_FORM_HOJAS_BYTES;
    const uint32_t tramos = (uint32_t)(v >> 20) & 0xFFFFFu, cruces = (uint32_t)(v >> 40);
    if (!(bp_form_hojas + parte <= BP_FORM_HOJAS_TOPE) || bp_form_hojas_tramos + tramos > BP_FORM_HOJAS_TRAMOS ||
        bp_form_hojas_cruces + cruces > BP_FORM_HOJAS_CRUCES) {
        return false;
    }
    bp_form_hojas += parte;
    bp_form_hojas_tramos += tramos;
    bp_form_hojas_cruces += cruces;
    return true;
}
