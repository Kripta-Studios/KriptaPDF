/* SPDX-License-Identifier: AGPL-3.0-only */
/* Integral de una celda sobre un polígono por sus lados (Kripta Studios, 2026-12-22). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/patrones/kripta_patron_media_area.inc lo incluye.
 *
 * Lo que pinta una celda de rectángulos es una función f constante en cada rectángulo elemental de su rejilla y
 * periódica con XStep e YStep. Con F(x, y) la integral de f de 0 a x, la integral de f en un polígono es la de F dy
 * por su contorno (teorema de Green), así que no hay que partirlo por cada corte de la celda. En una franja (el alto
 * de una fila de la rejilla) F depende solo de x y es lineal a trozos; si el lado va de xa a xb con pendiente m, su
 * parte es m (G(xb) - G(xa)), con G la integral de F: solo se mira la tabla donde el lado cambia de fila, sin parar
 * en las columnas que cruza. Un lado empinado se recorre por columnas: F dy + H dx (H, la integral de f de 0 a y) es
 * la diferencial de S, la integral de f en [0, x] x [0, y], y la integral de F dy es S(b) - S(a) menos la de H dx.
 * Con eso la pendiente, medida en celdas, no pasa de 1 y no amplía el redondeo. */

#define BP_PL_CUBOS 128 /* cubos del índice de cada eje */
/* En cada una de las dos bajadas de kripta_patron_bajada.inc: el compilador solo lo hace por su cuenta si hay una. */
#define BP_PL_DENTRO inline __attribute__((always_inline))

/* En un rectángulo elemental: f, y las integrales F y G en su principio a lo largo del eje. */
typedef struct bp_pl_termino {
    double f[4], F[4], G[4]; /* r, g, b premultiplicados y cobertura */
} bp_pl_termino;

/* En un nudo (i, j) de la rejilla, cuántos rectángulos elementales anteriores empiezan una hoja: de los de columna < i
 * y fila < j, los que son su esquina; de los de la fila j, los que son su borde izquierdo; de los de la columna i, los
 * que son su borde de abajo. */
typedef struct bp_pl_cuenta {
    int esquina, izquierda, abajo;
} bp_pl_cuenta;

/* Los ejes 0 (x) y 1 (y) van con índice. t[e] tiene una fila por franja del otro eje, con n[e] + 1 términos: el
 * último es el total de la celda. salto[e] es cada fila menos la anterior (la primera, menos la última: las celdas se
 * repiten), lo que cambia al cruzar la raya entre las dos. */
typedef struct bp_pl_tabla {
    int n[2];
    double paso[2], inv[2], cubos[2];
    const double *corte[2];           /* n cortes desde el origen de la celda, y un tope que no se pasa */
    const short *cubo[2];             /* rectángulo en el que empieza cada cubo */
    const bp_pl_termino *t[2], *salto[2];
    const double (*S)[4];             /* S en los nudos de la rejilla, por filas de n[0] + 1 */
    const bp_pl_cuenta *cuenta;       /* en los nudos, como S */
    size_t bytes;                     /* lo que ocupa */
} bp_pl_tabla;

/* Dónde cae una coordenada: celda, rectángulo elemental y distancia al principio de cada uno. */
typedef struct bp_pl_lugar {
    double celda, en_celda, d;
    int i;
} bp_pl_lugar;

static inline bp_pl_lugar bp_pl_buscar(const bp_pl_tabla *T, int e, double x, bool una) {
    bp_pl_lugar l;
    l.celda = una ? 0.0 : floor(x * T->inv[e]);
    l.en_celda = x - l.celda * T->paso[e];
    const double *c = T->corte[e];
    int i = T->cubo[e][(int)fmin(fmax(l.en_celda * T->cubos[e], 0.0), (double)(BP_PL_CUBOS - 1))];
    i += l.en_celda >= c[i + 1]; /* con un corte por cubo a lo más, sin saltos que adivinar */
    while (l.en_celda >= c[i + 1]) i++;
    l.i = i;
    l.d = l.en_celda - c[i];
    return l;
}

