/* SPDX-License-Identifier: AGPL-3.0-only */
/* Instrucciones de las fuentes TrueType (Kripta Studios, 2026-12-25), escrito a partir de la especificación de OpenType,
 * «The TrueType Instruction Set». Se incluye en kripta_fnt_prog.c.
 *
 * El motor dibuja los contornos tal como están en 'glyf', sin ajustarlos a los píxeles, y a casi todas las fuentes les
 * basta. Otras, sobre todo chinas de los años noventa (DFKai-SB, MingLiU), guardan los trazos de cada letra sueltos y son
 * sus instrucciones las que los ponen en su sitio: sin ejecutarlas, las letras salen desmontadas. Con esas (tt_se_monta) el
 * contorno sale de ejecutarlas a TT_CUERPO píxeles por em, donde redondear a píxeles enteros ya no se ve. */
#define TT_CUERPO 1024            /* píxeles por em */
#define TT_MAX_INSTR 1000000L     /* instrucciones por glifo */
#define TT_MAX_INSTR_PRUEBA 60000L /* por programa y por letra al decidir si la fuente se monta */
#define TT_COMP_PRUEBA 64         /* componentes de una letra que se prueba */
#define TT_MAX_INSTR_MIRAR 1000000L /* entre todas las letras que se prueban: ver tt_se_monta */
#define TT_MAX_LLAMADAS 64
#define TT_MAX_TABLA 4096         /* funciones, almacén y puntos crepusculares; las fuentes que montan no llegan a 1.000 */
#define TT_MUESTRA 12             /* letras que se prueban */
#define TT_MAX_PUNTOS 40000
#define TT_MONTA 64.0             /* píxeles que ya no son un ajuste */
#define TT_FPGM_MINIMO 8192       /* bytes de 'fpgm' de las que montan: ver tt_se_monta */

typedef struct tt_vec {
    int32_t x, y; /* 2.14 en los vectores unidad; 26.6 en los puntos */
} tt_vec;

typedef struct tt_zona {
    tt_vec *uni, *org, *cur; /* sin escalar, escalados y ya movidos; 26.6 los dos últimos */
    uint8_t *fl;             /* 1: en la curva; 2 y 4: tocado en x y en y */
    const uint16_t *fin;     /* último punto de cada contorno */
    int n, nc;
} tt_zona;

typedef struct tt_def {
    const uint8_t *d; /* el programa que la define; NULL si no está definida */
    int n, ini;
} tt_def;

/* Lo que las instrucciones cambian y se hereda de 'prep' a las de cada glifo. */
typedef struct tt_estado {
    tt_vec proy, libre, dual;
    int rp[3], zp[3], bucle;
    int32_t minima, corte, corte_ancho, ancho;
    int base, paso;
    int redondeo; /* TT_R_*; con los dos últimos, periodo, fase y umbral */
    int32_t periodo, fase, umbral;
    bool gira;
    int control;
} tt_estado;
enum { TT_R_MEDIO, TT_R_ENTERO, TT_R_DOBLE, TT_R_ABAJO, TT_R_ARRIBA, TT_R_NADA, TT_R_SUPER };

/* Lo que queda tras 'fpgm' y 'prep': solo se lee, y cada glifo trabaja sobre su copia de la memoria. */
typedef struct tt_maquina {
    int32_t *mem; /* n_cvt valores y n_alm de almacén */
    int n_cvt, n_alm, n_pila, n_fun, n_crep;
    tt_def *fun, *ins; /* funciones, y las 256 instrucciones que la fuente puede definir */
    tt_vec *crep;      /* zona crepuscular: org y cur, n_crep de cada */
    tt_estado gs;
    int64_t escala; /* 16.16, de unidades de la fuente a 26.6 */
    size_t bytes;   /* los de todo lo anterior */
} tt_maquina;

typedef struct tt_ej {
    const tt_maquina *m;
    tt_maquina *haz; /* la misma, si se están ejecutando 'fpgm' o 'prep' */
    int32_t *pila, *cvt, *alm;
    int sp;
    tt_zona z[2];
    tt_estado g;
    int64_t escala_uni; /* la de `uni`: en un compuesto ya van en 26.6 */
    long quedan;
    bool mal;
} tt_ej;

