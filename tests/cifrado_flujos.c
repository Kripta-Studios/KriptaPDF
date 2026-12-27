/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un PDF cifrado con muchos flujos se descifra al abrirlo entre varios hilos (Kripta Studios; ISO 32000-1, 7.6.2 y 7.6.3): cada
 * flujo queda como si se descifraran de uno en uno en el orden de sus objetos, también si el /Length de uno abarca a otro, que
 * solo pasa en un PDF roto. RC4 y AES de 128 bits, con la contraseña vacía. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { FLUJOS = 160, PRIMERO = 5, CLAVE = 16 };

static const uint8_t relleno[33] = "\x28\xBF\x4E\x5E\x4E\x75\x8A\x41\x64\x00\x4E\x56\xFF\xFA\x01\x08"
                                   "\x2E\x2E\x00\xB6\xD0\x68\x3E\x80\x2F\x0C\xA9\xFE\x64\x53\x69\x7A";
static uint8_t clave[CLAVE], de_usuario[32];

static void hacer_clave(void) { /* algoritmos 2 y 5, con /O a ceros, /P -4 e /ID «0123456789abcdef» */
    static const uint8_t o[32], p[4] = {0xFC, 0xFF, 0xFF, 0xFF};
    bp_cf_md5_ctx m;
    bp_cf_md5_ini(&m);
    bp_cf_md5_mas(&m, relleno, 32);
    bp_cf_md5_mas(&m, o, 32);
    bp_cf_md5_mas(&m, p, 4);
    bp_cf_md5_mas(&m, "0123456789abcdef", 16);
    bp_cf_md5_fin(&m, clave);
    for (int i = 0; i < 50; i++) bp_cf_md5(clave, CLAVE, clave);
    bp_cf_md5_ini(&m);
    bp_cf_md5_mas(&m, relleno, 32);
    bp_cf_md5_mas(&m, "0123456789abcdef", 16);
    bp_cf_md5_fin(&m, de_usuario);
    for (int i = 0; i < 20; i++) {
        uint8_t k[CLAVE];
        for (int j = 0; j < CLAVE; j++) k[j] = (uint8_t)(clave[j] ^ i);
        bp_cf_rc4(k, CLAVE, de_usuario, 16);
    }
}

static void clave_de(int num, bool aes, uint8_t k[16]) { /* algoritmo 1 */
    const uint8_t s[9] = {(uint8_t)num, (uint8_t)(num >> 8), 0, 0, 0, 's', 'A', 'l', 'T'};
    bp_cf_md5_ctx m;
    bp_cf_md5_ini(&m);
    bp_cf_md5_mas(&m, clave, CLAVE);
    bp_cf_md5_mas(&m, s, aes ? 9 : 5);
    bp_cf_md5_fin(&m, k);
}

