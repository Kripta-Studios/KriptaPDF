/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_PSLIN (Kripta Studios, 2026-12-19; contra_q2_q1/RESULTADO_Q1.md §3.1). Obra derivada de
 * Kret-PDF-Engine v0.1.0 (no0bie). src/bp_ps.c lo incluye solo con KRIPTA_Q1_PSLIN o KRIPTA_Q1_PSMEM.
 *
 * Memoria de SEGMENTOS DE LÍNEA del procedimiento raíz de un programa de tipo 4. El analizador de
 * K0 (ps_parse_proc) convierte cada token en un nodo mirando solo sus bytes; un '{' abre un
 * subprocedimiento que termina en su '}' (los únicos que lo ocultan son los comentarios '%', que
 * llegan hasta '\n' o '\r'); '\n' es blanco y por tanto separa tokens. Así, un tramo [s, e) del
 * nivel 0 que empieza en un token, acaba en un '\n' y tiene las llaves equilibradas sin cerrar
 * nunca el procedimiento raíz se analiza siempre igual: los mismos nodos, en el mismo orden, en la
 * pila de trabajo (scr) del nivel 0, sean cuales sean los bytes de alrededor. Si los bytes de un
 * tramo ya se analizaron con éxito, se vuelven a poner sus nodos (copiados en la arena del AST,
 * que vive lo mismo que el resto del AST; los subprocedimientos se comparten, como en OF1_PS:
 * nadie escribe en el AST después de analizarlo) y se salta a e. El AST resultante es idéntico al
 * de K0 nodo a nodo; si K0 fallara en un tramo, fallaría la primera vez y el programa entero
 * fallaría igual (no se guarda nada). Solo para programas de al menos Q1_PSL_MIN_PROG bytes y
 * tramos de al menos Q1_PSL_MIN_TRAMO bytes. Nada depende del contenido concreto del programa.
 *
 * Coste en programas sin repetición: una pasada lineal más por los bytes del nivel 0 (cada byte
 * se examina como mucho una vez gracias a q1_psl.no_antes) y un hash por tramo. */
#ifndef KRIPTA_Q1_PS_INC
#define KRIPTA_Q1_PS_INC

#ifdef KRIPTA_Q1_PSMEM
/* Q1_PSMEM (Kripta Studios, 2026-12-19; contra_q2_q1/RESULTADO_Q1.md §3.2). Memoria del AST de
 * programas de tipo 4 grandes. En K0 la pila de trabajo (scr) crece por realloc doblando (cada
 * crecimiento estrena páginas y copia lo anterior) y, al cerrar el procedimiento raíz, sus nodos se
 * copian otra vez a un trozo nuevo de la arena: en un programa de 1,6 MB son ~8,7 MB de páginas
 * nuevas (fallos de página) para 2,4 MB de nodos. Aquí scr se reserva una vez como un trozo de la
 * arena con sitio para len + 2 nodos (cota segura: cada nodo apilado consume al menos un byte del
 * programa, así que ps_scr_push nunca necesita crecer; las páginas que no se tocan no cuestan), y
 * al cerrar el raíz ese trozo pasa a la arena tal cual (sus nodos son los del raíz, desde la
 * posición 0): sin copia. Los nodos, su orden y sus valores son los de K0; solo cambia dónde
 * viven. Solo con Q1_PSM_MIN_PROG <= len <= Q1_PSM_MAX_PROG y una scr vacía; si la reserva falla,
 * ruta de K0. */
#define Q1_PSM_MIN_PROG 65536u
#define Q1_PSM_MAX_PROG (8u * 1024u * 1024u)
typedef struct q1_psm_estado {
    int activo;
    ps_ast_chunk *trozo;   /* el de scr mientras no pase a la arena */
} q1_psm_estado;
static _Thread_local q1_psm_estado q1_psm;

/* En el '}' del procedimiento raíz (depth 0, base 0). true si ha entregado el trozo. */
static bool q1_psm_entregar(ps_ast_node *out_proc, ps_ast_arena *arena, ps_ast_scratch *scr) {
    ps_ast_chunk *t = q1_psm.trozo;
    if (!t || scr->items != t->data) return false;
    int count = scr->len;
    t->used = count;
    t->cap = count;          /* la arena no reparte nada más de este trozo */
    t->next = arena->head;
    arena->head = t;
    if (count > 0) {
        out_proc->u.proc.items = t->data;
        out_proc->u.proc.len = count;
    }
    q1_psm.trozo = NULL;
    scr->items = NULL;
    scr->len = 0;
    scr->cap = 0;
    return true;
}
#endif

