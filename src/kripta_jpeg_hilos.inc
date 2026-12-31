/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un JPEG de base entre varios hilos (Kripta Studios, 2026-12-25). third_party/stb_image.h lo incluye si quien lo incluye a
 * él define STBI__REPARTIR(fn, ctx, trozos, hilos), JH_TROZO_BYTES, lo que mide como poco un trozo, y JH_HECHO(), que se llama
 * con cada barrido que sale así (lo cuenta la prueba).
 *
 * Los códigos de Huffman van seguidos, sin nada que diga dónde empieza cada bloque. Pero quien empieza a leer en un sitio
 * cualquiera acaba, a los pocos bloques, leyendo los mismos que quien viene desde el principio (Klein y Wiseman, «Parallel
 * Huffman decoding with applications to JPEG files», 2003). Así:
 *   1. Los datos, sin los ceros que siguen a cada 0xff, se parten en trozos. Cada hilo recorre el suyo sin guardar coeficientes,
 *      como si en su primer bit empezara un MCU, y apunta dónde empiezan los bloques: todos al principio y luego cada vez menos,
 *      porque dos lecturas que se han encontrado ya no se separan.
 *   2. Desde donde acaba un trozo se sigue por el siguiente hasta caer en un comienzo apuntado, o hasta que acaba. El sitio en el
 *      MCU ha de ser el mismo, o uno que lea con las mismas tablas de ahí en adelante (en CMYK suelen valer todos). También entre
 *      hilos, dando por bueno el final de cada trozo; el que resulte ser otro se repite. Desde el primer trozo, que sí empieza
 *      donde toca, eso da el comienzo de verdad de cada uno, cuántos bloques hay antes y el DC de cada componente.
 *   3. Cada hilo descodifica los bloques que empiezan en su trozo y los deja en su sitio.
 * Con intervalos de reinicio (T.81, B.2.4.4 y E.1.4) basta el paso 3: cada intervalo empieza en un octeto, con los DC a cero, y su
 * sitio en la imagen se sabe.
 * Solo vale para un barrido entero y sin fallos y con un marcador detrás. Con los datos rotos a propósito, lo que se lee de más
 * está acotado por los bloques de la imagen, no por lo que midan los datos. A la menor duda se hace
 * todo de nuevo con el lector de siempre, que es quien dice qué da un archivo roto. tests/imagen/jpeg_lectores.c compara los dos. */
enum {
   JH_TROZO = JH_TROZO_BYTES,
   JH_TROZOS = 64,
   JH_SEGUIDOS = 256,    /* bloques que se apuntan seguidos en cada trozo; luego, unos 64 cada vez que se dobla la cuenta */
   JH_APUNTES = 2048,
   JH_SUMAS = 6,         /* sumas de DC de un trozo: por sitio en el MCU si caben, o por componente */
   JH_COLA = 512,        /* ceros detrás de los datos: más de lo que lee un bloque */
   JH_BLOQUE = 256,      /* octetos de los que no pasa un bloque: 64 códigos de 16 bits con otros 15 detrás */
   JH_PERDIDOS = 256     /* códigos imposibles que se le consienten a un trozo antes de encontrar el sitio */
};

typedef struct { const stbi_uc *base, *p; stbi__uint64 buf; int bits; } jh_lector;
typedef struct { stbi__uint32 pos; int fase, n; stbi__uint32 suma[JH_SUMAS]; } jh_apunte; /* bloques y sumas de antes de él */
typedef struct {
   stbi__uint32 desde, fin;       /* dónde empieza su primer bloque, y el del trozo siguiente, con sus sitios en el MCU */
   int fase_desde, fase, bien;
   long long n;                   /* bloques */
   stbi__uint32 suma[JH_SUMAS];   /* de las diferencias de DC, módulo 2^32 */
} jh_tramo;
typedef struct {
   jh_tramo t;           /* lo que sale empezando en su primer bit */
   jh_tramo e;           /* y donde acaba el trozo anterior */
   int limpio, apuntes;  /* desde qué bloque no ha habido códigos imposibles */
   jh_apunte a[JH_APUNTES];
} jh_trozo;
typedef struct { stbi__uint32 pos, hasta; long long bloque, n; int dc[4]; } jh_region;
typedef struct {
   stbi__jpeg *z;
   stbi_uc *datos;
   stbi__uint32 bits;
   int m, por_mcu, ancho;            /* bloques por MCU; MCU por fila */
   stbi__uint32 corte[JH_TROZOS + 1];
   int comp[4 * 16], bx[4 * 16], by[4 * 16]; /* de cada bloque del MCU */
   int cubo[4 * 16];                 /* a qué suma va su DC */
   char gira[4 * 16];                /* si leer con el sitio adelantado en tantos bloques usa las mismas tablas */
   jh_trozo *t;
   jh_region r[JH_TROZOS];
   stbi__uint32 *octeto;             /* dónde empieza cada intervalo de reinicio, y dónde acaba el último; o NULL */
   int intervalos;
   long long total;
   int mal;
} jh_barrido;

