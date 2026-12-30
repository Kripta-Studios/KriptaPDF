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

#define BP_FORM_FOTO_BYTES 1024u /* colocar una imagen son unas decenas */
#define BP_FORM_FOTO_LADO 4.0    /* píxeles: más estrecha, no hay de dónde tomar la orilla */
#define BP_FORM_FOTO_PASO 1.5001 /* muestras por píxel desde las que se promedia la caja de cada uno (bp_reducida) */

/* El grupo de una máscara suave, puesto con ctm en una superficie de un téxel por píxel, ¿es solo una imagen opaca, sin girar y con más
 * muestras que píxeles en los dos ejes? La sombra de un programa de maquetación. Cada píxel promedia entonces su caja de la imagen, y
 * pasar por una textura con más téxeles, que se tira al acabar, cuesta más y da menos exacto. Las giradas y las que se amplían toman
 * una muestra por píxel: a esas la textura sí les sirve. En lados, dónde queda: x0, y0, x1, y1. Pintar la máscara sin textura es idea
 * de goPDF (antooro, MIT; mascaraSuave). */
static bool bp_form_una_foto(bp_doc *doc, bp_arena *arena, const bp_val *stm, const bp_val *res, bp_mat ctm, double lados[4]) {
    if (stm->u.stream.data_len > BP_FORM_FOTO_BYTES || ctm.b != 0.0 || ctm.c != 0.0) return false;
    size_t n = 0;
    uint8_t *const d = bp_decode_stream(doc, arena, stm, &n);
    char nombre[128] = "";
    double v[6] = {0.0};
    int nv = 0;
    bool nombrado = false, vale = d && n <= BP_FORM_FOTO_BYTES;
    const bp_val *foto = NULL;
    for (size_t i = 0; vale && i < n;) {
        const size_t i0 = i;
        if (bp_hoja_separa(d[i]) && d[i] <= ' ') {
            i++;
        } else if (d[i] == '/') {
            for (i++; i < n && !bp_hoja_separa(d[i]); i++) {}
            vale = !nombrado && nv == 0 && bp_nombre_pdf(d + i0 + 1, i - i0 - 1, nombre, sizeof(nombre)) > 0;
            nombrado = true;
        } else if (!isalpha(d[i])) {
            bool cifras = false;
            const uint8_t *const q = nv < 6 && !nombrado ? bp_leer_numero(d + i, d + n, &v[nv++], &cifras) : d + i;
            vale = cifras && (q == d + n || bp_hoja_separa(*q)) && fabs(v[nv - 1]) <= 1e9;
            i = (size_t)(q - d);
        } else {
            while (i < n && !bp_hoja_separa(d[i])) i++;
            const char a = (char)d[i0], b = i - i0 == 2 ? (char)d[i0 + 1] : i - i0 == 1 ? ' ' : '?';
            const char *const de = a == 'D' ? "XObject" : "ExtGState";
            const bool usa = (a == 'D' && b == 'o') || (a == 'g' && b == 's');
            const bp_val *const t = usa && nombrado ? bp_dict_get_resolved(doc, arena, res, de) : NULL;
            const bp_val *const x = t && t->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, t, nombre) : NULL;
            if (foto) {
                vale = a == 'Q' && b == ' ' && nv == 0 && !nombrado;
            } else if (a == 'D' && b == 'o') {
                vale = x && x->type == BP_VAL_STREAM;
                foto = x;
            } else if (a == 'g' && b == 's') { /* si lleva otra máscara, no es solo la imagen */
                const bp_val *const m = x && x->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, x, "SMask") : NULL;
                vale = x && x->type == BP_VAL_DICT && (!m || bp_val_is_name(m, "None"));
            } else if (a == 'c' && b == 'm') {
                vale = nv == 6 && !nombrado;
                ctm = bp_mat_mul((bp_mat){v[0], v[1], v[2], v[3], v[4], v[5]}, ctm);
            } else {
                vale = a == 'q' && b == ' ' && nv == 0 && !nombrado;
            }
            nv = 0;
            nombrado = false;
        }
    }
    free(d);
    if (!vale || !foto || nv > 0 || nombrado || ctm.b != 0.0 || ctm.c != 0.0) return false;
    const bp_val *const f = foto->u.stream.dict;
    if (!bp_val_is_name(bp_dict_get_resolved(doc, arena, f, "Subtype"), "Image") || bp_dict_get_resolved(doc, arena, f, "ImageMask") ||
        bp_dict_get_resolved(doc, arena, f, "SMask") || bp_dict_get_resolved(doc, arena, f, "Mask") ||
        bp_dict_get_resolved(doc, arena, f, "SMaskInData")) return false;
    lados[0] = fmin(ctm.e, ctm.e + ctm.a);
    lados[1] = fmin(ctm.f, ctm.f + ctm.d);
    lados[2] = fmax(ctm.e, ctm.e + ctm.a);
    lados[3] = fmax(ctm.f, ctm.f + ctm.d);
    if (!(fabs(ctm.a) >= BP_FORM_FOTO_LADO && fabs(ctm.d) >= BP_FORM_FOTO_LADO)) return false;
    return bp_val_num(bp_dict_get_resolved(doc, arena, f, "Width"), 0.0) > BP_FORM_FOTO_PASO * fabs(ctm.a) &&
           bp_val_num(bp_dict_get_resolved(doc, arena, f, "Height"), 0.0) > BP_FORM_FOTO_PASO * fabs(ctm.d);
}