/* out += m G(l), en la fila de términos dada. */
static BP_PL_DENTRO void bp_pl_sumar(const bp_pl_tabla *T, int e, const bp_pl_termino *fila, const bp_pl_lugar *l, double m,
                                     bool una, double out[4]) {
    const bp_pl_termino *a = &fila[l->i], *z = &fila[T->n[e]];
    const double F = l->d, f = 0.5 * l->d * l->d;
    const double zG = l->celda, zF = l->celda * (0.5 * (l->celda - 1.0) * T->paso[e] + l->en_celda);
    for (int k = 0; k < 4; k++) {
        const double g = una ? (a->G[k] + F * a->F[k]) + f * a->f[k]
                             : (a->G[k] + F * a->F[k]) + (f * a->f[k] + (zG * z->G[k] + zF * z->F[k]));
        out[k] += m * g;
    }
}

/* out += s por la integral de F dy (eje e = 0) o de H dx (e = 1) en el lado de a a b; la y lb son los lugares de
 * sus extremos en cada eje. */
static BP_PL_DENTRO void bp_pl_lado(const bp_pl_tabla *T, int e, const double a[2], const double b[2],
                              const bp_pl_lugar la[2], const bp_pl_lugar lb[2], double s, bool una,
                                    double out[4]) {
    const int o = 1 - e, n = T->n[o], ancho = T->n[e] + 1;
    const double franjas = (lb[o].celda - la[o].celda) * n + (lb[o].i - la[o].i);
    const double m = s * (b[o] - a[o]) / (b[e] - a[e]);
    const double inv = (b[e] - a[e]) / (b[o] - a[o]);
    const double min = fmin(a[e], b[e]), max = fmax(a[e], b[e]);
    const int sube = franjas > 0.0;
    int j = la[o].i;
    double celda = la[o].celda;
    double suma[4] = {0.0, 0.0, 0.0, 0.0};
    bp_pl_sumar(T, e, T->t[e] + j * ancho, &la[e], -1.0, una, suma);
    bp_pl_sumar(T, e, T->t[e] + lb[o].i * ancho, &lb[e], 1.0, una, suma);
    for (int k = abs((int)franjas); k > 0; k--) {
        /* la raya de debajo de la fila j o, si sube, la de debajo de la siguiente */
        if (sube && ++j == n) { j = 0; celda += 1.0; }
        const double raya = celda * T->paso[o] + T->corte[o][j];
        const bp_pl_lugar l = bp_pl_buscar(T, e, fmin(fmax(a[e] + (raya - a[o]) * inv, min), max), una);
        bp_pl_sumar(T, e, T->salto[e] + j * ancho, &l, sube ? -1.0 : 1.0, una, suma);
        if (!sube && --j < 0) { j = n - 1; celda -= 1.0; }
    }
    for (int k = 0; k < 4; k++) out[k] += m * suma[k];
}

/* out += s S en el punto de lugares l. */
static BP_PL_DENTRO void bp_pl_esquina(const bp_pl_tabla *T, const bp_pl_lugar l[2], double s, double out[4]) {
    const int nx = T->n[0], ny = T->n[1], i = l[0].i, j = l[1].i, ancho = nx + 1;
    const double cx = l[0].celda, cy = l[1].celda, dx = l[0].d, dy = l[1].d;
    const bp_pl_termino *x = T->t[0] + j * ancho, *y = T->t[1] + i * (ny + 1);
    const double *S00 = T->S[j * ancho + i], *Sx = T->S[j * ancho + nx], *Sy = T->S[ny * ancho + i];
    const double *Sxy = T->S[ny * ancho + nx];
    for (int k = 0; k < 4; k++) {
        out[k] += s * (S00[k] + dx * y[j].F[k] + dy * (x[i].F[k] + dx * x[i].f[k]) + cx * (Sx[k] + dy * x[nx].F[k]) +
                       cy * (Sy[k] + dx * y[ny].F[k]) + cx * cy * Sxy[k]);
    }
}

/* A lo más, lo que cuesta por el árbol de cortes una pieza cuya caja va de los lugares a a los b: en cada celda, ella
 * misma, las hojas que toca la caja y un corte menos que hojas. Una hoja se cuenta donde empieza dentro de la caja. */