static void jh_ir(jh_lector *l, stbi__uint32 pos)
{
   l->p = l->base + (pos >> 3);
   l->buf = stbi__rap_8(l->p) << (pos & 7);
   l->p += 7;
   l->bits = 56 - (int) (pos & 7);
}
static stbi__uint32 jh_pos(const jh_lector *l) { return (stbi__uint32) ((l->p - l->base) * 8 - l->bits); }

/* Un bloque: en *dif, la diferencia de su DC; si data no es NULL, los AC en ella. Devuelve dónde acaba en el zigzag, o 0 con
 * un código imposible. Lo mismo que stbi__jpeg_decode_block. */
stbi_inline static int jh_bloque(jh_lector *l, const stbi__huffman *hdc, const stbi__huffman *hac, const stbi__uint32 *rap,
                                 const stbi__uint16 *dequant, short *data, int *dif)
{
   stbi__uint64 buf = l->buf;
   const stbi_uc *p = l->p;
   int bits = l->bits, k = 0;
   /* Llenar deja 56 bits o más, y un símbolo de la tabla rápida gasta 16 como mucho: se llena sin mirar si hace falta, que es un salto
    * que no se puede predecir, y valen para tres seguidos. */
#define JH_LLENAR() (buf |= stbi__rap_8(p) >> bits, p += (63 - bits) >> 3, bits |= 56)
   for (;;) {
      const stbi__huffman *h;
      int c, n, rs, m, val = 0, i;
      JH_LLENAR();
      for (i=0; k > 0 && i < 3; ++i) {
         const stbi__uint32 e = rap[buf >> (64 - STBI__RAP_BITS)];
         const int gasta = e & 31, faltan = (e >> 5) & 15;
         if (e == 0) break;
         if (e & STBI__RAP_FIN) {
            buf <<= gasta;
            bits -= gasta;
            goto fin;
         }
         k += (int) ((e >> 9) & 15);
         if (data) {
            const int zig = stbi__jpeg_dezigzag[k];
            int v = (stbi__int32) e >> 16;
            if (faltan) {
               v = (int) ((buf << (gasta - faltan)) >> (64 - faltan));
               if (v < (1 << (faltan - 1))) v += 1 - (1 << faltan);
            }
            data[zig] = (short) (v * dequant[zig]);
         }
         buf <<= gasta;
         bits -= gasta;
         if (++k >= 64) goto fin;
      }
      if (i == 3) continue;
      /* el DC, o un código que no está en la tabla: hasta 31 bits */
      JH_LLENAR();
      h = k ? hac : hdc;
      c = h->fast[buf >> (64 - FAST_BITS)];
      if (c < 255) n = h->size[c];
      else {
         const unsigned int temp = (unsigned int) (buf >> 48);
         for (n=FAST_BITS+1 ; ; ++n)
            if (temp < h->maxcode[n])
               break;
         if (n == 17) return 0;
         c = (int) (temp >> (16 - n)) + h->delta[n];
         if (c < 0 || c >= 256) return 0;
      }
      buf <<= n;
      bits -= n;
      rs = h->values[c];
      m = rs & 15;
      if (k == 0 && rs > 15) return 0;
      if (m) {
         val = (int) (buf >> (64 - m));
         if (val < (1 << (m - 1))) val += 1 - (1 << m);
         buf <<= m;
         bits -= m;
      }
      if (k == 0) {
         *dif = val;
         k = 1;
      } else if (m == 0) {
         if (rs != 0xf0) break;
         k += 16;
      } else {
         k += rs >> 4;
         if (data) {
            const int zig = stbi__jpeg_dezigzag[k];
            data[zig] = (short) (val * dequant[zig]);
         }
         ++k;
      }
      if (k >= 64) break;
   }
fin:
#undef JH_LLENAR
   l->buf = buf;
   l->p = p;
   l->bits = bits;
   return k;
}

