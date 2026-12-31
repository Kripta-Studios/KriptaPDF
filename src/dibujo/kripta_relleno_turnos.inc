/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rellenos cuyos cortes entran y salen por turnos (Kripta Studios, 2026-12-26). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/dibujo/bp_rast.c lo incluye tras kripta_relleno_letras.inc, que sigue con las filas que aquí no salen.
 *
 * En una letra, y en casi cualquier figura, cada subfila entra y sale de lo pintado por turnos. Entonces lo que cubre cada píxel es
 * la suma de lo que deja a su derecha cada corte que entra menos la de los que salen, en el orden que sea: no hace falta llevar
 * juntos los de los dos sentidos ni recorrer tramos. Los que entran y los que salen van en dos listas de x, y basta comprobar que,
 * ordenadas, se alternan. Donde no (letras que se pisan), y en lo que llega al borde izquierdo, pinta letras_barrer. Lo que se sale por
 * la derecha se cuenta como si acabara en el borde.
 *
 * Los mismos bits que scanline_fill_worker. Con x >= 2, un float es múltiplo de 1 / ALT_PIXEL; también lo son la cobertura de cada
 * subfila y la suma de las cuatro, que no pasa de 4 y cabe en un float. Las sumas de barrido_subfila son entonces exactas, no dependen
 * del orden de los cortes de igual x, y aquí salen iguales en enteros. tests/dibujo/relleno_letras.c compara los dos caminos. */
typedef double alt_d2 __attribute__((vector_size(16)));
typedef int64_t alt_i2 __attribute__((vector_size(16)));
typedef int32_t alt_s2 __attribute__((vector_size(8)));
typedef float alt_f2 __attribute__((vector_size(8)));
enum {
    ALT_CORTES = 1 << 18, /* de cada sentido */
    ALT_FILAS = 1 << 16,
    ALT_ANCHO = 1 << 17,
    ALT_PILA = 2048,      /* lo que cabe sin pedir memoria: de 4 bytes, y claves */
    ALT_SONDAS = 4,       /* subfilas que se miran a la vez antes de empezar */
    ALT_SONDA = 256,      /* cortes de cada sentido que caben en cada una */
    ALT_POCOS = 256,      /* con menos cortes en total, no se miran */
    ALT_FINO = 16,        /* píxeles que cubre cada corte: si la caja está casi vacía y cubren menos, mejor letras_barrer */
    ALT_HUECO = 32,       /* píxeles de la caja por corte: con más, casi toda está vacía y cada fila busca sus columnas */
    ALT_GRANDE = 2048,    /* ancho desde el que cada fila cae en otras páginas de memoria */
    ALT_SUBFILA = 40,     /* la clave de un corte: su subfila y, en estos bits de abajo, x en partes de ALT_PIXEL */
};

/* 2^30: al sumárselo, una x de la página queda en los bits de abajo del double en partes de ALT_PIXEL, y ALT_CERO son los del 0. Con
 * x >= 2 es exacto; por debajo redondea, y puede dar 2 justo: por eso alt_mal tampoco admite el 2. */
static const double alt_lejos = 1073741824.0;
#define ALT_CERO 0x41D0000000000000ULL
/* 2^19: lo mismo con las subfilas, en partes de 2^-33. Lo que redondea está lejos de donde empieza una: a 0,125 píxeles, un float ya cabe. */
static const double alt_medio = 524288.0;
#define ALT_MEDIO 0x4120000000000000LL

static inline uint64_t alt_clave(float x, double w) {
    const double z = fmin(fmax((double)x, 0.0), w) + alt_lejos;
    uint64_t b;
    memcpy(&b, &z, sizeof(b));
    return b - ALT_CERO;
}

/* Una vuelta de burbuja en cada una de las dos mitades de k, sin saltos: basta con una casi siempre, porque los cortes de una letra vienen
 * en orden o al revés. */
static inline void alt_vuelta_claves(uint64_t *k, int n) {
    uint64_t *const l = k + n;
    uint64_t a = k[0], b = l[0];
    for (int i = 1; i < n; i++) {
        const uint64_t u = k[i], v = l[i];
        k[i - 1] = u < a ? u : a;
        a = u < a ? a : u;
        l[i - 1] = v < b ? v : b;
        b = v < b ? b : v;
    }
    k[n - 1] = a;
    l[n - 1] = b;
}