static BP_PL_DENTRO int bp_pl_trabajo(const bp_pl_tabla *T, const bp_pl_lugar a[2], const bp_pl_lugar b[2]) {
    const int nx = T->n[0], ny = T->n[1], ancho = nx + 1;
    const int cx = (int)(b[0].celda - a[0].celda), cy = (int)(b[1].celda - a[1].celda);
    const int i0 = a[0].i, i1 = b[0].i + 1, j0 = a[1].i, j1 = b[1].i + 1;
    const bp_pl_cuenta *c = T->cuenta, *f0 = c + j0 * ancho, *f1 = c + j1 * ancho, *fn = c + ny * ancho;
    const int fila = cx * f0[nx].izquierda + f0[i1].izquierda - f0[i0 + 1].izquierda;
    const int columna = cy * fn[i0].abajo + f1[i0].abajo - f0[ancho + i0].abajo;
    const int alta = cx * f1[nx].esquina + f1[i1].esquina - f1[i0 + 1].esquina;
    const int baja = cx * f0[ancho + nx].esquina + f0[ancho + i1].esquina - f0[ancho + i0 + 1].esquina;
    const int entera = cx * fn[nx].esquina + fn[i1].esquina - fn[i0 + 1].esquina;
    return 2 * (1 + fila + columna + cy * entera + alta - baja);
}

#define BP_PL_HOLGURA 1e-9 /* en celdas: más cerca de una raya no se sabe de qué lado se está */

/* Cuántas celdas enteras hay dentro del polígono convexo p, que va de menor a mayor; -1 si no se sabe. */
static BP_PL_DENTRO int bp_pl_enteras(const bp_pl_tabla *T, int n, double (*p)[2], const double menor[2], const double mayor[2]) {
    double desde[2], hasta[2]; /* rayas de la red que cruza la caja */
    for (int e = 0; e < 2; e++) {
        desde[e] = ceil(menor[e] * T->inv[e] - BP_PL_HOLGURA);
        hasta[e] = floor(mayor[e] * T->inv[e] + BP_PL_HOLGURA);
        if (hasta[e] - desde[e] < 1.0) return 0;
        if (fmax(fabs(desde[e]), fabs(hasta[e])) >= 9007199254740992.0) return -1; /* sumarles uno puede no cambiarlas */
    }
    if (desde[1] < menor[1] * T->inv[1] + BP_PL_HOLGURA || hasta[1] > mayor[1] * T->inv[1] - BP_PL_HOLGURA) return -1;
    int total = 0;
    double izquierda = 0.0, derecha = 0.0; /* lo que ocupa el polígono en la raya anterior */
    for (double raya = desde[1]; raya <= hasta[1]; raya += 1.0) {
        const double y = raya * T->paso[1];
        double a = DBL_MAX, b = -DBL_MAX;
        for (int i = 0, k = n - 1; i < n; k = i++) {
            if ((p[k][1] < y) == (p[i][1] < y)) continue;
            const double x = (p[k][0] + (y - p[k][1]) * (p[i][0] - p[k][0]) / (p[i][1] - p[k][1])) * T->inv[0];
            a = fmin(a, x);
            b = fmax(b, x);
        }
        if (raya > desde[1]) {
            const double x0 = fmax(a, izquierda), x1 = fmin(b, derecha);
            const double mas = floor(x1 + BP_PL_HOLGURA) - ceil(x0 - BP_PL_HOLGURA);
            const double menos = floor(x1 - BP_PL_HOLGURA) - ceil(x0 + BP_PL_HOLGURA);
            if (mas > 0.0 && mas != menos) return -1;
            if (mas > 0.0) total += (int)mas;
        }
        izquierda = a;
        derecha = b;
    }
    return total;
}

/* La integral de f en una celda. */
static inline const double *bp_pl_total(const bp_pl_tabla *T) {
    return T->S[T->n[1] * (T->n[0] + 1) + T->n[0]];
}

/* La parte de los lados. una: el polígono no sale de la celda del origen. */
static BP_PL_DENTRO void bp_pl_lados(const bp_pl_tabla *T, double (*p)[2], bp_pl_lugar (*l)[2], int *esquina, int n,
                                     bool una, double suma[4]) {
    for (int i = 0, k = n - 1; i < n; k = i++) {
        const double dx = fabs(p[i][0] - p[k][0]), dy = fabs(p[i][1] - p[k][1]);
        if (dx == 0.0 && dy == 0.0) continue;
        const int e = dy * T->paso[0] > dx * T->paso[1];
        if (e) bp_pl_lado(T, 1, p[k], p[i], l[k], l[i], -1.0, una, suma);
        else bp_pl_lado(T, 0, p[k], p[i], l[k], l[i], 1.0, una, suma);
        esquina[i] += e;
        esquina[k] -= e;
    }
}