/* A qué suma va el DC de cada sitio del MCU, y con qué giros se lee igual. */
static void jh_sitios(jh_barrido *b)
{
   const stbi__jpeg *z = b->z;
   int f, g;
   for (f=0; f < b->por_mcu; ++f) b->cubo[f] = b->por_mcu <= JH_SUMAS ? f : b->comp[f];
   for (g=0; g < b->por_mcu; ++g) {
      b->gira[g] = !g || b->por_mcu <= JH_SUMAS;
      for (f=0; f < b->por_mcu; ++f) {
         const int c = b->comp[f], d = b->comp[(f + g) % b->por_mcu];
         if (z->img_comp[c].hd != z->img_comp[d].hd || z->img_comp[c].ha != z->img_comp[d].ha) b->gira[g] = 0;
      }
   }
}

/* El bloque de la fase dada, sin guardarlo. */
stbi_inline static int jh_saltar(const jh_barrido *b, jh_lector *l, int fase, int *dif)
{
   const stbi__jpeg *z = b->z;
   const int c = b->comp[fase], ha = z->img_comp[c].ha;
   return jh_bloque(l, z->huff_dc + z->img_comp[c].hd, z->huff_ac + ha, z->rapida[ha], NULL, NULL, dif);
}

/* Paso 1. */
static void jh_recorrer(void *ctx, int i)
{
   jh_barrido *b = (jh_barrido *) ctx;
   jh_trozo *t = &b->t[i];
   jh_lector l;
   stbi__uint32 pos = b->corte[i], suma[JH_SUMAS] = {0};
   int fase = 0, dif = 0, perdidos = 0, toca = 0, paso = 1, n = 0;
   l.base = b->datos;
   jh_ir(&l, pos);
   t->limpio = t->apuntes = 0;
   while (pos < b->corte[i + 1]) {
      if (n == toca) {
         if (t->apuntes < JH_APUNTES) {
            jh_apunte *a = &t->a[t->apuntes++];
            a->pos = pos;
            a->fase = fase;
            a->n = n;
            memcpy(a->suma, suma, sizeof(suma));
         }
         if (n >= JH_SEGUIDOS && n >= 128 * paso) paso *= 2;
         toca += n < JH_SEGUIDOS ? 1 : paso;
      }
      ++n;
      if (jh_saltar(b, &l, fase, &dif)) {
         suma[b->cubo[fase]] += (stbi__uint32) dif;
         if (++fase == b->por_mcu) fase = 0;
         if (jh_pos(&l) == pos || n > b->total) { /* códigos de cero bits, de una tabla que falta, o más bloques que la imagen */
            __atomic_store_n(&b->mal, 1, __ATOMIC_RELAXED);
            break;
         }
         pos = jh_pos(&l);
      } else {
         if (i == 0 || ++perdidos > JH_PERDIDOS) { /* el primero no se equivoca de sitio: el archivo está roto */
            __atomic_store_n(&b->mal, 1, __ATOMIC_RELAXED);
            break;
         }
         t->limpio = n;
         fase = 0;
         jh_ir(&l, ++pos);
      }
   }
   t->t.desde = b->corte[i];
   t->t.fase_desde = 0;
   t->t.fin = pos;
   t->t.fase = fase;
   t->t.n = n;
   t->t.bien = 1;
   memcpy(t->t.suma, suma, sizeof(suma));
}