/* Las imágenes rectas van por centros: el píxel que la foto cubre en menos de la mitad queda sin pintar. Aquí toma la muestra de al lado,
 * y el recorte a la foto le deja la parte que cubre, como la textura. */
static void bp_form_foto_orilla(bp_surface *s, const double lados[4]) {
    const ptrdiff_t paso[2] = {4, (ptrdiff_t)s->w * 4};
    const int largo[2] = {s->w, s->h};
    for (int i = 0; i < 4; i++) {
        const int eje = i & 1, n = largo[eje];
        const double l = bp_clampd(lados[i], -2.0, n + 2.0);
        const int en = i < 2 ? (int)floor(l) : (int)ceil(l) - 1, al_lado = i < 2 ? en + 1 : en - 1;
        if (en < 0 || en >= n || al_lado < 0 || al_lado >= n) continue;
        for (int k = 0; k < largo[!eje]; k++) {
            float *const p = s->rgba + en * paso[eje] + k * paso[!eje];
            if (p[3] == 0.0f) memcpy(p, p + (al_lado - en) * paso[eje], 4u * sizeof(float));
        }
    }
}

/* Deja en s solo sus píxeles [c[0], c[2]) x [c[1], c[3]). */
static void bp_form_foto_cortar(bp_surface *s, const int c[4]) {
    const int w = c[2] - c[0], h = c[3] - c[1];
    if (w == s->w && h == s->h) return;
    for (int y = 0; y < h; y++) {
        memmove(s->rgba + (size_t)y * (size_t)w * 4u, s->rgba + ((size_t)(y + c[1]) * (size_t)s->w + (size_t)c[0]) * 4u,
                (size_t)w * 4u * sizeof(float));
    }
    s->w = w;
    s->h = h;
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
    if (stm->u.stream.obj_num <= 0 || bp_form_hojas_copias >= BP_FORM_HOJAS_COPIAS) return false;
    double b[4] = {0.0, 0.0, 1000.0, 1000.0};
    bp_mat m = bp_mat_identity();
    bp_val *matriz = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "Matrix");
    if (matriz) bp_read_matrix(doc, arena, matriz, &m);
    m = bp_mat_mul(m, ctm);
    if (!bp_form_sin_casar(m)) return false;
    bp_val *caja = bp_dict_get_resolved(doc, arena, stm->u.stream.dict, "BBox");
    if (caja) bp_read_rect(doc, arena, caja, b);
    const double w = hypot(m.a, m.b) * fabs(b[2] - b[0]), h = hypot(m.c, m.d) * fabs(b[3] - b[1]);
    const double pagina = (bp_c1_pagina[2] - bp_c1_pagina[0]) * (bp_c1_pagina[3] - bp_c1_pagina[1]); /* entera, también por ventanas */
    const int num = stm->u.stream.obj_num;
    if (!(pagina > 0.0) || !(w * h * BP_FORM_HOJA_PARTE >= 0.9999 * pagina)) return false;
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
        if (!bp_dec_dudar(doc)) __atomic_store_n(&tabla[num], v, __ATOMIC_RELAXED); /* si lo está, puede no haberlo leído entero */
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