/* Acaba de ordenar n claves que ya están casi en orden; false si no lo estaban. */
static bool alt_colocar(uint64_t *k, int n) {
    int quedan = 2 * n + 32;
    for (int i = 1; i < n; i++) {
        const uint64_t v = k[i];
        if (k[i - 1] <= v) continue;
        int j = i;
        do {
            k[j] = k[j - 1];
            j--;
        } while (j > 0 && k[j - 1] > v);
        k[j] = v;
        quedan -= i - j;
        if (quedan < 0) return false;
    }
    return true;
}

/* ¿Falla el corte i de los que entran y de los que salen: no va por turnos con el siguiente, o no está a la derecha de lo? */
static inline uint32_t alt_mal(const uint64_t *entra, const uint64_t *sale, uint32_t i, uint32_t n, uint64_t lo) {
    return (uint32_t)(entra[i] > sale[i]) | (uint32_t)((entra[i] & (((uint64_t)1 << ALT_SUBFILA) - 1u)) <= lo) |
           (uint32_t)(i + 1 < n && sale[i] > entra[i + 1]);
}

/* Ordena las dos mitades de k, de n claves, y dice si sus cortes van por turnos y, si !libre, todos a la derecha de lo. *reves: los que entran
 * son los de la segunda. *orden: han quedado en orden, aunque no vayan por turnos. */
static bool alt_turnos(uint64_t *k, uint32_t n, bool libre, uint64_t lo, bool *reves, bool *orden) {
    *orden = false;
    for (int intento = 0; intento < 2; intento++) {
        if (intento == 0) {
            alt_vuelta_claves(k, (int)n);
        } else {
            for (int l = 0; l < 2; l++) {
                if (!alt_colocar(k + (l ? n : 0u), (int)n) && !letras_ordenar(k + (l ? n : 0u), (int)n)) return false;
            }
        }
        *reves = k[n] < k[0];
        const uint64_t *const entra = *reves ? k + n : k, *const sale = *reves ? k : k + n;
        uint64_t mal = entra[n - 1] > sale[n - 1];
        for (uint32_t i = 0; i + 1 < n; i++) mal |= (uint64_t)(entra[i] > sale[i]) | (uint64_t)(sale[i] > entra[i + 1]);
        if (!libre) {
            for (uint32_t i = 0; i < n; i++) mal |= (uint64_t)((entra[i] & (((uint64_t)1 << ALT_SUBFILA) - 1u)) <= lo);
        }
        if (!mal) return true;
    }
    *orden = true;
    return false;
}

/* Las siguientes filas en que los cortes, ya en orden, no van por turnos, desde el corte *i: [filas[0], filas[1]], o INT32_MAX si no quedan. Junta
 * las que tienen en medio menos de junta cortes, porque volver a empezar cuesta como mirar todas las aristas. */
static void alt_malas(const uint64_t *k, uint32_t n, uint64_t lo, bool reves, uint32_t junta, uint32_t *i, int filas[2]) {
    const uint64_t *const entra = reves ? k + n : k, *const sale = reves ? k : k + n;
    filas[0] = filas[1] = INT32_MAX;
    for (uint32_t ultimo = 0; *i < n; ++*i) {
        const int f = (int)(sale[*i] >> (ALT_SUBFILA + 2));
        if (filas[0] != INT32_MAX && f > filas[1] && *i - ultimo > junta) return;
        if (!alt_mal(entra, sale, *i, n, lo)) continue;
        if (filas[0] == INT32_MAX) filas[0] = f;
        filas[1] = f;
        ultimo = *i;
    }
}

/* ¿Van por turnos los cortes de unas pocas de las ns subfilas que hay desde la fila y0? En un enredo, o en letras que se pisan, no; y saberlo
 * después de sacar todos los cortes cuesta tanto como pintarlo por el otro camino. Se miran cuatro o, si la figura es mucho más alta que
 * complicada, dieciséis. tramo: las subfilas de cada arista, o NULL. tabla, con tramo: ns + 1 huecos, uno de cada dos, para saltarse las
 * aristas que no pasan por ninguna. En *cubre, los píxeles que cubre cada corte de esas subfilas, de media. */
