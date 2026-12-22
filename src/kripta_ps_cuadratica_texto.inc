/* SPDX-License-Identifier: AGPL-3.0-only */
/* KP3_TEXTO (Kripta Studios, 2026-12-22): compilación F1 de una función tipo 4 larga hecha de pocos trozos de texto
 * distintos que se repiten miles de veces. Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie). Solo se incluye desde
 * src/bp_ps.c detrás de kripta_ps_tramos_compila.inc.
 * El programa se corta en trozos que acaban en un if o ifelse de primer nivel. Un trozo con los mismos bytes que otro
 * anterior da los mismos items: el analizador no guarda más estado que la pila de items, y las reescrituras de
 * ps_peep_if no pasan de un trozo al siguiente, porque el anterior acaba en un operador. Así cada texto distinto se analiza
 * y se clasifica una vez. El código plano de los tramos no se escribe (prog->f1_sin_plano): solo sirve para KP3_DIRECTO,
 * que no lo usa, y si el programa no encaja ahí, quien llama lo compila entero. Entre todos los trozos distintos se leen
 * como mucho KP3_TEXTO_NUEVO bytes: un programa que no se repite se descarta con eso, sin recorrerlo. */

#define KP3_TEXTO_MIN (64u * 1024u)     /* con menos texto no compensa */
#define KP3_TEXTO_NUEVO (16u * 1024u)   /* texto de trozos distintos como mucho, entre todos */
#define KP3_FORMAS 64                   /* trozos distintos como mucho */

typedef struct kp3_forma {
    const uint8_t *p;
    size_t n;
    int primero;                        /* primer trozo con este texto */
} kp3_forma;

/* Desde pos, en el primer nivel: posición tras el siguiente if o ifelse; 0 si antes acaba el programa o el texto. */
static size_t kp3_fin_trozo(const uint8_t *src, size_t len, size_t pos) {
    while (pos < len) {
        ps_skip_ws_comments(src, len, &pos);
        if (pos >= len || src[pos] == '}') return 0;
        if (src[pos] == '{') {
            pos = of1_ps_fin(src, len, pos + 1);
            if (pos == 0) return 0;
            continue;
        }
        size_t ini = pos++;
        if (ps_is_delim(src[ini])) continue;
        while (pos < len && ps_char_cls[src[pos]] == 0) pos++;
        if (pos >= len) return 0;       /* la palabra puede seguir */
        if ((pos - ini == 2 && memcmp(src + ini, "if", 2) == 0) || (pos - ini == 6 && memcmp(src + ini, "ifelse", 6) == 0))
            return pos;
    }
    return 0;
}

/* Analiza el texto [p, p + n) como un procedimiento y añade sus items a todo. */
static bool kp3_analizar(const uint8_t *p, size_t n, ps_ast_arena *arena, ps_ast_scratch *todo) {
    uint8_t *b = (uint8_t *)malloc(n + 2);
    if (!b) return false;
    memcpy(b, p, n);
    b[n] = '\n';
    b[n + 1] = '}';
    size_t pos = 0;
    ps_ast_node r;
    ps_ast_scratch scr = {0};
    bool ok = ps_parse_proc(b, n + 2, &pos, &r, arena, &scr, 0) && pos == n + 2;
    for (int i = 0; ok && i < r.len; i++) ok = ps_scr_push(todo, r.u.items[i]);
    free(scr.items);
    free(b);
    return ok;
}

/* Un trozo nuevo que empieza en pos: sus items y su f1_piece. Si las reescrituras se comen el if final, sigue hasta el
 * siguiente. Devuelve la posición tras el trozo, o 0. */
static size_t kp3_trozo_nuevo(const uint8_t *src, size_t len, size_t pos, ps_ast_arena *arena, ps_ast_scratch *todo,
                              f1_piece *pc) {
    int base = todo->len;
    size_t fin = pos;
    for (int intento = 0; intento < 8; intento++) {
        fin = kp3_fin_trozo(src, len, fin);
        todo->len = base;
        if (fin == 0 || !kp3_analizar(src + pos, fin - pos, arena, todo)) return 0;
        if (todo->len == base) continue;
        const ps_ast_node *u = todo->items + todo->len - 1;
        if (u->kind != PS_AST_OP || (u->u.op != PS_OP_IF && u->u.op != PS_OP_IFELSE)) continue;
        f1_piece dos[2];
        if (f1_trocear(todo->items, base, todo->len, dos, 2) != 1 || dos[0].p < 0) return 0;
        *pc = dos[0];
        return fin;
    }
    return 0;
}

/* NULL si el programa no es de esta clase o F1 no lo toma. */
static bp_ps_prog *kp3_compilar_texto(const uint8_t *src, size_t len) {
    if (len < KP3_TEXTO_MIN || len > INT_MAX / 4) return NULL;
    size_t pos = 0;
    ps_skip_ws_comments(src, len, &pos);
    if (pos >= len || src[pos] != '{') return NULL;
    pos++;
    kp3_forma F[KP3_FORMAS];
    int nf = 0, np = 0, cap = 0;
    size_t nuevo = 0;                   /* texto de los trozos distintos */
    f1_piece *pcs = NULL;
    ps_ast_arena arena = {0};
    ps_ast_scratch todo = {0};
    bool ok = true, cerrado = false;
    while (ok) {
        ps_skip_ws_comments(src, len, &pos);
        if (pos >= len) break;
        if (src[pos] == '}') { cerrado = true; break; }
        if (np + 2 > cap) {
            int nc = cap ? cap * 2 : 4096;
            f1_piece *n = (f1_piece *)realloc(pcs, (size_t)nc * sizeof(f1_piece));
            if (!n) break;
            pcs = n;
            cap = nc;
        }
        int f = 0;
        while (f < nf && !(len - pos > F[f].n && memcmp(F[f].p, src + pos, F[f].n) == 0 && ps_char_cls[src[pos + F[f].n]] != 0)) f++;
        if (f < nf) {
            pcs[np] = pcs[F[f].primero];
            pcs[np++].igual = F[f].primero;
            pos += F[f].n;
            continue;
        }
        size_t tope = len - pos > KP3_TEXTO_NUEVO - nuevo ? pos + (KP3_TEXTO_NUEVO - nuevo) : len;
        size_t fin = nf < KP3_FORMAS ? kp3_trozo_nuevo(src, tope, pos, &arena, &todo, &pcs[np]) : 0;
        if (fin != 0) {
            F[nf++] = (kp3_forma){src + pos, fin - pos, np++};
            nuevo += fin - pos;
            pos = fin;
            continue;
        }
        /* Sin más if: el final del programa, hasta su llave. */
        size_t cierre = of1_ps_fin(src, tope, pos);
        ok = nf < KP3_FORMAS && cierre != 0 && kp3_fin_trozo(src, tope, pos) == 0;
        int s = todo.len;
        ok = ok && kp3_analizar(src + pos, cierre - 1 - pos, &arena, &todo);
        if (ok && todo.len > s) pcs[np++] = (f1_piece){s, s, -1, todo.len, -1, 0, 0, -1};
        if (ok) pos = cierre - 1;
    }
    bp_ps_prog *prog = ok && cerrado && np > nf ? f1_compile_trozos(todo.items, todo.len, pcs, np, false) : NULL;
    free(pcs);
    free(todo.items);
    ps_ast_arena_free(&arena);
    return prog;
}