/* Las sumas dan la vuelta, como en los programas para los que se escribieron las fuentes. */
static inline int32_t tt_mas(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static inline int32_t tt_menos(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
static inline int32_t tt_cabe32(int64_t v) { return v > INT32_MAX ? INT32_MAX : v < -INT32_MAX ? -INT32_MAX : (int32_t)v; }
/* a * b / c redondeado al más cercano */
static inline int32_t tt_muldiv(int64_t a, int64_t b, int64_t c) {
    if (c == 0) return INT32_MAX;
    int64_t p = a * b;
    const bool neg = (p < 0) != (c < 0);
    if (p < 0) p = -p;
    if (c < 0) c = -c;
    p = (p + c / 2) / c;
    return tt_cabe32(neg ? -p : p);
}
static inline int32_t tt_escalar(int32_t v, int64_t escala) { return tt_muldiv(v, escala, 65536); }

static inline int32_t tt_punto(tt_vec v, int32_t x, int32_t y) {
    return tt_cabe32(((int64_t)v.x * x + (int64_t)v.y * y + 0x2000) >> 14);
}
static inline tt_vec tt_resta(tt_vec a, tt_vec b) { return (tt_vec){tt_menos(a.x, b.x), tt_menos(a.y, b.y)}; }
static inline int32_t tt_proy(const tt_ej *e, tt_vec v) { return tt_punto(e->g.proy, v.x, v.y); }
static inline int32_t tt_dual(const tt_ej *e, tt_vec v) { return tt_punto(e->g.dual, v.x, v.y); }

static tt_vec tt_unidad(double x, double y) {
    const double h = hypot(x, y);
    if (!(h > 0.0)) return (tt_vec){0x4000, 0};
    return (tt_vec){(int32_t)lround(x / h * 16384.0), (int32_t)lround(y / h * 16384.0)};
}

static int32_t tt_redondear(const tt_estado *g, int32_t v) {
    const bool neg = v < 0;
    int64_t a = neg ? -(int64_t)v : v, r;
    switch (g->redondeo) {
    case TT_R_MEDIO: r = (a & ~63LL) + 32; break;
    case TT_R_ENTERO: r = (a + 32) & ~63LL; break;
    case TT_R_DOBLE: r = (a + 16) & ~31LL; break;
    case TT_R_ABAJO: r = a & ~63LL; break;
    case TT_R_ARRIBA: r = (a + 63) & ~63LL; break;
    case TT_R_SUPER: {
        const int64_t t = a - g->fase + g->umbral;
        r = (t >= 0 ? t / g->periodo : -((g->periodo - 1 - t) / g->periodo)) * g->periodo + g->fase;
        if (r < 0) r = g->fase;
        break;
    }
    default: r = a;
    }
    return tt_cabe32(neg ? -r : r);
}

static inline tt_zona *tt_zp(tt_ej *e, int i) { return &e->z[e->g.zp[i]]; }

static inline bool tt_hay(tt_ej *e, const tt_zona *z, int p) {
    if (p >= 0 && p < z->n) return true;
    e->mal = true;
    return false;
}

/* F·P, el coseno entre los vectores libre y de proyección; nunca casi cero, para no lanzar los puntos al infinito */
static inline int32_t tt_fp(const tt_ej *e) {
    const int32_t v = (int32_t)(((int64_t)e->g.proy.x * e->g.libre.x + (int64_t)e->g.proy.y * e->g.libre.y) >> 14);
    return v > -0x400 && v < 0x400 ? 0x4000 : v;
}

/* Mueve un punto por el vector libre hasta que su proyección crezca d. */
static void tt_mover(tt_ej *e, tt_zona *z, int p, int32_t d) {
    const int32_t fp = tt_fp(e);
    if (e->g.libre.x) {
        z->cur[p].x = tt_mas(z->cur[p].x, tt_muldiv(d, e->g.libre.x, fp));
        z->fl[p] |= 2;
    }
    if (e->g.libre.y) {
        z->cur[p].y = tt_mas(z->cur[p].y, tt_muldiv(d, e->g.libre.y, fp));
        z->fl[p] |= 4;
    }
}

/* La distancia original entre dos puntos, por el vector dual: sin escalar, y por eso sin redondeo, si no son crepusculares. */
static int32_t tt_original(const tt_ej *e, const tt_zona *za, int a, const tt_zona *zb, int b) {
    if (za == &e->z[0] || zb == &e->z[0]) return tt_dual(e, tt_resta(za->org[a], zb->org[b]));
    return tt_escalar(tt_dual(e, tt_resta(za->uni[a], zb->uni[b])), e->escala_uni);
}

/* IUP en un eje: los puntos p1..p2 entre los tocados r1 y r2. */
static void tt_interpolar(tt_zona *z, bool y, int p1, int p2, int r1, int r2) {
#define TT_EJE(v, i) (y ? (v)[i].y : (v)[i].x)
    if (p1 > p2) return;
    if (TT_EJE(z->uni, r1) > TT_EJE(z->uni, r2)) {
        const int t = r1;
        r1 = r2;
        r2 = t;
    }
    const int32_t u1 = TT_EJE(z->uni, r1), u2 = TT_EJE(z->uni, r2), o1 = TT_EJE(z->org, r1), o2 = TT_EJE(z->org, r2);
    const int32_t c1 = TT_EJE(z->cur, r1), c2 = TT_EJE(z->cur, r2), d1 = tt_menos(c1, o1), d2 = tt_menos(c2, o2);
    for (int i = p1; i <= p2; i++) {
        const int32_t o = TT_EJE(z->org, i);
        int32_t v;
        if (o <= o1) v = tt_mas(o, d1);
        else if (o >= o2) v = tt_mas(o, d2);
        else if (c1 == c2 || u1 == u2) v = c1;
        else v = tt_mas(c1, tt_muldiv(tt_menos(TT_EJE(z->uni, i), u1), tt_menos(c2, c1), tt_menos(u2, u1)));
        if (y) z->cur[i].y = v;
        else z->cur[i].x = v;
    }
}
static void tt_iup(tt_zona *z, bool y) {
    const uint8_t marca = y ? 4 : 2;
    int ini = 0;
    for (int c = 0; c < z->nc; c++) {
        const int fin = z->fin[c];
        if (fin >= z->n) return;
        int p = ini;
        while (p <= fin && !(z->fl[p] & marca)) p++;
        if (p <= fin) {
            const int primero = p;
            int ultimo = p;
            for (p++; p <= fin; p++) {
                if (!(z->fl[p] & marca)) continue;
                tt_interpolar(z, y, ultimo + 1, p - 1, ultimo, p);
                ultimo = p;
            }
            if (ultimo == primero) { /* uno solo: se corre el contorno entero */
                const int32_t d = tt_menos(TT_EJE(z->cur, primero), TT_EJE(z->org, primero));
                for (int i = ini; i <= fin; i++) {
                    if (i == primero) continue;
                    if (y) z->cur[i].y = tt_mas(z->cur[i].y, d);
                    else z->cur[i].x = tt_mas(z->cur[i].x, d);
                }
            } else {
                tt_interpolar(z, y, ultimo + 1, fin, ultimo, primero);
                tt_interpolar(z, y, ini, primero - 1, ultimo, primero);
            }
        }
        ini = fin + 1;
    }
#undef TT_EJE
}

/* Bytes que ocupa la instrucción que empieza en ip, con lo que lleva detrás. */
static int tt_largo(const uint8_t *d, int n, int ip) {
    const int op = d[ip];
    if (op == 0x40) return ip + 1 < n ? 2 + d[ip + 1] : 2;
    if (op == 0x41) return ip + 1 < n ? 2 + 2 * d[ip + 1] : 2;
    if (op >= 0xB0 && op <= 0xB7) return 2 + op - 0xB0;
    if (op >= 0xB8 && op <= 0xBF) return 3 + 2 * (op - 0xB8);
    return 1;
}

/* Salta desde ip, tras un IF falso o un ELSE, hasta después de su ELSE (si vale) o de su EIF. */
static int tt_saltar(tt_ej *e, const uint8_t *d, int n, int ip, bool en_else) {
    for (int hondo = 0; ip < n && e->quedan > 0; ip += tt_largo(d, n, ip)) {
        e->quedan--;
        if (d[ip] == 0x58) hondo++;
        else if (d[ip] == 0x59 && hondo-- == 0) return ip + 1;
        else if (d[ip] == 0x1B && hondo == 0 && en_else) return ip + 1;
    }
    e->mal = true;
    return n;
}

static void tt_super(tt_estado *g, int32_t sel, double rejilla) {
    static const double periodos[] = {0.5, 1.0, 2.0, 1.0};
    const double p = periodos[(sel >> 6) & 3] * rejilla;
    g->redondeo = TT_R_SUPER;
    g->periodo = (int32_t)p;
    g->fase = (int32_t)(p * ((sel >> 4) & 3) / 4.0);
    g->umbral = (sel & 15) ? (int32_t)(p * ((sel & 15) - 4) / 8.0) : g->periodo - 1;
}

/* Cuánto se ha movido el punto de referencia de SHP, SHC y SHZ, llevado al vector libre. */
static bool tt_movido(tt_ej *e, int op, tt_vec *d, const tt_zona **zr, int *ref) {
    const tt_zona *z = tt_zp(e, (op & 1) ? 0 : 1);
    const int p = e->g.rp[(op & 1) ? 1 : 2];
    *zr = z;
    *ref = p;
    if (!tt_hay(e, z, p)) return false;
    const int32_t v = tt_proy(e, tt_resta(z->cur[p], z->org[p])), fp = tt_fp(e);
    *d = (tt_vec){tt_muldiv(v, e->g.libre.x, fp), tt_muldiv(v, e->g.libre.y, fp)};
    return true;
}
static void tt_correr(const tt_ej *e, tt_zona *z, int p, tt_vec d, bool toca) {
    if (e->g.libre.x) {
        z->cur[p].x = tt_mas(z->cur[p].x, d.x);
        if (toca) z->fl[p] |= 2;
    }
    if (e->g.libre.y) {
        z->cur[p].y = tt_mas(z->cur[p].y, d.y);
        if (toca) z->fl[p] |= 4;
    }
}

/* DELTAP y DELTAC: la corrección para este cuerpo que pide `arg`, si pide alguna. */
static bool tt_delta(const tt_estado *g, int32_t arg, int suma, int32_t *d) {
    if (g->base + suma + ((arg >> 4) & 15) != TT_CUERPO) return false;
    const int k = (arg & 15) - 8;
    *d = (k >= 0 ? k + 1 : k) * (64 >> g->paso);
    return true;
}

static void tt_ejecutar(tt_ej *e, const uint8_t *prog, int n_prog) {
    struct {
        const uint8_t *d;
        int n, ip, veces;
        tt_def def;
    } llam[TT_MAX_LLAMADAS];
    int prof = 0, ip = 0;
    const uint8_t *d = prog;
    int n = n_prog;
    const tt_maquina *const m = e->m;
    const int tope = m->n_pila;
    int32_t *const pila = e->pila;
    tt_estado *const g = &e->g;
/* saca un valor; con la pila vacía es 0, como en los demás intérpretes */
#define SACA() (e->sp > 0 ? pila[--e->sp] : 0)
#define METE(v)                       \
    do {                              \
        const int32_t v_ = (v);       \
        if (e->sp >= tope) goto mal;  \
        pila[e->sp++] = v_;           \
    } while (0)
    while (ip < n) {
        if (--e->quedan <= 0 || e->mal) goto mal;
        const int op = d[ip];
        int sig = ip + tt_largo(d, n, ip);
        if (sig > n) goto mal;
        if (op >= 0xE0) { /* MIRP */
            const int32_t nc = SACA();
            const int p = SACA(), r = g->rp[0];
            tt_zona *z1 = tt_zp(e, 1), *z0 = tt_zp(e, 0);
            if (!tt_hay(e, z1, p) || !tt_hay(e, z0, r)) goto mal;
            int32_t c = nc >= 0 && nc < m->n_cvt ? e->cvt[nc] : 0;
            if (llabs((int64_t)c - g->ancho) < g->corte_ancho) c = c >= 0 ? g->ancho : -g->ancho;
            if (g->zp[1] == 0) {
                z1->org[p].x = tt_mas(z0->org[r].x, tt_muldiv(c, g->libre.x, 0x4000));
                z1->org[p].y = tt_mas(z0->org[r].y, tt_muldiv(c, g->libre.y, 0x4000));
                z1->cur[p] = z1->org[p];
            }
            const int32_t o = tt_dual(e, tt_resta(z1->org[p], z0->org[r])), a = tt_proy(e, tt_resta(z1->cur[p], z0->cur[r]));
            if (g->gira && ((o ^ c) < 0)) c = tt_menos(0, c);
            if (op & 4) {
                if (g->zp[0] == g->zp[1] && llabs((int64_t)c - o) > g->corte) c = o;
                c = tt_redondear(g, c);
            }
            if (op & 8) {
                if (o >= 0) c = c < g->minima ? g->minima : c;
                else c = c > -g->minima ? -g->minima : c;
            }
            tt_mover(e, z1, p, tt_menos(c, a));
            g->rp[1] = r;
            g->rp[2] = p;
            if (op & 16) g->rp[0] = p;
        } else if (op >= 0xC0) { /* MDRP */
            const int p = SACA(), r = g->rp[0];
            tt_zona *z1 = tt_zp(e, 1), *z0 = tt_zp(e, 0);
            if (!tt_hay(e, z1, p) || !tt_hay(e, z0, r)) goto mal;
            int32_t o = tt_original(e, z1, p, z0, r);
            if (llabs((int64_t)o - g->ancho) < g->corte_ancho) o = o >= 0 ? g->ancho : -g->ancho;
            int32_t c = (op & 4) ? tt_redondear(g, o) : o;
            if (op & 8) {
                if (o >= 0) c = c < g->minima ? g->minima : c;
                else c = c > -g->minima ? -g->minima : c;
            }
            tt_mover(e, z1, p, tt_menos(c, tt_proy(e, tt_resta(z1->cur[p], z0->cur[r]))));
            g->rp[1] = r;
            g->rp[2] = p;
            if (op & 16) g->rp[0] = p;
        } else if (op >= 0xB0 || op == 0x40 || op == 0x41) { /* PUSHB, PUSHW, NPUSHB y NPUSHW */
            const bool dos = op >= 0xB8 || op == 0x41;
            const int ini = ip + (op >= 0xB0 ? 1 : 2);
            e->quedan -= (sig - ini) / 8; /* mete hasta 255 */
            for (int i = ini; i < sig; i += dos ? 2 : 1) METE(dos ? (int16_t)((d[i] << 8) | d[i + 1]) : d[i]);
        } else switch (op) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: { /* SVTCA, SPVTCA, SFVTCA */
            const tt_vec v = (op & 1) ? (tt_vec){0x4000, 0} : (tt_vec){0, 0x4000};
            if (op < 4) g->proy = g->dual = v;
            if (op < 2 || op >= 4) g->libre = v;
            break;
        }
        case 0x06: case 0x07: case 0x08: case 0x09: { /* SPVTL, SFVTL */
            const int a = SACA(), b = SACA(); /* a en zp2, b en zp1 */
            const tt_zona *z1 = tt_zp(e, 1), *z2 = tt_zp(e, 2);
            if (!tt_hay(e, z2, a) || !tt_hay(e, z1, b)) goto mal;
            const tt_vec v = tt_resta(z1->cur[b], z2->cur[a]);
            const tt_vec u = (op & 1) && (v.x || v.y) ? tt_unidad(-(double)v.y, v.x) : tt_unidad(v.x, v.y);
            if (op < 8) g->proy = g->dual = u;
            else g->libre = u;
            break;
        }
        case 0x0A: case 0x0B: { /* SPVFS, SFVFS */
            const int16_t y = (int16_t)SACA(), x = (int16_t)SACA();
            const tt_vec u = tt_unidad(x, y);
            if (op == 0x0A) g->proy = g->dual = u;
            else g->libre = u;
            break;
        }
        case 0x0C: case 0x0D: { /* GPV, GFV */
            const tt_vec v = op == 0x0C ? g->proy : g->libre;
            METE(v.x);
            METE(v.y);
            break;
        }
        case 0x0E: g->libre = g->proy; break; /* SFVTPV */
        case 0x0F: { /* ISECT */
            e->quedan--; /* cuesta el doble que las demás */
            const int b1 = SACA(), b0 = SACA(), a1 = SACA(), a0 = SACA(), p = SACA();
            const tt_zona *z0 = tt_zp(e, 0), *z1 = tt_zp(e, 1);
            tt_zona *z2 = tt_zp(e, 2);
            if (!tt_hay(e, z0, b0) || !tt_hay(e, z0, b1) || !tt_hay(e, z1, a0) || !tt_hay(e, z1, a1) || !tt_hay(e, z2, p)) goto mal;
            const tt_vec A = z1->cur[a0], B = z0->cur[b0], A1 = z1->cur[a1], B1 = z0->cur[b1];
            const double ax = (double)A1.x - A.x, ay = (double)A1.y - A.y, bx = (double)B1.x - B.x, by = (double)B1.y - B.y;
            const double det = ay * bx - ax * by, esc = ax * bx + ay * by;
            if (19.0 * fabs(det) > fabs(esc)) {
                const double t = (((double)B.y - A.y) * bx - ((double)B.x - A.x) * by) / det;
                z2->cur[p] = (tt_vec){tt_cabe32(llround(fmax(-2e9, fmin(2e9, A.x + t * ax)))), tt_cabe32(llround(fmax(-2e9, fmin(2e9, A.y + t * ay))))};
            } else { /* casi paralelas: en medio de las cuatro */
                z2->cur[p] = (tt_vec){(int32_t)(((int64_t)A.x + A1.x + B.x + B1.x) / 4), (int32_t)(((int64_t)A.y + A1.y + B.y + B1.y) / 4)};
            }
            z2->fl[p] |= 6;
            break;
        }
        case 0x10: case 0x11: case 0x12: g->rp[op - 0x10] = SACA(); break; /* SRP0 a SRP2 */
        case 0x13: case 0x14: case 0x15: case 0x16: { /* SZP0 a SZP2, SZPS */
            const int z = SACA();
            if (z != 0 && z != 1) goto mal;
            if (op == 0x16) g->zp[0] = g->zp[1] = g->zp[2] = z;
            else g->zp[op - 0x13] = z;
            break;
        }
        case 0x17: { /* SLOOP */
            const int32_t v = SACA();
            if (v < 0) goto mal;
            g->bucle = v > 0xFFFF ? 0xFFFF : v;
            e->quedan -= g->bucle; /* cada vuelta de la que lo use cuenta como una instrucción */
            break;
        }
        case 0x18: g->redondeo = TT_R_ENTERO; break;
        case 0x19: g->redondeo = TT_R_MEDIO; break;
        case 0x1A: g->minima = tt_cabe32(SACA()); break;
        case 0x1B: sig = tt_saltar(e, d, n, sig, false); break; /* ELSE, tras la parte cierta */
        case 0x1C: case 0x78: case 0x79: { /* JMPR, JROT, JROF */
            const bool si = op == 0x1C || (SACA() != 0) == (op == 0x78);
            const int32_t salto = SACA();
            if (!si) break;
            const int64_t a = (int64_t)ip + salto;
            if (salto == 0 || a < 0 || a > n) goto mal;
            sig = (int)a;
            break;
        }
        case 0x1D: g->corte = SACA(); break;
        case 0x1E: g->corte_ancho = SACA(); break;
        case 0x1F: g->ancho = tt_escalar(SACA(), m->escala); break;
        case 0x20: { /* DUP */
            const int32_t v = SACA();
            METE(v);
            METE(v);
            break;
        }
        case 0x21: (void)SACA(); break;
        case 0x22: e->sp = 0; break;
        case 0x23: { /* SWAP */
            const int32_t a = SACA(), b = SACA();
            METE(a);
            METE(b);
            break;
        }
        case 0x24: METE(e->sp); break;
        case 0x25: case 0x26: { /* CINDEX, MINDEX */
            const int32_t k = SACA();
            if (k <= 0 || k > e->sp) goto mal;
            const int32_t v = pila[e->sp - k];
            if (op == 0x26) {
                memmove(&pila[e->sp - k], &pila[e->sp - k + 1], (size_t)(k - 1) * sizeof(*pila));
                e->sp--;
                e->quedan -= k / 16;
            }
            METE(v);
            break;
        }
        case 0x27: { /* ALIGNPTS */
            const int b = SACA(), a = SACA();
            tt_zona *z1 = tt_zp(e, 1), *z0 = tt_zp(e, 0);
            if (!tt_hay(e, z1, a) || !tt_hay(e, z0, b)) goto mal;
            const int32_t v = tt_proy(e, tt_resta(z0->cur[b], z1->cur[a])) / 2;
            tt_mover(e, z1, a, v);
            tt_mover(e, z0, b, -v);
            break;
        }
        case 0x29: { /* UTP */
            const int p = SACA();
            tt_zona *z = tt_zp(e, 0);
            if (!tt_hay(e, z, p)) goto mal;
            z->fl[p] &= (uint8_t) ~((g->libre.x ? 2 : 0) | (g->libre.y ? 4 : 0));
            break;
        }
        case 0x2A: case 0x2B: { /* LOOPCALL, CALL */
            const int32_t f = SACA(), veces = op == 0x2A ? SACA() : 1;
            if (f < 0 || f >= m->n_fun || !m->fun[f].d || prof >= TT_MAX_LLAMADAS) goto mal;
            if (veces <= 0) break;
            llam[prof].d = d;
            llam[prof].n = n;
            llam[prof].ip = sig;
            llam[prof].veces = veces;
            llam[prof++].def = m->fun[f];
            d = m->fun[f].d;
            n = m->fun[f].n;
            sig = m->fun[f].ini;
            break;
        }
        case 0x2C: case 0x89: { /* FDEF, IDEF: solo en 'fpgm' y 'prep' */
            const int32_t f = SACA();
            if (!e->haz || prof || f < 0 || f >= (op == 0x2C ? m->n_fun : 256)) goto mal;
            *(op == 0x2C ? &e->haz->fun[f] : &e->haz->ins[f]) = (tt_def){d, n, sig};
            while (sig < n && d[sig] != 0x2D) {
                if (d[sig] == 0x2C || d[sig] == 0x89) goto mal;
                e->quedan--;
                sig += tt_largo(d, n, sig);
            }
            if (sig >= n) goto mal;
            sig++;
            break;
        }
        case 0x2D: /* ENDF */
            if (prof == 0) goto mal;
            if (--llam[prof - 1].veces > 0) {
                sig = llam[prof - 1].def.ini;
            } else {
                prof--;
                d = llam[prof].d;
                n = llam[prof].n;
                sig = llam[prof].ip;
            }
            break;
        case 0x2E: case 0x2F: { /* MDAP */
            const int p = SACA();
            tt_zona *z = tt_zp(e, 0);
            if (!tt_hay(e, z, p)) goto mal;
            const int32_t v = tt_proy(e, z->cur[p]);
            tt_mover(e, z, p, (op & 1) ? tt_menos(tt_redondear(g, v), v) : 0);
            g->rp[0] = g->rp[1] = p;
            break;
        }
        case 0x30: case 0x31: tt_iup(&e->z[1], op == 0x30); e->quedan -= e->z[1].n / 4; break;
        case 0x32: case 0x33: { /* SHP */
            tt_vec v;
            const tt_zona *zr;
            int ref;
            if (!tt_movido(e, op, &v, &zr, &ref)) goto mal;
            tt_zona *z = tt_zp(e, 2);
            for (; g->bucle > 0; g->bucle--) {
                const int p = SACA();
                if (!tt_hay(e, z, p)) goto mal;
                tt_correr(e, z, p, v, true);
            }
            g->bucle = 1;
            break;
        }
        case 0x34: case 0x35: case 0x36: case 0x37: { /* SHC, SHZ */
            const int c = SACA();
            tt_vec v;
            const tt_zona *zr;
            int ref;
            if (!tt_movido(e, op, &v, &zr, &ref)) goto mal;
            tt_zona *z = tt_zp(e, 2);
            int ini = 0, fin;
            if (op <= 0x35) {
                if (c < 0 || c >= (g->zp[2] == 0 ? 1 : z->nc)) goto mal;
                if (c > 0) ini = z->fin[c - 1] + 1;
                fin = g->zp[2] == 0 ? z->n : z->fin[c] + 1;
            } else {
                if (c < 0 || c > 1) goto mal;
                fin = g->zp[2] == 0 ? z->n : z->nc > 0 ? z->fin[z->nc - 1] + 1 : 0;
            }
            if (fin > z->n) goto mal;
            for (int p = ini; p < fin; p++)
                if (!(zr == z && p == ref)) tt_correr(e, z, p, v, op <= 0x35);
            e->quedan -= (fin - ini) / 8;
            break;
        }
        case 0x38: { /* SHPIX */
            const int32_t k = SACA();
            const tt_vec v = {tt_muldiv(k, g->libre.x, 0x4000), tt_muldiv(k, g->libre.y, 0x4000)};
            tt_zona *z = tt_zp(e, 2);
            for (; g->bucle > 0; g->bucle--) {
                const int p = SACA();
                if (!tt_hay(e, z, p)) goto mal;
                tt_correr(e, z, p, v, true);
            }
            g->bucle = 1;
            break;
        }
        case 0x39: { /* IP */
            tt_zona *z0 = tt_zp(e, 0), *z1 = tt_zp(e, 1), *z2 = tt_zp(e, 2);
            const int r1 = g->rp[1], r2 = g->rp[2];
            if (!tt_hay(e, z0, r1) || !tt_hay(e, z1, r2)) goto mal;
            const int32_t antes = tt_original(e, z1, r2, z0, r1), ahora = tt_proy(e, tt_resta(z1->cur[r2], z0->cur[r1]));
            for (; g->bucle > 0; g->bucle--) {
                const int p = SACA();
                if (!tt_hay(e, z2, p)) goto mal;
                const int32_t o = tt_original(e, z2, p, z0, r1), a = tt_proy(e, tt_resta(z2->cur[p], z0->cur[r1]));
                tt_mover(e, z2, p, tt_menos(o && antes ? tt_muldiv(o, ahora, antes) : o, a));
            }
            g->bucle = 1;
            break;
        }
        case 0x3A: case 0x3B: { /* MSIRP */
            const int32_t v = SACA();
            const int p = SACA(), r = g->rp[0];
            tt_zona *z1 = tt_zp(e, 1), *z0 = tt_zp(e, 0);
            if (!tt_hay(e, z1, p) || !tt_hay(e, z0, r)) goto mal;
            if (g->zp[1] == 0) {
                const int32_t fp = tt_fp(e);
                z1->org[p].x = tt_mas(z0->org[r].x, tt_muldiv(v, g->libre.x, fp));
                z1->org[p].y = tt_mas(z0->org[r].y, tt_muldiv(v, g->libre.y, fp));
                z1->cur[p] = z1->org[p];
            }
            tt_mover(e, z1, p, tt_menos(v, tt_proy(e, tt_resta(z1->cur[p], z0->cur[r]))));
            g->rp[1] = r;
            g->rp[2] = p;
            if (op & 1) g->rp[0] = p;
            break;
        }
        case 0x3C: { /* ALIGNRP */
            tt_zona *z1 = tt_zp(e, 1), *z0 = tt_zp(e, 0);
            const int r = g->rp[0];
            if (!tt_hay(e, z0, r)) goto mal;
            for (; g->bucle > 0; g->bucle--) {
                const int p = SACA();
                if (!tt_hay(e, z1, p)) goto mal;
                tt_mover(e, z1, p, tt_menos(0, tt_proy(e, tt_resta(z1->cur[p], z0->cur[r]))));
            }
            g->bucle = 1;
            break;
        }
        case 0x3D: g->redondeo = TT_R_DOBLE; break;
        case 0x3E: case 0x3F: { /* MIAP */
            const int32_t nc = SACA();
            const int p = SACA();
            tt_zona *z = tt_zp(e, 0);
            if (!tt_hay(e, z, p)) goto mal;
            int32_t c = nc >= 0 && nc < m->n_cvt ? e->cvt[nc] : 0;
            if (g->zp[0] == 0) z->org[p] = z->cur[p] = (tt_vec){tt_muldiv(c, g->libre.x, 0x4000), tt_muldiv(c, g->libre.y, 0x4000)};
            const int32_t a = tt_proy(e, z->cur[p]);
            if (op & 1) {
                if (llabs((int64_t)c - a) > g->corte) c = a;
                c = tt_redondear(g, c);
            }
            tt_mover(e, z, p, tt_menos(c, a));
            g->rp[0] = g->rp[1] = p;
            break;
        }
        case 0x42: case 0x43: { /* WS, RS */
            const int32_t v = op == 0x42 ? SACA() : 0, i = SACA();
            const bool cabe_i = i >= 0 && i < m->n_alm;
            if (op == 0x43) METE(cabe_i ? e->alm[i] : 0);
            else if (cabe_i) e->alm[i] = v;
            break;
        }
        case 0x44: case 0x70: { /* WCVTP, WCVTF */
            const int32_t v = SACA(), i = SACA();
            if (i >= 0 && i < m->n_cvt) e->cvt[i] = op == 0x44 ? v : tt_escalar(v, m->escala);
            break;
        }
        case 0x45: { /* RCVT */
            const int32_t i = SACA();
            METE(i >= 0 && i < m->n_cvt ? e->cvt[i] : 0);
            break;
        }
        case 0x46: case 0x47: { /* GC */
            const int p = SACA();
            const tt_zona *z = tt_zp(e, 2);
            if (!tt_hay(e, z, p)) goto mal;
            METE((op & 1) ? tt_dual(e, z->org[p]) : tt_proy(e, z->cur[p]));
            break;
        }
        case 0x48: { /* SCFS */
            const int32_t v = SACA();
            const int p = SACA();
            tt_zona *z = tt_zp(e, 2);
            if (!tt_hay(e, z, p)) goto mal;
            tt_mover(e, z, p, tt_menos(v, tt_proy(e, z->cur[p])));
            if (g->zp[2] == 0) z->org[p] = z->cur[p];
            break;
        }
        case 0x49: case 0x4A: { /* MD */
            const int b = SACA(), a = SACA(); /* b en zp1 y a en zp0 */
            const tt_zona *z0 = tt_zp(e, 0), *z1 = tt_zp(e, 1);
            if (!tt_hay(e, z0, a) || !tt_hay(e, z1, b)) goto mal;
            METE((op & 1) ? tt_proy(e, tt_resta(z0->cur[a], z1->cur[b])) : tt_original(e, z0, a, z1, b));
            break;
        }
        case 0x4B: case 0x4C: METE(TT_CUERPO); break; /* MPPEM, MPS */
        case 0x4D: g->gira = true; break;
        case 0x4E: g->gira = false; break;
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x5A: case 0x5B: { /* comparaciones, AND y OR */
            const int32_t b = SACA(), a = SACA();
            METE(op == 0x50 ? a < b : op == 0x51 ? a <= b : op == 0x52 ? a > b : op == 0x53 ? a >= b : op == 0x54 ? a == b
                 : op == 0x55 ? a != b : op == 0x5A ? (a && b) : (a || b));
            break;
        }
        case 0x56: case 0x57: { /* ODD, EVEN */
            const int32_t v = SACA();
            METE(((tt_redondear(g, v) & 127) == 64) == (op == 0x56));
            break;
        }
        case 0x58: /* IF */
            if (SACA() == 0) sig = tt_saltar(e, d, n, sig, true);
            break;
        case 0x59: break;
        case 0x5C: { /* NOT */
            const int32_t v = SACA();
            METE(!v);
            break;
        }
        case 0x5D: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: { /* DELTAP1 a 3, DELTAC1 a 3 */
            const int32_t k = SACA();
            const int suma = op == 0x5D || op == 0x73 ? 0 : op == 0x71 || op == 0x74 ? 16 : 32;
            tt_zona *z = tt_zp(e, 0);
            if (k < 0) goto mal;
            for (int32_t i = 0; i < k && e->sp > 0; i++) {
                const int32_t cual = SACA(), arg = SACA();
                int32_t v;
                e->quedan--;
                if (!tt_delta(g, arg, suma, &v)) continue;
                if (op >= 0x73) {
                    if (cual >= 0 && cual < m->n_cvt) e->cvt[cual] = tt_mas(e->cvt[cual], v);
                } else if (cual >= 0 && cual < z->n) {
                    tt_mover(e, z, cual, v);
                }
            }
            break;
        }
        case 0x5E: g->base = (uint16_t)SACA(); break;
        case 0x5F: { /* SDS */
            const int32_t v = SACA();
            if (v < 0 || v > 6) goto mal;
            g->paso = v;
            break;
        }
        case 0x60: case 0x61: case 0x62: case 0x63: case 0x8B: case 0x8C: { /* ADD, SUB, DIV, MUL, MAX, MIN */
            const int32_t b = SACA(), a = SACA();
            if (op == 0x62 && b == 0) goto mal;
            METE(op == 0x60 ? tt_mas(a, b) : op == 0x61 ? tt_menos(a, b) : op == 0x62 ? tt_cabe32((int64_t)a * 64 / b)
                 : op == 0x63 ? tt_muldiv(a, b, 64) : (a > b) == (op == 0x8B) ? a : b);
            break;
        }
        case 0x64: case 0x65: { /* ABS, NEG */
            const int32_t v = SACA();
            METE(op == 0x65 || v < 0 ? tt_menos(0, v) : v);
            break;
        }
        case 0x66: case 0x67: { /* FLOOR, CEILING */
            const int32_t v = SACA();
            METE((op == 0x66 ? v : tt_mas(v, 63)) & ~63);
            break;
        }
        case 0x68: case 0x69: case 0x6A: case 0x6B: { /* ROUND */
            const int32_t v = SACA();
            METE(tt_redondear(g, v));
            break;
        }
        case 0x6C: case 0x6D: case 0x6E: case 0x6F: break; /* NROUND: sin compensación del aparato, lo mismo */
        case 0x76: tt_super(g, SACA(), 64.0); break;
        case 0x77: tt_super(g, SACA(), 64.0 * 0.70710678118654752); break;
        case 0x7A: g->redondeo = TT_R_NADA; break;
        case 0x7C: g->redondeo = TT_R_ARRIBA; break;
        case 0x7D: g->redondeo = TT_R_ABAJO; break;
        case 0x4F: case 0x7E: case 0x7F: case 0x85: case 0x8D: (void)SACA(); break; /* DEBUG, SANGW, AA, SCANCTRL, SCANTYPE */
        case 0x80: { /* FLIPPT */
            tt_zona *z = &e->z[1];
            for (; g->bucle > 0; g->bucle--) {
                const int p = SACA();
                if (!tt_hay(e, z, p)) goto mal;
                z->fl[p] ^= 1;
            }
            g->bucle = 1;
            break;
        }
        case 0x81: case 0x82: { /* FLIPRGON, FLIPRGOFF */
            const int b = SACA(), a = SACA();
            tt_zona *z = &e->z[1];
            if (!tt_hay(e, z, a) || !tt_hay(e, z, b)) goto mal;
            for (int p = a; p <= b; p++) z->fl[p] = (uint8_t)((z->fl[p] & ~1) | (op == 0x81));
            e->quedan -= b > a ? (b - a) / 8 : 0;
            break;
        }
        case 0x86: case 0x87: { /* SDPVTL */
            const int a = SACA(), b = SACA(); /* a en zp2, b en zp1 */
            const tt_zona *z1 = tt_zp(e, 1), *z2 = tt_zp(e, 2);
            if (!tt_hay(e, z2, a) || !tt_hay(e, z1, b)) goto mal;
            const tt_vec o = tt_resta(z1->org[b], z2->org[a]), c = tt_resta(z1->cur[b], z2->cur[a]);
            g->dual = (op & 1) && (o.x || o.y) ? tt_unidad(-(double)o.y, o.x) : tt_unidad(o.x, o.y);
            g->proy = (op & 1) && (c.x || c.y) ? tt_unidad(-(double)c.y, c.x) : tt_unidad(c.x, c.y);
            break;
        }
        case 0x88: { /* GETINFO: la versión 35, con grises */
            const int32_t v = SACA();
            METE(((v & 1) ? 35 : 0) | ((v & 32) ? 1 << 12 : 0));
            break;
        }
        case 0x8A: { /* ROLL */
            const int32_t a = SACA(), b = SACA(), c = SACA();
            METE(b);
            METE(a);
            METE(c);
            break;
        }
        case 0x8E: { /* INSTCTRL */
            const int32_t cual = SACA(), v = SACA();
            if (e->haz && (cual == 1 || cual == 2)) g->control = (g->control & ~cual) | (v ? cual : 0);
            break;
        }
        default: /* las que la fuente define; las demás no hacen nada */
            if (!m->ins[op].d) goto mal;
            if (prof >= TT_MAX_LLAMADAS) goto mal;
            llam[prof].d = d;
            llam[prof].n = n;
            llam[prof].ip = sig;
            llam[prof].veces = 1;
            llam[prof++].def = m->ins[op];
            d = m->ins[op].d;
            n = m->ins[op].n;
            sig = m->ins[op].ini;
        }
        ip = sig;
    }
    if (prof == 0) return;
mal:
    e->mal = true;
#undef SACA
#undef METE
}

static void tt_maquina_liberar(tt_maquina *m) {
    if (!m) return;
    free(m->mem);
    free(m->fun);
    free(m->ins);
    free(m->crep);
    free(m);
}

static const tt_estado TT_INICIO = {{0x4000, 0}, {0x4000, 0}, {0x4000, 0}, {0, 0, 0}, {1, 1, 1}, 1, 64, 68, 0, 0, 9, 3, TT_R_ENTERO, 64, 0, 0, true, 0};

/* Lo que cada programa encuentra como al empezar, aunque el anterior lo cambiara. */
static void tt_estado_nuevo(tt_estado *g) {
    g->proy = g->libre = g->dual = TT_INICIO.proy;
    memcpy(g->rp, TT_INICIO.rp, sizeof(g->rp));
    memcpy(g->zp, TT_INICIO.zp, sizeof(g->zp));
    g->bucle = 1;
    g->redondeo = TT_R_ENTERO;
}

/* Zona de n puntos, en un solo bloque (se suelta con free(z->uni)). */
static bool tt_zona_nueva(tt_zona *z, int n) {
    memset(z, 0, sizeof(*z));
    z->uni = (tt_vec *)calloc((size_t)n + 1u, 3u * sizeof(tt_vec) + 1u);
    if (!z->uni) return false;
    z->org = z->uni + n;
    z->cur = z->org + n;
    z->fl = (uint8_t *)(z->cur + n);
    z->n = n;
    return true;
}

/* Lo que cuesta preparar un ejecutor, en instrucciones: copia la memoria de la máquina. */
static inline long tt_ej_coste(const tt_maquina *m) { return 16 + ((long)m->n_pila + m->n_cvt + m->n_alm + 4L * m->n_crep) / 16; }

/* Prepara un ejecutor con su copia de la memoria de la máquina; se suelta con tt_ej_liberar. */
static bool tt_ej_nuevo(tt_ej *e, const tt_maquina *m) {
    memset(e, 0, sizeof(*e));
    e->m = m;
    e->pila = (int32_t *)malloc(((size_t)m->n_pila + (size_t)m->n_cvt + (size_t)m->n_alm) * sizeof(int32_t));
    if (!e->pila || !tt_zona_nueva(&e->z[0], m->n_crep)) return false;
    e->cvt = e->pila + m->n_pila;
    e->alm = e->cvt + m->n_cvt;
    memcpy(e->cvt, m->mem, ((size_t)m->n_cvt + (size_t)m->n_alm) * sizeof(int32_t));
    memcpy(e->z[0].org, m->crep, 2u * (size_t)m->n_crep * sizeof(tt_vec));
    e->g = m->gs;
    e->escala_uni = m->escala;
    return true;
}
static void tt_ej_liberar(tt_ej *e) {
    free(e->pila);
    free(e->z[0].uni);
}

static inline int tt_hasta(long v, int tope) { return v > tope ? tope : (int)v; }
/* Los tamaños de la máquina de una fuente, que salen de sus tablas; en m->bytes, lo que ocupa. */
static void tt_medidas(const kfp_fuente *f, tt_maquina *m) {
    m->n_cvt = (int)(f->cvt.n / 2 > 65535 ? 65535 : f->cvt.n / 2);
    m->n_crep = tt_hasta((long)r16(&f->maxp, 16) + 4, TT_MAX_TABLA);
    m->n_alm = tt_hasta((long)r16(&f->maxp, 18) + 1, TT_MAX_TABLA);
    m->n_fun = tt_hasta((long)r16(&f->maxp, 20) + 64, TT_MAX_TABLA); /* hay fuentes que definen más de las que dicen */
    m->n_pila = (int)r16(&f->maxp, 24) + 32;
    m->bytes = sizeof(*m) + ((size_t)m->n_cvt + (size_t)m->n_alm) * sizeof(int32_t) + ((size_t)m->n_fun + 256u) * sizeof(tt_def) +
               2u * (size_t)m->n_crep * sizeof(tt_vec);
}

/* Descuenta de *quedan lo que ejecuta. */
static tt_maquina *tt_maquina_nueva(const kfp_fuente *f, long *quedan) {
    tt_maquina *m = (tt_maquina *)calloc(1, sizeof(tt_maquina));
    if (!m) return NULL;
    tt_medidas(f, m);
    m->escala = llround(TT_CUERPO * 64.0 * 65536.0 * f->fmat[0]);
    *quedan -= (long)(m->bytes / 64u);
    m->mem = (int32_t *)calloc((size_t)m->n_cvt + (size_t)m->n_alm, sizeof(int32_t));
    m->fun = (tt_def *)calloc((size_t)m->n_fun, sizeof(tt_def));
    m->ins = (tt_def *)calloc(256, sizeof(tt_def));
    m->crep = (tt_vec *)calloc((size_t)m->n_crep, 2u * sizeof(tt_vec));
    tt_ej e = {0};
    if (!m->mem || !m->fun || !m->ins || !m->crep) goto mal;
    for (int i = 0; i < m->n_cvt; i++) m->mem[i] = tt_escalar(rs16(&f->cvt, 2u * (size_t)i), m->escala);
    m->gs = TT_INICIO;
    if (!tt_ej_nuevo(&e, m)) goto mal;
    e.haz = m;
    for (int k = 0; k < 2; k++) {
        const kfp_buf *p = k ? &f->prep : &f->fpgm;
        if (p->n > INT32_MAX / 2) goto mal;
        e.quedan = TT_MAX_INSTR_PRUEBA;
        e.sp = 0;
        if (k) tt_estado_nuevo(&e.g);
        tt_ejecutar(&e, p->d, (int)p->n);
        *quedan -= TT_MAX_INSTR_PRUEBA - e.quedan;
        if (e.mal) goto mal;
    }
    m->gs = (e.g.control & 2) ? TT_INICIO : e.g;
    m->gs.control = e.g.control;
    tt_estado_nuevo(&m->gs);
    memcpy(m->mem, e.cvt, ((size_t)m->n_cvt + (size_t)m->n_alm) * sizeof(int32_t));
    memcpy(m->crep, e.z[0].org, 2u * (size_t)m->n_crep * sizeof(tt_vec));
    tt_ej_liberar(&e);
    return m;
mal:
    tt_ej_liberar(&e);
    tt_maquina_liberar(m);
    return NULL;
}

/* Un glifo ya montado: puntos en 26.6 a TT_CUERPO, con los cuatro fantasma al final. */
typedef struct tt_montado {
    tt_zona z; /* de cap puntos; z.n sin los fantasma, que van en pp */
    uint16_t *fin;
    int cap, cap_c;
    tt_vec pp[2]; /* origen y avance */
} tt_montado;
static void tt_montado_liberar(tt_montado *g) {
    free(g->z.uni);
    free(g->fin);
}
static bool tt_montado_crecer(tt_montado *g, int np, int nc) {
    if (np > TT_MAX_PUNTOS || nc > TT_MAX_PUNTOS) return false;
    if (np > g->cap || !g->z.uni) {
        tt_zona z;
        if (!tt_zona_nueva(&z, 2 * np)) return false;
        const int n = g->z.n;
        if (n) {
            memcpy(z.uni, g->z.uni, (size_t)n * sizeof(tt_vec));
            memcpy(z.org, g->z.org, (size_t)n * sizeof(tt_vec));
            memcpy(z.cur, g->z.cur, (size_t)n * sizeof(tt_vec));
            memcpy(z.fl, g->z.fl, (size_t)n);
        }
        free(g->z.uni);
        g->cap = 2 * np;
        z.n = n;
        z.nc = g->z.nc;
        g->z = z;
    }
    if (nc > g->cap_c || !g->fin) {
        uint16_t *p = (uint16_t *)realloc(g->fin, 2u * (size_t)nc * sizeof(uint16_t));
        if (!p) return false;
        g->fin = p;
        g->cap_c = 2 * nc;
    }
    g->z.fin = g->fin;
    return true;
}

/* Ejecuta las instrucciones `ins` sobre los puntos desde p0 y los contornos desde c0 de `g`, con sus fantasma. */
static bool tt_ajustar(const tt_maquina *m, tt_montado *g, int p0, int c0, const uint8_t *ins, int n_ins, bool compuesto,
                       long *quedan) {
    const int n = g->z.n - p0, nc = g->z.nc - c0;
    if (n_ins == 0 || (m->gs.control & 1)) return true;
    *quedan -= tt_ej_coste(m) + (n + nc) / 16;
    if (*quedan <= 0) return false;
    tt_ej e;
    uint16_t *fin = (uint16_t *)malloc(((size_t)nc + 1u) * sizeof(uint16_t));
    bool ok = tt_ej_nuevo(&e, m) && fin && tt_zona_nueva(&e.z[1], n + 4);
    if (ok) {
        tt_zona *z = &e.z[1];
        for (int i = 0; i < nc; i++) fin[i] = (uint16_t)(g->fin[c0 + i] - p0);
        z->fin = fin;
        z->nc = nc;
        memcpy(z->cur, g->z.cur + p0, (size_t)n * sizeof(tt_vec));
        memcpy(z->fl, g->z.fl + p0, (size_t)n);
        z->cur[n] = g->pp[0];
        z->cur[n + 1] = g->pp[1];
        memcpy(z->org, z->cur, ((size_t)n + 4u) * sizeof(tt_vec));
        if (compuesto) {
            memcpy(z->uni, z->cur, ((size_t)n + 4u) * sizeof(tt_vec));
            e.escala_uni = 65536;
        } else {
            memcpy(z->uni, g->z.uni + p0, (size_t)n * sizeof(tt_vec));
            for (int i = 0; i < 2; i++) z->uni[n + i] = (tt_vec){tt_muldiv(g->pp[i].x, 65536, m->escala), 0};
        }
        for (int i = 0; i < 2; i++) z->cur[n + i].x = tt_mas(z->cur[n + i].x, 32) & ~63;
        e.quedan = *quedan;
        tt_ejecutar(&e, ins, n_ins);
        *quedan = e.quedan;
        ok = !e.mal;
        if (ok) {
            memcpy(g->z.cur + p0, z->cur, (size_t)n * sizeof(tt_vec));
            for (int i = 0; i < n; i++) g->z.fl[p0 + i] = z->fl[i] & 1;
            g->pp[0] = z->cur[n];
            g->pp[1] = z->cur[n + 1];
        }
        free(z->uni);
    }
    free(fin);
    tt_ej_liberar(&e);
    return ok;
}

/* Añade a `g` el glifo gid, montado con sus instrucciones y, si es compuesto, las de sus componentes. false si está roto
 * o se acaban los pasos. */
static bool tt_montar(const kfp_fuente *f, const tt_maquina *m, int gid, tt_montado *g, int prof, int *presu, long *quedan) {
    if (prof > KFP_MAX_COMP || --*presu < 0 || --*quedan <= 0) return false;
    const kfp_buf b = glyf_de(f, gid);
    const double av = sfnt_avance(f, gid);
    const size_t o = gid < f->n_hm ? (size_t)gid * 4u + 2u : (size_t)f->n_hm * 4u + (size_t)(gid - f->n_hm) * 2u;
    const int x0 = b.n >= 10 ? rs16(&b, 2) : 0, lsb = f->n_hm > 0 && cabe(&f->hmtx, o, 2) ? rs16(&f->hmtx, o) : x0;
    g->pp[0] = (tt_vec){tt_escalar(x0 - lsb, m->escala), 0};
    g->pp[1] = (tt_vec){tt_escalar(x0 - lsb + (av > 0.0 ? (int)av : 0), m->escala), 0};
    if (b.n < 10) return true;
    const int nc = rs16(&b, 0), p0 = g->z.n, c0 = g->z.nc;
    if (nc >= 0) {
        if (nc == 0) return true;
        if (!cabe(&b, 10, (size_t)nc * 2u + 2u)) return false;
        const int np = (int)r16(&b, 10 + 2u * (size_t)(nc - 1)) + 1;
        *quedan -= np;
        if (*quedan <= 0 || !tt_montado_crecer(g, p0 + np, c0 + nc)) return false;
        uint8_t *fl = NULL;
        int32_t *xy = NULL;
        bool mem = true;
        const bool ok = tt_puntos_simple(&b, nc, np, &fl, &xy, &mem);
        for (int i = 0; ok && i < np; i++) {
            g->z.uni[p0 + i] = (tt_vec){xy[i], xy[np + i]};
            g->z.cur[p0 + i] = (tt_vec){tt_escalar(xy[i], m->escala), tt_escalar(xy[np + i], m->escala)};
            g->z.fl[p0 + i] = fl[i] & 1;
        }
        free(fl);
        free(xy);
        if (!ok) return false;
        int ini = 0;
        for (int c = 0; c < nc; c++) {
            const int fin = (int)r16(&b, 10 + 2u * (size_t)c);
            if (fin < ini || fin >= np) return false;
            g->fin[c0 + c] = (uint16_t)(p0 + fin);
            ini = fin + 1;
        }
        g->z.n += np;
        g->z.nc += nc;
        const size_t i0 = 10 + 2u * (size_t)nc;
        const int ni = (int)r16(&b, i0);
        return cabe(&b, i0 + 2, (size_t)ni) && tt_ajustar(m, g, p0, c0, b.d + i0 + 2, ni, false, quedan);
    }
    size_t p = 10;
    tt_componente c;
    tt_vec pp[2] = {g->pp[0], g->pp[1]};
    do {
        if (!tt_leer_componente(&b, &p, &c)) return false;
        const int p1 = g->z.n;
        if (!tt_montar(f, m, c.gid, g, prof + 1, presu, quedan)) return false;
        if (c.fl & 0x200u) memcpy(pp, g->pp, sizeof(pp));
        const bool gira = c.m00 != 1.0 || c.m11 != 1.0 || c.m01 != 0.0 || c.m10 != 0.0;
        for (int i = p1; gira && i < g->z.n; i++) {
            const tt_vec v = g->z.cur[i];
            g->z.cur[i] = (tt_vec){tt_cabe32(llround(c.m00 * v.x + c.m10 * v.y)), tt_cabe32(llround(c.m01 * v.x + c.m11 * v.y))};
        }
        tt_vec de;
        if (c.fl & 2u) {
            double x, y;
            tt_desplazamiento(&c, &x, &y);
            de = (tt_vec){tt_muldiv(llround(x), m->escala, 65536), tt_muldiv(llround(y), m->escala, 65536)};
            if (c.fl & 4u) de = (tt_vec){tt_mas(de.x, 32) & ~63, tt_mas(de.y, 32) & ~63};
        } else {
            const int64_t a = p0 + (int64_t)c.a1, k = p1 + (int64_t)c.a2;
            if (a >= p1 || k >= g->z.n) return false;
            de = tt_resta(g->z.cur[a], g->z.cur[k]);
        }
        for (int i = p1; i < g->z.n; i++) g->z.cur[i] = (tt_vec){tt_mas(g->z.cur[i].x, de.x), tt_mas(g->z.cur[i].y, de.y)};
        *quedan -= g->z.n - p1;
    } while (c.fl & 0x20u);
    memcpy(g->pp, pp, sizeof(pp));
    if (!(c.fl & 0x100u) || g->z.n == p0) return true;
    const int ni = (int)r16(&b, p);
    return cabe(&b, p + 2, (size_t)ni) && tt_ajustar(m, g, p0, c0, b.d + p + 2, ni, true, quedan);
}

/* ¿Lleva instrucciones el glifo gid? Uno con más componentes de los que se prueban (TT_COMP_PRUEBA), como si no; los que mira,
 * los descuenta de *total. */
static bool tt_con_instrucciones(const kfp_fuente *f, int gid, long *total) {
    const kfp_buf b = glyf_de(f, gid);
    if (b.n < 10) return false;
    const int nc = rs16(&b, 0);
    if (nc >= 0) return nc > 0 && r16(&b, 10 + 2u * (size_t)nc) > 0;
    unsigned fl = 0x20u;
    int k = 0;
    for (size_t p = 10; (fl & 0x20u) && k < TT_COMP_PRUEBA && cabe(&b, p, 4); k++, p += tt_componente_bytes(fl)) fl = r16(&b, p);
    *total -= k;
    return (fl & 0x120u) == 0x100u;
}

/* Cuánto llegan a mover las instrucciones un punto del glifo gid, en píxeles a TT_CUERPO; -1 si no lleva o fallan.
 * Descuenta de *total lo que ejecuta. */
static double tt_cuanto_mueve(const kfp_fuente *f, const tt_maquina *m, int gid, long *total) {
    (*total)--;
    if (!tt_con_instrucciones(f, gid, total)) return -1.0;
    tt_maquina quieta = *m;
    quieta.gs.control |= 1;
    tt_montado g[2] = {0};
    bool ok = true;
    for (int k = 0; k < 2 && ok; k++) {
        int presu = TT_COMP_PRUEBA;
        long quedan = TT_MAX_INSTR_PRUEBA;
        ok = tt_montar(f, k ? &quieta : m, gid, &g[k], 0, &presu, &quedan);
        *total -= TT_MAX_INSTR_PRUEBA - quedan;
    }
    double d = ok ? 0.0 : -1.0;
    for (int i = 0; ok && i < g[0].z.n; i++) {
        const tt_vec a = g[0].z.cur[i], b = g[1].z.cur[i];
        d = fmax(d, fmax(fabs((double)a.x - b.x), fabs((double)a.y - b.y)) / 64.0);
    }
    tt_montado_liberar(&g[0]);
    tt_montado_liberar(&g[1]);
    return d;
}

static int tt_mcd(int a, int b) { return b ? tt_mcd(b, a % b) : a; }

/* ¿Sus instrucciones montan las letras o solo las ajustan? Ajustar a TT_CUERPO mueve los puntos un píxel o poco más (48, lo
 * más en 3.700 fuentes de PDF de internet); montar lleva trazos enteros a otro sitio (más de 250). Se mira en unas pocas de
 * las que las llevan, repartidas por toda la fuente: las latinas de una china suelen ir las primeras y no se montan. Las que
 * montan traen en 'fpgm' toda una biblioteca de trazos, de decenas de miles de bytes; las demás, de 1 a 3 KB: con uno pequeño
 * ni se prueba, y así las fuentes corrientes no pagan nada. */
static bool tt_se_monta(const kfp_fuente *f, const tt_maquina *m, long *quedan) {
    const int n = f->n_glifos;
    int salto = (int)(0.618034 * n) + 1, vistas = 0, movidas = 0;
    while (tt_mcd(n, salto) != 1) salto++; /* así pasa una vez por cada letra */
    for (int i = 0, g = 0; i < n && vistas < TT_MUESTRA && *quedan > 0; i++, g = (int)(((int64_t)g + salto) % n)) {
        const double d = tt_cuanto_mueve(f, m, g, quedan);
        if (d < 0.0) continue;
        vistas++;
        movidas += d > TT_MONTA;
    }
    return movidas > 0 && 4 * movidas >= vistas;
}

static const tt_maquina TT_NINGUNA = {0};

static void tt_maquina_soltar(kfp_fuente *f) {
    if (f->maq && f->maq != &TT_NINGUNA) tt_maquina_liberar((tt_maquina *)f->maq);
}

static bool tt_puede_montar(const kfp_fuente *f) { return f->clase == KFP_GLYF && f->fpgm.n >= TT_FPGM_MINIMO && f->maxp.n >= 32; }

/* La máquina de la fuente si sus letras se montan, o NULL. Se hace la primera vez que se pide; de varios hilos, la que se
 * queda es la del primero. */
static const tt_maquina *tt_maquina_de(const kfp_fuente *f) {
    if (!tt_puede_montar(f)) return NULL;
    kfp_fuente *w = (kfp_fuente *)f;
    const tt_maquina *m = __atomic_load_n(&w->maq, __ATOMIC_ACQUIRE);
    if (!m) {
        long quedan = TT_MAX_INSTR_MIRAR;
        const unsigned reservas = bp_reserva_faltas();
        tt_maquina *n = tt_maquina_nueva(f, &quedan);
        const bool vale = n && tt_se_monta(f, n, &quedan);
        if (bp_reserva_faltas() != reservas) { /* no se recuerda: con memoria puede tenerla */
            tt_maquina_liberar(n);
            return NULL;
        }
        __atomic_store_n(&w->preparar, TT_MAX_INSTR_MIRAR - quedan, __ATOMIC_RELAXED); /* a todos les sale lo mismo */
        const tt_maquina *nueva = vale ? n : &TT_NINGUNA;
        if (__atomic_compare_exchange_n(&w->maq, &m, nueva, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            m = nueva;
            if (vale) n = NULL;
        }
        tt_maquina_liberar(n);
    }
    return m == &TT_NINGUNA ? NULL : m;
}

/* El contorno del glifo gid, montado; false si sus instrucciones fallan, y entonces vale el de 'glyf'. Si es por acabarse los
 * pasos que se le dan a la letra (kfp_presupuesto), ese tampoco sale. */
static bool tt_glifo_montado(const kfp_fuente *f, const tt_maquina *m, int gid, kfp_contorno_t *o, long *pasos) {
    tt_montado g = {0};
    int presu = KFP_MAX_COMP_TOTAL;
    const long tope = f->tope < TT_MAX_INSTR ? f->tope + 1 : TT_MAX_INSTR;
    long quedan = tope;
    const bool ok = tt_montar(f, m, gid, &g, 0, &presu, &quedan);
    int32_t *xy = ok && g.z.n ? (int32_t *)malloc(2u * (size_t)g.z.n * sizeof(int32_t)) : NULL;
    if (xy) {
        const double k = 65536.0 / (double)m->escala;
        const kfp_xf t = {k, 0.0, 0.0, k, -k * g.pp[0].x, 0.0};
        for (int i = 0; i < g.z.n; i++) {
            xy[i] = g.z.cur[i].x;
            xy[g.z.n + i] = g.z.cur[i].y;
        }
        for (int c = 0, ini = 0; c < g.z.nc; ini = g.fin[c++] + 1) tt_contorno(o, &t, g.z.fl, xy, xy + g.z.n, ini, g.fin[c]);
        free(xy);
    }
    *pasos += tope - quedan;
    tt_montado_liberar(&g);
    return ok && (xy || g.z.n == 0);
}