static bool alt_sonda(const bp_edge *edges, const uint32_t *tramo, uint32_t *tabla, int ne, int y0, int ns, int w, bool libre, uint64_t lo,
                      float *cubre) {
    const int tandas = ns / 4 > ne ? 4 : 1;
    uint64_t k[ALT_SONDAS][2 * ALT_SONDA];
    uint32_t cortes = 0;
    int64_t ancho = 0;
    for (int tanda = 0; tanda < tandas; tanda++) {
        uint32_t n[ALT_SONDAS][2] = {{0, 0}}, cual[ALT_SONDAS];
        for (int v = 0; v < ALT_SONDAS; v++) {
            cual[v] = (uint32_t)((int64_t)(2 * (v * tandas + tanda) + 1) * ns / (2 * ALT_SONDAS * tandas));
        }
        for (uint32_t s = 0, v = 0; s <= (uint32_t)ns && tramo && tandas == 1; s++) {
            while (v < ALT_SONDAS && cual[v] < s) v++;
            tabla[2 * s] = v;
        }
        for (int i = 0; i < ne; i++) {
            const uint32_t s0 = tramo ? tramo[2 * i] : 0, s1 = tramo ? tramo[2 * i + 1] : (uint32_t)ns;
            if (tramo && tandas == 1 && tabla[2 * s0] == tabla[2 * s1]) continue;
            const int l = edges[i].ymax_s < 0.0f;
            for (int v = 0; v < ALT_SONDAS; v++) {
                if (cual[v] < s0 || cual[v] >= s1) continue;
                const double ys = (double)y0 + 0.25 * (double)cual[v] + k0_sub[0];
                if (!tramo && !((double)edges[i].ymin <= ys && ys < (double)bp_edge_ymax(&edges[i]))) continue;
                if (n[v][l] == ALT_SONDA) return false;
                k[v][l * ALT_SONDA + (int)n[v][l]++] =
                    alt_clave((float)((double)edges[i].x0 + (ys - (double)edges[i].ymin) * (double)edges[i].dx_dy), (double)w);
            }
        }
        for (int v = 0; v < ALT_SONDAS; v++) {
            const int l = n[v][1] < n[v][0];
            if (n[v][l] + 1u == n[v][!l]) k[v][l * ALT_SONDA + (int)n[v][l]++] = alt_clave((float)w, (double)w); /* el de fuera */
            if (n[v][0] != n[v][1]) return false;
            if (n[v][0] == 0) continue;
            memmove(k[v] + n[v][0], k[v] + ALT_SONDA, n[v][1] * sizeof(k[v][0]));
            bool reves, orden;
            if (!alt_turnos(k[v], n[v][0], libre, lo, &reves, &orden)) return false;
            for (uint32_t i = 0; i < n[v][0]; i++) ancho += (int64_t)(k[v][n[v][0] + i] - k[v][i]) * (reves ? -1 : 1);
            cortes += n[v][0];
        }
    }
    *cubre = cortes ? (float)((double)ancho / (double)ALT_PIXEL / cortes) : 0.0f;
    return true;
}

/* Lo que dejan cubierto a su derecha los n cortes de k, sumado o, si resta, restado: en acum, que empieza en la columna lo, queda la
 * diferencia de cada píxel con el de su izquierda. */
static inline __attribute__((always_inline)) void alt_cortes(alt_u32 *acum, uint32_t lo, const uint64_t *k, uint32_t n, bool resta) {
    for (uint32_t i = 0; i < n; i++) {
        alt_u32 *const p = acum + (((uint32_t)(k[i] >> 22) & ((1u << (ALT_SUBFILA - 22)) - 1u)) - lo);
        const uint32_t f = (uint32_t)k[i] & (ALT_PIXEL - 1u), g = (uint32_t)ALT_PIXEL - f;
        const uint32_t p0 = p[0], p1 = p[1];
        p[0] = resta ? p0 - g : p0 + g;
        p[1] = resta ? p1 - f : p1 + f;
    }
}