/* Paso 2, un trozo: de pos, en el sitio dado del MCU, a su final. */
static void jh_seguir(const jh_barrido *b, int i, stbi__uint32 pos, int fase, jh_tramo *e)
{
   const jh_trozo *t = &b->t[i];
   jh_lector l;
   int k = 0, f, dif = 0;
   memset(e, 0, sizeof(*e));
   e->desde = pos;
   e->fase_desde = fase;
   l.base = b->datos;
   jh_ir(&l, pos);
   while (pos < b->corte[i + 1]) {
      while (k < t->apuntes && t->a[k].pos < pos) ++k;
      if (k < t->apuntes && t->a[k].pos == pos && t->a[k].n >= t->limpio) {
         const jh_apunte *a = &t->a[k];
         const int giro = (fase - a->fase + b->por_mcu) % b->por_mcu;
         if (b->gira[giro]) { /* de aquí en adelante, lo que ya leyó el trozo */
            if (giro) for (f=0; f < b->por_mcu; ++f) e->suma[(f + giro) % b->por_mcu] += t->t.suma[f] - a->suma[f];
            else for (f=0; f < JH_SUMAS; ++f) e->suma[f] += t->t.suma[f] - a->suma[f];
            e->n += t->t.n - a->n;
            pos = t->t.fin;
            fase = (t->t.fase + giro) % b->por_mcu;
            break;
         }
      }
      if (e->n >= b->total || !jh_saltar(b, &l, fase, &dif) || jh_pos(&l) == pos) return;
      e->suma[b->cubo[fase]] += (stbi__uint32) dif;
      e->n++;
      if (++fase == b->por_mcu) fase = 0;
      pos = jh_pos(&l);
   }
   e->fin = pos;
   e->fase = fase;
   e->bien = 1;
}
static void jh_enlazar(void *ctx, int i)
{
   const jh_barrido *b = (const jh_barrido *) ctx;
   jh_seguir(b, i + 1, b->t[i].t.fin, b->t[i].t.fase, &b->t[i + 1].e);
}

/* Lo que mide cada trozo de verdad; 0 si algo no cuadra. Del último solo hace falta saber dónde empieza: acaba con la imagen. */
static int jh_encajar(jh_barrido *b)
{
   jh_region *r = b->r;
   stbi__uint32 dc[4] = {0, 0, 0, 0};
   long long bloque = 0;
   int i, f, c;
   const jh_tramo *a = &b->t[0].t;
   memset(&r[0], 0, sizeof(r[0]));
   for (i=1; ; ++i) {
      stbi__uint32 suma[4] = {0, 0, 0, 0};
      for (f=0; f < (b->por_mcu <= JH_SUMAS ? b->por_mcu : 4); ++f) suma[b->por_mcu <= JH_SUMAS ? b->comp[f] : f] += a->suma[f];
      r[i-1].hasta = a->fin;
      r[i-1].n = a->n;
      bloque += a->n;
      if (bloque >= b->total || bloque % b->por_mcu != a->fase) return 0;
      r[i].pos = a->fin;
      r[i].bloque = bloque;
      for (c=0; c < 4; ++c) {
         dc[c] += suma[c];
         r[i].dc[c] = (int) dc[c];
         if (r[i].dc[c] > 32767 || r[i].dc[c] < -32768) return 0;
      }
      if (i == b->m - 1) break;
      if (b->t[i].e.desde != a->fin || b->t[i].e.fase_desde != a->fase) jh_seguir(b, i, a->fin, a->fase, &b->t[i].e);
      a = &b->t[i].e;
      if (!a->bien) return 0;
   }
   r[i].hasta = 0;
   r[i].n = b->total - bloque;
   return 1;
}