/* out: la integral de f en el polígono de n vértices, con el signo de su orientación. Devuelve lo que costaría por el
 * árbol de cortes, a lo más; si llega al tope, o si no se sabe cuántas celdas enteras contiene, da el tope sin calcular
 * la integral. En enteras, si no es NULL, deja cuántas son. p, l y esquina son sitio para n. */
static BP_PL_DENTRO int bp_pl_integral(const bp_pl_tabla *T, double (*p)[2], bp_pl_lugar (*l)[2], int *esquina, int n,
                                       const double *x, const double *y, double ox, double oy, int *enteras, int tope,
                                       double out[4]) {
    double menor[2] = {DBL_MAX, DBL_MAX}, mayor[2] = {-DBL_MAX, -DBL_MAX};
    for (int i = 0; i < n; i++) {
        p[i][0] = x[i] - ox;
        p[i][1] = y[i] - oy;
        l[i][0] = bp_pl_buscar(T, 0, p[i][0], false);
        l[i][1] = bp_pl_buscar(T, 1, p[i][1], false);
        esquina[i] = 0;
        for (int e = 0; e < 2; e++) {
            menor[e] = fmin(menor[e], p[i][e]);
            mayor[e] = fmax(mayor[e], p[i][e]);
        }
    }
    const bp_pl_lugar a[2] = {bp_pl_buscar(T, 0, menor[0], false), bp_pl_buscar(T, 1, menor[1], false)};
    const bp_pl_lugar b[2] = {bp_pl_buscar(T, 0, mayor[0], false), bp_pl_buscar(T, 1, mayor[1], false)};
    double franjas = 0.0; /* de los dos ejes: ningún lado cruza más */
    for (int e = 0; e < 2; e++) franjas += (b[e].celda - a[e].celda) * T->n[e] + (b[e].i - a[e].i);
    if (!(franjas <= BP_PA_TRABAJO)) return tope;
    const int trabajo = bp_pl_trabajo(T, a, b);
    if (trabajo >= tope) return tope;
    if (enteras) {
        *enteras = bp_pl_enteras(T, n, p, menor, mayor);
        if (*enteras < 0) return tope;
    }
    double suma[4] = {0.0, 0.0, 0.0, 0.0};
    if (a[0].celda == 0.0 && a[1].celda == 0.0 && b[0].celda == 0.0 && b[1].celda == 0.0) {
        bp_pl_lados(T, p, l, esquina, n, true, suma);
    } else {
        bp_pl_lados(T, p, l, esquina, n, false, suma);
    }
    for (int i = 0; i < n; i++) {
        if (esquina[i] != 0) bp_pl_esquina(T, l[i], (double)esquina[i], suma);
    }
    memcpy(out, suma, sizeof(suma));
    return trabajo;
}

/* Índice de un eje: para cada cubo, el rectángulo en el que empieza. */
static void bp_pl_indice(const double *corte, int n, double paso, short *cubo) {
    int i = 0;
    for (int k = 0; k < BP_PL_CUBOS; k++) {
        const double x = paso * k / BP_PL_CUBOS;
        while (i + 1 < n && x >= corte[i + 1]) i++;
        cubo[k] = (short)i;
    }
}

/* Los términos del eje e: f de cada rectángulo elemental y sus integrales a lo largo del eje. */
static void bp_pl_terminos(const bp_pl_tabla *T, int e, const float (*color)[4], bp_pl_termino *t) {
    const int n = T->n[e], franjas = T->n[1 - e], nx = T->n[0];
    for (int j = 0; j < franjas; j++, t += n + 1) {
        memset(&t[0], 0, sizeof(t[0]));
        for (int i = 0; i < n; i++) {
            const float *c = color[e ? i * nx + j : j * nx + i];
            const double d = T->corte[e][i + 1] - T->corte[e][i];
            for (int k = 0; k < 4; k++) {
                t[i].f[k] = c[k];
                t[i + 1].f[k] = 0.0;
                t[i + 1].F[k] = t[i].F[k] + d * c[k];
                t[i + 1].G[k] = t[i].G[k] + d * (t[i].F[k] + 0.5 * d * c[k]);
            }
        }
    }
}