/* Las filas [f0, f1) de t con los cortes de k, que ahí van por turnos y en las columnas [lo, hi]. acaba: dónde acaban en k los de cada
 * subfila y sentido. false, sin pintar nada, si no hay memoria. */
static bool alt_pintar(const scanline_fill_task *t, const uint64_t *k, uint32_t n, const uint32_t *acaba, bool reves, int lo, int hi, int f0,
                       int f1) {
    const size_t ancho = (size_t)(hi - lo) + 2u; /* dos más: un corte en hi, y lo que deja en la siguiente */
    uint32_t pila[ALT_PILA];
    alt_u32 *const fila = ancho <= ALT_PILA ? pila : (alt_u32 *)malloc(ancho * sizeof(*fila));
    if (!fila) return false;
    memset(fila, 0, ancho * sizeof(*fila));
    /* una raya larga e inclinada: la caja es toda la página, y cada fila, unos pocos píxeles */
    const bool hueca = (uint64_t)ancho * (uint64_t)(f1 - f0) > (uint64_t)ALT_HUECO * n + ALT_PILA, grande = t->w >= ALT_GRANDE && !t->directo;
    uint32_t va[2] = {f0 ? acaba[8 * f0 - 2] : 0u, f0 ? acaba[8 * f0 - 1] : n};
    for (int f = f0; f < f1; f++) {
        const size_t p = (size_t)(t->band_y0 + f) * (size_t)t->w;
        float *const px = t->surf->rgba + p * 4u;
        int a = hueca ? hi : lo, b = hueca ? lo : hi; /* las columnas con algo */
        for (int l = 0; l < 2; l++) {
            const uint32_t i = va[l], cuantos = acaba[8 * f + 6 + l] - i;
            va[l] = i + cuantos;
            for (uint32_t j = i; (hueca || grande) && j < i + cuantos; j++) {
                const int col = (int)((k[j] >> 22) & ((1u << (ALT_SUBFILA - 22)) - 1u));
                if (hueca && col < a) a = col;
                if (hueca && col + 2 > b) b = col + 2 < hi ? col + 2 : hi; /* y la siguiente, que queda a cero */
                __builtin_prefetch(px + (size_t)col * 4u, 1); /* en una página grande, lo que más tarda es leer estos píxeles */
            }
            if ((l != 0) != reves) {
                alt_cortes(fila, (uint32_t)lo, k + i, cuantos, true);
            } else {
                alt_cortes(fila, (uint32_t)lo, k + i, cuantos, false);
            }
        }
        if (a < b && t->directo) {
            uint8_t *const d = t->directo->salida + ((size_t)(t->band_y0 + f) * t->directo->paso + (size_t)lo) * 4u;
            BP_X86_FN(alt_componer8)(d, t->directo, fila, t->clip_mask ? t->clip_mask + p + lo : NULL, a - lo, b - lo, t->r, t->g, t->b, t->a);
        } else if (a < b) {
            BP_X86_FN(alt_componer)(px + (size_t)lo * 4u, fila, t->clip_mask ? t->clip_mask + p + lo : NULL, a - lo, b - lo, t->r, t->g, t->b, t->a);
        }
        fila[hi - lo] = 0;
    }
    if (fila != pila) free(fila);
    return true;
}

/* El relleno de t, cuyas aristas están en el orden del trayecto. Devuelve la primera fila que deja sin pintar, o t->band_y1.
 *
 * Casi todos son pequeños, con dos o tres cortes por lista, y lo que cuesta es empezar y acabar cada subfila. Por eso los cortes que
 * entran van todos en una lista y los que salen en otra, con su subfila delante de x en la clave; como de cada subfila hay los mismos
 * en las dos, los turnos se comprueban de corrido. Las filas en que no se alternan van por letras_barrer. */