/* solapa: 0, ninguno abarca a otro; 1, un flujo abarca al del objeto siguiente; 2, al del anterior. */
static void probar(bool aes, int solapa) {
    static size_t sitio[PRIMERO + FLUJOS], largo[PRIMERO + FLUJOS], claro[PRIMERO + FLUJOS];
    uint32_t azar = 2512;
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 5 0 R >>");
    texto e = {0};
    for (int i = 0; i < 32; i++) poner(&e, "%02x", de_usuario[i]);
    pdf_objeto(&p, "<< /Filter /Standard %s /P -4 /O <%064d> /U <%s> >>",
               aes ? "/V 4 /R 4 /Length 128 /CF << /StdCF << /CFM /AESV2 /Length 16 >> >> /StmF /StdCF /StrF /StdCF"
                   : "/V 2 /R 3 /Length 128", 0, e.b);
    free(e.b);
    p.pos = (size_t *)realloc(p.pos, (PRIMERO + FLUJOS) * sizeof(size_t));
    if (!p.pos) exit(2);
    size_t dentro = 0; /* donde está escrito el /Length del que abarca */
    for (int i = 0; i < FLUJOS; i++) {
        /* En los solapados, el fichero lleva primero el que abarca: el 40 al 41, o el 41 al 40. */
        const int orden = solapa == 2 && (i == 40 || i == 41) ? 81 - i : i, num = PRIMERO + orden;
        azar = azar * 1664525u + 1013904223u;
        size_t n = i % 7 == 3 ? 30000 + (azar >> 16) % 30000u : (azar >> 16) % 900u;
        if (aes) n = n / 16 * 16 + (i % 5 == 2 ? 7 : 0); /* algunos, sin un número entero de bloques */
        uint8_t *d = (uint8_t *)malloc(n + 1), k[16];
        if (!d) exit(2);
        for (size_t j = 0; j < n; j++) {
            azar = azar * 1664525u + 1013904223u;
            d[j] = (uint8_t)(azar >> 24);
        }
        if (aes && n >= 48 && i % 3 == 0) { /* bien cifrado, con cinco bytes de relleno */
            bp_cf_aes a;
            const size_t m = (n - 16) / 16 * 16;
            memset(d + 16 + m - 5, 5, 5);
            clave_de(num, true, k);
            if (!bp_cf_aes_clave(&a, k, 16)) exit(2);
            uint8_t iv[16];
            memcpy(iv, d, 16);
            bp_cf_aes_cbc_cifra(&a, iv, d + 16, m);
        }
        p.pos[num - 1] = p.t.n;
        poner(&p.t, "%d 0 obj\n<< /Length ", num);
        if (solapa && i == 40) dentro = p.t.n;
        poner(&p.t, "%08zu >>\nstream\n", n);
        sitio[num - 1] = p.t.n;
        largo[num - 1] = n;
        anadir(&p.t, d, n);
        if (solapa && i == 41) { /* el de antes llega hasta el final de este */
            const int fuera = solapa == 1 ? PRIMERO + 40 : PRIMERO + 41;
            char num8[9];
            largo[fuera - 1] = p.t.n - sitio[fuera - 1];
            snprintf(num8, sizeof(num8), "%08zu", largo[fuera - 1]);
            memcpy(p.t.b + dentro, num8, 8);
        }
        poner(&p.t, "\nendstream\nendobj\n");
        free(d);
    }
    p.n = PRIMERO + FLUJOS - 1;
    const size_t xref = p.t.n;
    poner(&p.t, "xref\n0 %d\n0000000000 65535 f \n", p.n + 1);
    for (int i = 0; i < p.n; i++) poner(&p.t, "%010zu 00000 n \n", p.pos[i]);
    poner(&p.t, "trailer\n<< /Size %d /Root 1 0 R /Encrypt 4 0 R /ID [<30313233343536373839616263646566> <30>] >>\nstartxref\n%zu\n%%%%EOF\n",
          p.n + 1, xref);

    uint8_t *bien = (uint8_t *)malloc(p.t.n);
    if (!bien) exit(2);
    memcpy(bien, p.t.b, p.t.n);
    for (int i = PRIMERO - 1; i < p.n; i++) {
        uint8_t k[16], *d = bien + sitio[i];
        const size_t n = largo[i];
        clave_de(i + 1, aes, k);
        claro[i] = n;
        if (!aes) {
            bp_cf_rc4(k, 16, d, n);
            continue;
        }
        claro[i] = 0;
        if (n >= 32) {
            bp_cf_aes a;
            uint8_t iv[16];
            const size_t m = (n - 16) / 16 * 16;
            if (!bp_cf_aes_clave(&a, k, 16)) exit(2);
            memcpy(iv, d, 16);
            bp_cf_aes_cbc_descifra(&a, iv, d + 16, m);
            memmove(d, d + 16, m);
            size_t r = d[m - 1], j = 1;
            while (r && r <= 16 && j < r && d[m - 1 - j] == r) j++;
            claro[i] = r && r <= 16 && j == r ? m - r : m;
        }
        memset(d + claro[i], 0, n - claro[i]);
    }
    for (int vez = 0; vez < 8; vez++) {
        bp_doc *doc = pdf_abrir(&p);
        const bool igual = doc->data_len == p.t.n && memcmp(doc->data, bien, p.t.n) == 0;
        COMPROBAR(igual, "%s, solapa %d: no se descifra como de uno en uno", aes ? "AES" : "RC4", solapa);
        int mal = 0;
        bp_arena t;
        bp_arena_init(&t, 4096);
        for (int i = PRIMERO - 1; i < p.n && !solapa; i++) {
            const bp_val *v = bp_load_obj(doc, &t, i + 1);
            mal += !v || v->type != BP_VAL_STREAM || v->u.stream.data_off != sitio[i] || v->u.stream.data_len != claro[i];
        }
        bp_arena_free(&t);
        COMPROBAR(mal == 0, "%s: %d flujos con otra longitud", aes ? "AES" : "RC4", mal);
        bp_close(doc);
    }
    free(bien);
    pdf_liberar(&p);
}

int main(void) {
    hacer_clave();
    for (int i = 0; i < 6; i++) probar(i & 1, i / 2);
    return resultado("cifrado_flujos");
}