/* Cada fila de t (de ancho términos) menos la anterior; la primera, menos la última. */
static void bp_pl_saltos(const bp_pl_termino *t, int filas, int ancho, bp_pl_termino *salto) {
    for (int j = 0; j < filas; j++) {
        const bp_pl_termino *a = t + (j > 0 ? j - 1 : filas - 1) * ancho, *b = t + j * ancho;
        for (int i = 0; i < ancho; i++, salto++) {
            for (int k = 0; k < 4; k++) {
                salto->f[k] = b[i].f[k] - a[i].f[k];
                salto->F[k] = b[i].F[k] - a[i].F[k];
                salto->G[k] = b[i].G[k] - a[i].G[k];
            }
        }
    }
}

/* Tabla de una celda de paso[0] x paso[1] con la rejilla de cortes xs e ys (nx + 1 y ny + 1, el primero en el origen
 * de la celda) y el color y la hoja de cada rectángulo elemental, por filas. En un solo bloque de malloc; NULL sin
 * memoria. */
static bp_pl_tabla *bp_pl_tabla_hacer(const double *xs, int nx, const double *ys, int ny, const double paso[2],
                                      const float (*color)[4], const short *hoja) {
    const size_t nudos = (size_t)(nx + 1) * (size_t)(ny + 1);
    const size_t bytes = sizeof(bp_pl_tabla) + (size_t)(nx + ny + 2) * sizeof(double) +
                         nudos * (4 * sizeof(bp_pl_termino) + sizeof(double[4]) + sizeof(bp_pl_cuenta)) +
                         2 * BP_PL_CUBOS * sizeof(short);
    bp_pl_tabla *T = (bp_pl_tabla *)malloc(bytes);
    if (!T) return NULL;
    T->bytes = bytes;
    double *corte = (double *)(T + 1);
    bp_pl_termino *t = (bp_pl_termino *)(corte + nx + ny + 2);
    double (*S)[4] = (double (*)[4])(t + 4 * nudos);
    bp_pl_cuenta *cuenta = (bp_pl_cuenta *)(S + nudos);
    short *cubo = (short *)(cuenta + nudos);
    for (int i = 0; i <= nx; i++) corte[i] = xs[i] - xs[0];
    for (int j = 0; j <= ny; j++) corte[nx + 1 + j] = ys[j] - ys[0];
    T->n[0] = nx;
    T->n[1] = ny;
    T->corte[0] = corte;
    T->corte[1] = corte + nx + 1;
    T->t[0] = t;
    T->t[1] = t + nudos;
    T->S = (const double (*)[4])S;
    T->cuenta = cuenta;
    for (int e = 0; e < 2; e++) {
        T->paso[e] = paso[e];
        T->inv[e] = 1.0 / paso[e];
        T->cubos[e] = BP_PL_CUBOS / paso[e];
        T->cubo[e] = cubo + e * BP_PL_CUBOS;
        bp_pl_indice(T->corte[e], T->n[e], paso[e], cubo + e * BP_PL_CUBOS);
        bp_pl_terminos(T, e, color, t + (size_t)e * nudos);
        T->salto[e] = t + (size_t)(2 + e) * nudos;
        bp_pl_saltos(T->t[e], T->n[1 - e], T->n[e] + 1, t + (size_t)(2 + e) * nudos);
    }
    memset(S, 0, (size_t)(nx + 1) * sizeof(*S));
    for (int j = 0; j < ny; j++) {
        const double d = T->corte[1][j + 1] - T->corte[1][j];
        for (int i = 0; i <= nx; i++) {
            const size_t a = (size_t)(j * (nx + 1) + i);
            for (int k = 0; k < 4; k++) S[a + (size_t)nx + 1][k] = S[a][k] + d * t[a].F[k];
        }
    }
    corte[nx] = corte[nx + 1 + ny] = DBL_MAX;
    memset(cuenta, 0, nudos * sizeof(*cuenta));
    for (int j = 0; j < ny; j++) {
        bp_pl_cuenta *c = cuenta + j * (nx + 1), *d = c + nx + 1;
        for (int i = 0; i < nx; i++) {
            const short *h = &hoja[j * nx + i];
            const int izquierda = i == 0 || h[-1] != h[0], abajo = j == 0 || h[-nx] != h[0];
            c[i + 1].izquierda = c[i].izquierda + izquierda;
            d[i].abajo = c[i].abajo + abajo;
            d[i + 1].esquina = d[i].esquina + c[i + 1].esquina - c[i].esquina + (izquierda && abajo);
        }
    }
    return T;
}