/* Los bloques de r a su sitio; devuelve dónde acaban, o 0 si algo no cuadra. */
static stbi__uint32 jh_poner(const jh_barrido *b, const jh_region *r)
{
   stbi__jpeg *z = b->z;
   int dc[4], mx, my, fase = (int) (r->bloque % b->por_mcu);
   long long q;
   jh_lector l;
   STBI__SIMD_ALIGN(short, data[64]);
   memcpy(dc, r->dc, sizeof(dc));
   mx = (int) (r->bloque / b->por_mcu % b->ancho);
   my = (int) (r->bloque / b->por_mcu / b->ancho);
   l.base = b->datos;
   jh_ir(&l, r->pos);
   for (q=0; q < r->n; ++q) {
      const int c = b->comp[fase], ha = z->img_comp[c].ha, paso = z->img_comp[c].w2;
      const stbi__uint16 *dequant = z->dequant[z->img_comp[c].tq];
      const int fila = z->scan_n == 1 ? my : my * z->img_comp[c].v + b->by[fase];
      const int col = z->scan_n == 1 ? mx : mx * z->img_comp[c].h + b->bx[fase];
      stbi_uc *out = z->img_comp[c].data + (size_t) paso * fila * 8 + col * 8;
      int k, dif = 0;
      memset(data, 0, sizeof(data));
      k = jh_bloque(&l, z->huff_dc + z->img_comp[c].hd, z->huff_ac + ha, z->rapida[ha], dequant, data, &dif);
      dc[c] += dif;
      if (!k || dc[c] > 32767 || dc[c] < -32768 || !stbi__mul2shorts_valid(dc[c], dequant[0]) || jh_pos(&l) > b->bits) return 0;
      data[0] = (short) (dc[c] * dequant[0]);
      if (k == 1 && STBI__PLANO(data[0])) stbi__idct_plano(out, paso, data[0]);
      else z->idct_block_kernel(out, paso, data);
      if (++fase == b->por_mcu) {
         fase = 0;
         if (++mx == b->ancho) { mx = 0; ++my; }
      }
   }
   return jh_pos(&l);
}

/* Paso 3. */
static void jh_descodificar(void *ctx, int i)
{
   jh_barrido *b = (jh_barrido *) ctx;
   const stbi__uint32 fin = jh_poner(b, &b->r[i]);
   if (!fin || (b->r[i].hasta && fin != b->r[i].hasta)) __atomic_store_n(&b->mal, 1, __ATOMIC_RELAXED);
}

/* Los intervalos de reinicio que le tocan al trozo i. Cada uno ha de acabar en su último octeto, que es donde el lector de siempre
 * ve la marca; tras el último de todos da igual lo que quede. */
static void jh_reinicios(void *ctx, int i)
{
   jh_barrido *b = (jh_barrido *) ctx;
   const long long bloques = (long long) b->z->restart_interval * b->por_mcu;
   int k = (int) ((long long) b->intervalos * i / b->m);
   const int hasta = (int) ((long long) b->intervalos * (i + 1) / b->m);
   for (; k < hasta && !__atomic_load_n(&b->mal, __ATOMIC_RELAXED); ++k) {
      const stbi__uint32 acaba = b->octeto[k + 1] * 8;
      jh_region r;
      stbi__uint32 fin;
      memset(&r, 0, sizeof(r));
      r.pos = b->octeto[k] * 8;
      r.bloque = k * bloques;
      r.n = b->total - r.bloque < bloques ? b->total - r.bloque : bloques;
      fin = jh_poner(b, &r);
      if (!fin || fin > acaba || (k + 1 < b->intervalos && acaba - fin > 7)) __atomic_store_n(&b->mal, 1, __ATOMIC_RELAXED);
   }
}

/* El barrido que empieza en z->s, entre z->hilos hilos. 0 si no puede ser: z queda como estaba y en los planos puede haber
 * cualquier cosa. */