static int alt_barrer(const scanline_fill_task *t) {
    const int w = t->w, ne = t->num_edges, filas = t->band_y1 - t->band_y0;
    if (!t->surf || t->left_w || t->bm != BP_BM_NORMAL || t->surf->premul || ne > LETRAS_ARISTAS || filas > ALT_FILAS || w > ALT_ANCHO ||
        t->band_y1 > LETRAS_FILAS) return t->band_y0;
    if (filas <= 0) return t->band_y1;
    const int ns = 4 * filas;
    /* por subfila, los cortes que entran, y en los 16 bits de arriba los que salen; dónde va el siguiente de cada sentido; y las subfilas de
     * cada arista */
    const size_t n_todo = 3 * ((size_t)ns + 1) + 2 * (size_t)ne;
    uint32_t pila[ALT_PILA];
    uint32_t *const cuenta = n_todo <= ALT_PILA ? pila : (uint32_t *)malloc(n_todo * sizeof(uint32_t));
    if (!cuenta) return t->band_y0;
    uint32_t *const sitio = cuenta + ns + 1, *const tramo = sitio + 2 * ((size_t)ns + 1);
    memset(cuenta, 0, ((size_t)ns + 1u) * sizeof(*cuenta));
    const double base = 4.0 * (double)t->band_y0 + 0.5;
    double x0 = (double)w, x1 = 0.0;
    uint32_t raras = 0; /* con una x que no es un número, o enorme */
    const alt_d2 ultima = {(double)ns, (double)ns}, medio = {alt_medio, alt_medio};
    for (int i = 0; i < ne; i++) { /* de la primera subfila en ymin o por debajo a la primera en ymax o por debajo */
        const bp_edge *e = &t->edges[i];
        const double y0 = e->ymin, y1 = bp_edge_ymax(e), xa = e->x0, xb = xa + (y1 - y0) * (double)e->dx_dy;
        alt_d2 v = {y0, y1};
        v = 4.0 * v - base;
        v = (alt_d2)((alt_i2)v & (alt_i2)(v > 0.0));
        const alt_i2 pasa = (alt_i2)(v > ultima);
        v = (alt_d2)(((alt_i2)v & ~pasa) | ((alt_i2)ultima & pasa));
        const alt_i2 techo = ((alt_i2)(v + medio) - ALT_MEDIO + (((int64_t)1 << 33) - 1)) >> 33;
        const alt_s2 s = __builtin_convertvector(techo, alt_s2);
        memcpy(&tramo[2 * i], &s, sizeof(s));
        x0 = fmin(x0, fmin(xa, xb));
        x1 = fmax(x1, fmax(xa, xb));
        raras |= !(fabs(xb) < 1e30);
    }
    for (int i = 0; i < ne; i++) {
        const uint32_t uno = t->edges[i].ymax_s >= 0.0f ? 1u : 1u << 16;
        cuenta[tramo[2 * i]] += uno;
        cuenta[tramo[2 * i + 1]] -= uno;
    }
    /* libre: nada llega al borde izquierdo; justo: ni al derecho, y las x valen tal cual */
    const bool libre = x0 >= 3.0, justo = libre && x1 <= (double)w - 2.0;
    uint32_t n = 0, faltan = 0;
    for (uint32_t s = 0, activas = 0; s < (uint32_t)ns && n <= ALT_CORTES; s++) {
        activas += cuenta[s];
        sitio[2 * s] = n;
        const uint32_t e = activas & 0xffffu, o = activas >> 16, dif = e > o ? e - o : o - e;
        faltan |= dif;
        n += e > o ? e : o;
    }
    /* las aristas que quedan a la derecha de la página no llegan hasta aquí: falta su corte, y se pone en el borde */
    const int lo = (int)fmin(fmax(x0 - 1.0, 2.0), (double)w), hi = faltan ? w : (int)fmin(x1 + 2.0, (double)w);
    const uint64_t blo = (uint64_t)(uint32_t)lo << 22;
    uint32_t desigual = raras | (uint32_t)(hi <= lo) | (uint32_t)(faltan > 1u);
    const bool hueca = (uint64_t)(uint32_t)(hi - lo) * (uint64_t)filas > (uint64_t)ALT_HUECO * n + ALT_PILA;
    if (n > 0 && n <= ALT_CORTES && !desigual && (hueca || n > ALT_POCOS)) {
        float cubre = 0.0f;
        desigual |= !alt_sonda(t->edges, tramo, sitio + 1, ne, t->band_y0, ns, w, libre, blo, &cubre) || (hueca && cubre < (float)ALT_FINO);
    }
    uint64_t pila_k[ALT_PILA];
    uint64_t *const k = desigual || n > ALT_CORTES ? NULL : 2u * n <= ALT_PILA ? pila_k : (uint64_t *)malloc(2u * (size_t)n * sizeof(*k));
    if (!k || n == 0) {
        if (k && k != pila_k) free(k);
        if (cuenta != pila) free(cuenta);
        return k ? t->band_y1 : t->band_y0;
    }
    for (int s = 0; s < ns; s++) sitio[2 * s + 1] = sitio[2 * s] + n;
    const alt_d2 tope = {(double)w, (double)w}, lejos = {alt_lejos, alt_lejos};
    const double arriba = (double)t->band_y0 + k0_sub[0];
    for (int i = 0; i < ne; i++) {
        const uint32_t s0 = tramo[2 * i], s1 = tramo[2 * i + 1];
        const bp_edge *e = &t->edges[i];
        const double xe = e->x0, ymin = e->ymin, dx = e->dx_dy, ys = arriba + 0.25 * (double)s0;
        const int64_t una = (int64_t)1 << ALT_SUBFILA, clave = (int64_t)((uint64_t)s0 << ALT_SUBFILA) - (int64_t)ALT_CERO;
        alt_d2 y = {ys, ys + 0.25};
        alt_i2 cual = {clave, clave + una};
        uint32_t *p = sitio + 2 * (size_t)s0 + (e->ymax_s < 0.0f), *const fin = sitio + 2 * (size_t)s1;
        for (; p < fin; p += 4) { /* de dos en dos */
            alt_d2 x = __builtin_convertvector(__builtin_convertvector(xe + (y - ymin) * dx, alt_f2), alt_d2);
            if (!justo) {
                const alt_i2 pasa = (alt_i2)(x > tope);
                x = (alt_d2)(((alt_i2)x & ~pasa) | ((alt_i2)tope & pasa));
                if (!libre) x = (alt_d2)((alt_i2)x & (alt_i2)(x > 0.0));
            }
            const alt_i2 v = (alt_i2)(x + lejos) + cual;
            const uint32_t i1 = p[0];
            k[i1] = (uint64_t)v[0];
            p[0] = i1 + 1u;
            if (p + 2 >= fin) break;
            const uint32_t i2 = p[2];
            k[i2] = (uint64_t)v[1];
            p[2] = i2 + 1u;
            y += 0.5;
            cual += 2 * una;
        }
    }
    for (uint32_t s = 0, activas = 0; s < (uint32_t)ns && faltan; s++) {
        activas += cuenta[s];
        const uint32_t e = activas & 0xffffu, o = activas >> 16;
        if (e != o) k[sitio[2 * s + (e > o)]++] = (uint64_t)s << ALT_SUBFILA | (uint64_t)(uint32_t)w << 22;
    }
    bool reves, orden;
    const bool bien = alt_turnos(k, n, libre, blo, &reves, &orden);
    int hasta = bien || orden ? t->band_y1 : t->band_y0;
    uint32_t i = 0;
    for (int f = 0; f < filas && hasta == t->band_y1;) { /* en orden: lo que no se pinta es siempre lo último */
        int malas[2] = {INT32_MAX, INT32_MAX};
        if (!bien) alt_malas(k, n, blo, reves, (uint32_t)ne, &i, malas);
        const int f1 = malas[0] < filas ? malas[0] : filas;
        if (f1 > f && !alt_pintar(t, k, n, sitio, reves, lo, hi, f, f1)) hasta = t->band_y0 + f;
        if (f1 == filas || hasta != t->band_y1) break;
        scanline_fill_task u = *t;
        u.band_y0 = t->band_y0 + f1;
        u.band_y1 = t->band_y0 + malas[1] + 1;
        if (t->directo) directo_fondo(t, u.band_y0, u.band_y1);
        const int y = letras_barrer(&u);
        if (t->directo) directo_salida(t, u.band_y0, y);
        if (y < u.band_y1) hasta = y;
        f = malas[1] + 1;
    }
    if (k != pila_k) free(k);
    if (cuenta != pila) free(cuenta);
    return hasta;
}