#ifdef KRIPTA_Q1_PSLIN
#define Q1_PSL_MIN_PROG 4096u
#define Q1_PSL_MIN_TRAMO 32u
#define Q1_PSL_HUECOS 1024u

typedef struct q1_psl_entrada {
    uint64_t h;
    const uint8_t *p;     /* bytes del tramo (en el programa: viven lo que dura el análisis) */
    size_t n;
    ps_ast_node *items;   /* nodos del tramo, en la arena del AST */
    int count;
} q1_psl_entrada;

typedef struct q1_psl_estado {
    q1_psl_entrada *tabla;  /* NULL: memoria apagada */
    size_t no_antes;        /* no se buscan tramos que empiecen antes de esta posición */
    size_t rec_fin;         /* != 0: grabando el tramo que acaba en rec_fin */
    int rec_marca;          /* scr->len al empezar el tramo grabado */
    q1_psl_entrada *rec_e;
    uint64_t rec_h;
    const uint8_t *rec_p;
} q1_psl_estado;
static _Thread_local q1_psl_estado q1_psl;

static uint64_t q1_psl_hash(const uint8_t *p, size_t n) {
    uint64_t h = 0x243f6a8885a308d3ULL ^ ((uint64_t)n * 0xbf58476d1ce4e5b9ULL);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x94d049bb133111ebULL;
        h ^= h >> 29;
    }
    uint64_t v = 0;
    memcpy(&v, p + i, n - i);
    h = (h ^ v) * 0x94d049bb133111ebULL;
    return h ^ (h >> 31);
}

/* Fin del tramo que empieza en s: posición del primer '\n' (fuera de comentario; un comentario
 * acaba en '\n' o '\r' y no lo consume) con las llaves equilibradas y sin bajar nunca de 0.
 * Devuelve 0 si no lo hay; *parada = donde se dejó de mirar (para no volver a mirar). */
static size_t q1_psl_fin(const uint8_t *src, size_t len, size_t s, size_t *parada) {
    int prof = 0;
    size_t p = s;
    while (p < len) {
        uint8_t c = src[p];
        if (c == '\n') {
            if (prof == 0) { *parada = p; return p; }
            p++;
        } else if (c == '{') {
            prof++; p++;
        } else if (c == '}') {
            if (prof == 0) { *parada = p; return 0; } /* cierra el procedimiento raíz */
            prof--; p++;
        } else if (c == '%') {
            p++;
            while (p < len && src[p] != '\n' && src[p] != '\r') p++;
        } else {
            p++;
        }
    }
    *parada = len;
    return 0;
}

/* En el bucle de ps_parse_proc del nivel 0, con *pos en el primer byte que no es blanco ni
 * comentario. Devuelve 1 si ha puesto un tramo memorizado (seguir con el bucle), 0 si no ha
 * hecho nada y -1 si falla la memoria (el llamador devuelve false, como K0 sin memoria). */
static int q1_psl_paso(const uint8_t *src, size_t len, size_t *pos, ps_ast_arena *arena,
                       ps_ast_scratch *scr) {
    q1_psl_estado *st = &q1_psl;
    size_t s = *pos;
    if (st->rec_fin != 0 && s >= st->rec_fin) {
        int count = scr->len - st->rec_marca;
        ps_ast_node *items = NULL;
        if (count > 0) {
            items = ps_ast_arena_alloc(arena, count);
            if (!items) return -1;
            memcpy(items, scr->items + st->rec_marca, (size_t)count * sizeof(ps_ast_node));
        }
        q1_psl_entrada *e = st->rec_e;
        e->h = st->rec_h;
        e->p = st->rec_p;
        e->n = st->rec_fin - (size_t)(st->rec_p - src);
        e->items = items;
        e->count = count;
        st->rec_fin = 0;
    }
    if (st->rec_fin != 0 || s < st->no_antes || s >= len || src[s] == '}') return 0;
    size_t parada = s;
    size_t e = q1_psl_fin(src, len, s, &parada);
    st->no_antes = parada + 1;
    if (e == 0 || e - s < Q1_PSL_MIN_TRAMO) return 0;
    uint64_t h = q1_psl_hash(src + s, e - s);
    q1_psl_entrada *en = &st->tabla[h & (Q1_PSL_HUECOS - 1u)];
    if (en->p && en->h == h && en->n == e - s && memcmp(en->p, src + s, e - s) == 0) {
        for (int i = 0; i < en->count; i++) {
            if (!ps_scr_push(scr, en->items[i])) return -1;
        }
        *pos = e;
        return 1;
    }
    st->rec_fin = e;
    st->rec_marca = scr->len;
    st->rec_e = en;
    st->rec_h = h;
    st->rec_p = src + s;
    return 0;
}
#endif /* KRIPTA_Q1_PSLIN */

#endif