static int stbi__barrido_hilos(stbi__jpeg *z)
{
   const stbi_uc *p = z->s->img_buffer, *fin = z->s->img_buffer_end;
   jh_barrido *b;
   stbi_uc *o;
   int i, k, x, y, bien = 0, vistas = 0;
   size_t caben;
   if (KRIPTA_WEB || z->hilos < 2 || z->progressive || !z->rapida || z->s->io.read || fin - p < 2 * JH_TROZO ||
       fin - p > (1 << 28)) return 0;
   for (k=0; k < z->scan_n; ++k) { /* la misma dos veces: a otra no le llegarían datos, y dos hilos escribirían en el mismo sitio */
      if (vistas >> z->order[k] & 1) return 0;
      vistas |= 1 << z->order[k];
   }
   b = (jh_barrido *) stbi__malloc(sizeof(*b));
   if (!b) return 0;
   memset(b, 0, sizeof(*b));
   b->z = z;
   if (z->scan_n == 1) {
      const int c = z->order[0];
      b->comp[0] = c;
      b->por_mcu = 1;
      b->ancho = (z->img_comp[c].x + 7) >> 3;
      b->total = (long long) b->ancho * ((z->img_comp[c].y + 7) >> 3);
   } else {
      for (k=0; k < z->scan_n; ++k)
         for (y=0; y < z->img_comp[z->order[k]].v; ++y)
            for (x=0; x < z->img_comp[z->order[k]].h; ++x) {
               b->comp[b->por_mcu] = z->order[k];
               b->bx[b->por_mcu] = x;
               b->by[b->por_mcu++] = y;
            }
      b->ancho = z->img_mcu_x;
      b->total = (long long) z->img_mcu_x * z->img_mcu_y * b->por_mcu;
   }
   caben = (size_t) (fin - p);
   if ((long long) caben / JH_BLOQUE > b->total) caben = (size_t) b->total * JH_BLOQUE;
   if (z->restart_interval) {
      const long long mcu = b->total / b->por_mcu, n = (mcu + z->restart_interval - 1) / z->restart_interval;
      if (n > (fin - p) / 2) { STBI_FREE(b); return 0; } /* no caben tantas marcas */
      b->octeto = (stbi__uint32 *) stbi__malloc(((size_t) n + 1) * sizeof(*b->octeto));
      if (!b->octeto) { STBI_FREE(b); return 0; }
      b->octeto[0] = 0;
      b->intervalos = (int) n;
   }
   o = b->datos = (stbi_uc *) stbi__malloc(caben + JH_COLA);
   if (!o) { STBI_FREE(b->octeto); STBI_FREE(b); return 0; }
   for (i=1;;) { /* hasta el marcador, sin los ceros de detrás de los 0xff ni las marcas de reinicio */
      const stbi_uc *f = (const stbi_uc *) memchr(p, 0xff, (size_t) (fin - p));
      if (!f || fin - f < 2 || (size_t) (o - b->datos) + (size_t) (f - p) >= caben) { p = NULL; break; }
      memcpy(o, p, (size_t) (f - p));
      o += f - p;
      p = f;
      if (f[1] == 0) *o++ = 0xff;
      else if (STBI__RESTART(f[1]) && i < b->intervalos) b->octeto[i++] = (stbi__uint32) (o - b->datos);
      else break;
      p += 2;
   }
   if (p && b->octeto && STBI__RESTART(p[1])) p = NULL; /* una marca de reinicio de más: el lector de siempre la gasta, o no */
   memset(o, 0, JH_COLA);
   if (p && o - b->datos >= 2 * JH_TROZO && (!b->octeto || i == b->intervalos)) {
      const long long n = o - b->datos;
      b->bits = (stbi__uint32) (n * 8);
      b->m = (int) (n / JH_TROZO);
      if (b->m > 2 * z->hilos) b->m = 2 * z->hilos;
      if (b->m > JH_TROZOS) b->m = JH_TROZOS;
      if (b->octeto) {
         b->octeto[i] = (stbi__uint32) n;
         b->m = (int) (n / JH_TROZO); /* aquí partir más no cuesta nada, y se espera menos al hilo que va en un núcleo lento */
         if (b->m > 4 * z->hilos) b->m = 4 * z->hilos;
         if (b->m > JH_TROZOS) b->m = JH_TROZOS;
         if (b->m > b->intervalos) b->m = b->intervalos;
         STBI__REPARTIR(jh_reinicios, b, b->m, z->hilos);
         bien = !b->mal;
      } else {
         for (i=0; i <= b->m; ++i) b->corte[i] = (stbi__uint32) (n * i / b->m * 8);
         b->t = (jh_trozo *) stbi__malloc(sizeof(*b->t) * (size_t) (b->m - 1));
         if (b->t) {
            jh_sitios(b);
            STBI__REPARTIR(jh_recorrer, b, b->m - 1, z->hilos);
            if (!b->mal && b->m > 2) STBI__REPARTIR(jh_enlazar, b, b->m - 2, z->hilos);
            if (!b->mal && jh_encajar(b)) {
               STBI__REPARTIR(jh_descodificar, b, b->m, z->hilos);
               bien = !b->mal;
            }
            STBI_FREE(b->t);
         }
      }
   }
   if (bien) {
      JH_HECHO();
      stbi__jpeg_reset(z);
      z->rapido = 0;
      z->s->img_buffer = (stbi_uc *) p; /* en el marcador, que buscará stbi__decode_jpeg_image */
   }
   STBI_FREE(b->datos);
   STBI_FREE(b->octeto);
   STBI_FREE(b);
   return bien;
}
