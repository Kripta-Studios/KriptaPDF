/* SPDX-License-Identifier: AGPL-3.0-only */
#include "kripta_profile.h" /* KX: perfil por host (Kripta Studios, 2026-12-18) */
/* Filtros de los flujos (Flate, LZW, ASCII85, ASCIIHex, RunLength, CCITTFax, JBIG2 y predictores) y pintado de los
 * XObject de imagen. Lo que se lee es hostil: toda salida lleva un tope y un flujo roto da lo que se haya podido decodificar
 * o nada. Una imagen gigante sin máscara se decodifica y se suma por filas sin guardarla entera
 * (bp_render_giant_streaming y bp_render_giant_par_flate); las demás se decodifican enteras y se muestrean por
 * franjas en hilos.
 * Contribución de optimización de Kripta Studios, 2026-12-18: OF1_LD, K25, K40 y G60 (kripta_profile.h). */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "bp_internal.h"
#include "flujos/bp_par_flate.h"
#include "imagen/bp_fax.h"
#include <fcntl.h>
#include <unistd.h>

#include "flujos/kripta_inflado.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "sistema/kripta_hilos_trozos.h"
#define STBI__REPARTIR bp_p_repartir /* y lo que pide kripta_jpeg_hilos.inc */
#define JH_TROZO_BYTES 8192
#define JH_HECHO() ((void)0)
#include "../../third_party/stb_image.h"
#if defined(KRIPTA_OF1_LD) && defined(KRIPTA_K7)
#include <libdeflate.h> /* OF1_LD: FlateDecode de una pasada */
#endif

/* Flate Decompression */

/* Con corta, al llegar a tope se queda con lo que lleva, y no es un fallo. */
static int bp_flate_run(const uint8_t *src, size_t src_len, int window_bits,
                        uint8_t **dst_out, size_t *dst_len_out, size_t tope, bool corta) {
    bp_zstream zs;
    memset(&zs, 0, sizeof(zs));

    int init_rc = (window_bits == 0) ? bp_inflateInit(&zs) : bp_inflateInit2(&zs, window_bits);
    if (init_rc != Z_OK) {
        bp_faltas++; /* solo puede ser memoria */
        bp_reserva_falto();
        return -1;
    }

    size_t cap = 4096;
    if (src_len > 1024) {
        size_t est = src_len <= (SIZE_MAX / 4) ? src_len * 4 : SIZE_MAX;
        cap = est < (16ULL * 1024ULL * 1024ULL) ? est : (16ULL * 1024ULL * 1024ULL);
        if (cap < 4096) cap = 4096;
    }
    if (cap > tope) cap = tope > 0 ? tope : 1;

    uint8_t *dst = (uint8_t *)bp_o_falta(malloc(cap));
    if (!dst) {
        bp_inflateEnd(&zs);
        return -1;
    }

    size_t in_pos = 0;
    size_t out_pos = 0;
    int status = 0;

    for (;;) {
        if (zs.avail_in == 0 && in_pos < src_len) {
            size_t rem = src_len - in_pos;
            uint32_t chunk = rem > 0x40000000u ? 0x40000000u : (uint32_t)rem;
            zs.next_in = (Bytef *)(uintptr_t)(src + in_pos);
            zs.avail_in = chunk;
            in_pos += chunk;
        }

        if (out_pos == cap) {
            if (cap >= tope || cap > SIZE_MAX / 2) { /* más de lo que cabe: el flujo no se usa */
                status = corta && cap >= tope ? 0 : -3;
                break;
            }
            size_t new_cap = cap * 2 < tope ? cap * 2 : tope;
            uint8_t *ndst = (uint8_t *)bp_o_falta(realloc(dst, new_cap));
            if (!ndst) {
                status = -1;
                break;
            }
            dst = ndst;
            cap = new_cap;
        }

        size_t out_rem = cap - out_pos;
        uint32_t out_chunk = out_rem > 0x40000000u ? 0x40000000u : (uint32_t)out_rem;
        zs.next_out = (Bytef *)(dst + out_pos);
        zs.avail_out = out_chunk;

        int ret = bp_inflate(&zs, Z_NO_FLUSH);
        out_pos += (size_t)(out_chunk - zs.avail_out);

        if (ret == Z_STREAM_END) {
            status = 0;
            break;
        }
        if (ret == Z_OK) {
            if (zs.avail_out == 0) continue;
            if (in_pos < src_len) continue;
            /* All input consumed without Z_STREAM_END */
            status = (out_pos > 0) ? 0 : -1;
            break;
        }
        if (ret == Z_BUF_ERROR) {
            if (zs.avail_out == 0) continue;
            if (in_pos < src_len) continue;
            /* Truncated stream recovery if we produced bytes */
            status = (out_pos > 0) ? 0 : -1;
            break;
        }
        if (ret == Z_DATA_ERROR) {
            /* Return -2 to signal caller to retry raw deflate when window_bits==0 */
            status = (window_bits == 0 && out_pos == 0) ? -2 : (out_pos > 0 ? 0 : -1);
            break;
        }
        if (ret == Z_MEM_ERROR) { bp_faltas++; bp_reserva_falto(); } /* la ventana de zlib */
        status = -1;
        break;
    }

    bp_inflateEnd(&zs);
    if (status != 0) {
        free(dst);
        return status;
    }
    *dst_out = dst;
    *dst_len_out = out_pos;
    return 0;
}

#if defined(KRIPTA_OF1_LD) && defined(KRIPTA_K7)
/* Devuelve 0 con *dst_out y *dst_len_out si libdeflate descomprime el flujo zlib ENTERO; 2 si pasa de tope bytes; 1
 * si no aplica o falla (el llamador sigue con zlib desde el primer byte). Solo cabecera zlib válida, método 8,
 * ventana de hasta 32 KiB (la de Adobe suele ser de 4) y sin diccionario; el Adler-32 se comprueba y nunca hay salida parcial. En un flujo
 * válido zlib da los mismos bytes; los dos ignoran lo que siga al final del flujo. */
static int of1_ld_flate(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope, uint64_t pista) {
    if (src_len < 6) return 1;
    unsigned cmf = src[0], flg = src[1];
    if ((cmf & 0x0Fu) != 8u || (cmf >> 4) > 7u || ((cmf << 8) | flg) % 31u != 0u || (flg & 0x20u)) return 1;
    size_t cap = src_len <= (SIZE_MAX / 8) ? src_len * 8 : SIZE_MAX;
    if (cap < 65536) cap = 65536;
    /* Si no cabe hay que empezar de nuevo. Deflate no da más de 1032 bytes por byte, diga lo que diga la pista; y si promete más de
     * 64 MiB no se le hace caso: con 2 MB de flujo se reservarían 2 GB para nada. */
    if (pista > cap && pista <= (64ULL << 20) && pista / 1032u <= src_len) cap = (size_t)pista;
    if (cap > (64ULL << 20)) cap = (size_t)(64ULL << 20);
    if (cap > tope) cap = tope;
    struct libdeflate_decompressor *d = bp_libdeflate_lista() ? libdeflate_alloc_decompressor() : NULL;
    if (!d) return 1;
    for (int intento = 0; intento < 8; intento++) {
        uint8_t *dst = (uint8_t *)malloc(cap);
        if (!dst) break;
        size_t usado_in = 0, usado_out = 0;
        enum libdeflate_result r = libdeflate_zlib_decompress_ex(d, src, src_len, dst, cap, &usado_in, &usado_out);
        if (r == LIBDEFLATE_SUCCESS) {
            libdeflate_free_decompressor(d);
            if (usado_out == 0) { /* salida vacía: la da zlib, con su búfer de 4096 B */
                free(dst);
                return 1;
            }
            *dst_out = dst;
            *dst_len_out = usado_out;
            return 0;
        }
        free(dst);
        if (r == LIBDEFLATE_INSUFFICIENT_SPACE && cap >= tope) { /* pasa de tope: zlib llegaría igual a él */
            libdeflate_free_decompressor(d);
            return 2;
        }
        if (r != LIBDEFLATE_INSUFFICIENT_SPACE || cap > SIZE_MAX / 4) break;
        cap = cap * 4 < tope ? cap * 4 : tope;
    }
    libdeflate_free_decompressor(d);
    return 1;
}
#else
static int of1_ld_flate(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope, uint64_t pista) {
    return (void)src, (void)src_len, (void)dst_out, (void)dst_len_out, (void)tope, (void)pista, 1; /* sin libdeflate, todo lo infla zlib */
}
#endif

/* Inflado entero de src: 0, -3 si la salida pasa de tope bytes (ya se inflaron tope) o -1 si el flujo no vale. En pista, los
 * bytes que se espera que dé, o 0: solo cambia cuánto se tarda. Con corta, si pasa de tope da los tope primeros. */
static int bp_inflar(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope, uint64_t pista,
                     bool corta) {
    if (!dst_out || !dst_len_out) return -1;
    *dst_out = NULL;
    *dst_len_out = 0;

    if (!src || src_len == 0) {
        uint8_t *empty = (uint8_t *)bp_o_falta(malloc(1));
        if (!empty) return -1;
        empty[0] = 0;
        *dst_out = empty;
        *dst_len_out = 0;
        return 0;
    }

#if defined(KRIPTA_OF1_LD) && defined(KRIPTA_K7)
    int ld = of1_ld_flate(src, src_len, dst_out, dst_len_out, tope, pista);
    if (ld == 0) return 0;
    if (ld == 2 && !corta) return -3;
#else
    (void)pista;
#endif
    int rc = bp_flate_run(src, src_len, 0, dst_out, dst_len_out, tope, corta);
    if (rc == -2) {
        rc = bp_flate_run(src, src_len, -15, dst_out, dst_len_out, tope, corta);
    }
    return rc == 0 || rc == -3 ? rc : -1;
}

int bp_flate_decompress(const uint8_t *src, size_t src_len, uint8_t **dst_out, size_t *dst_len_out, size_t tope) {
    return bp_inflar(src, src_len, dst_out, dst_len_out, tope, 0, false);
}

/* Streaming Flate Reader */

#define BP_FLATE_IN_CHUNK (256u * 1024u)

struct bp_flate_stream {
    bp_doc *doc;
    size_t off;
    size_t len;
    size_t in_pos;
    size_t total_out;
    size_t tope; /* no da más */
    uint8_t *in_buf;
    bool use_pread;
    bool raw_tried;
    bool eof;
    bp_zstream zs;
    bool zs_init;
};

int64_t bp_doc_read_bytes(bp_doc *doc, uint8_t *dst, size_t want, size_t off) {
    if (!doc || !dst) return -1;
    if (off > doc->data_len) return -1;
    size_t avail = doc->data_len - off;
    if (want > avail) want = avail;
    if (want == 0) return 0;
    if (doc->owns_mmap && doc->fd >= 0) {
        int64_t r = bp_pread_fd(doc->fd, dst, want, off);
        return r < 0 ? -1 : r;
    }
    memcpy(dst, doc->data + off, want);
    return (int64_t)want;
}

bool bp_flate_doc(bp_doc *doc, size_t off, size_t len, uint8_t **dst_out, size_t *dst_len_out, size_t tope) {
    if (!doc || off > doc->data_len || len > doc->data_len - off || len == 0 || len > ((size_t)16 << 20)) return false;
    uint8_t *leido = NULL;
    const uint8_t *src = doc->data + off;
    if (doc->owns_mmap && doc->fd >= 0) { /* como bp_flate_stream: si el fichero se acorta, falla la lectura y no el proceso */
        leido = (uint8_t *)malloc(len);
        if (!leido || bp_doc_read_bytes(doc, leido, len, off) != (int64_t)len) {
            free(leido);
            return false;
        }
        src = leido;
    }
    const bool ok = of1_ld_flate(src, len, dst_out, dst_len_out, tope, 0) == 0;
    free(leido);
    if (!ok) return false;
    uint8_t *justo = (uint8_t *)realloc(*dst_out, *dst_len_out); /* se queda guardado: sin lo que sobra */
    if (justo) *dst_out = justo;
    return true;
}

bp_flate_stream *bp_flate_stream_open(bp_doc *doc, size_t off, size_t len) {
    if (!doc || off > doc->data_len || len > doc->data_len - off) return NULL;
    bp_flate_stream *fs = (bp_flate_stream *)calloc(1, sizeof(bp_flate_stream));
    if (!fs) return NULL;
    fs->doc = doc;
    fs->off = off;
    fs->len = len;
    fs->tope = SIZE_MAX;
    fs->use_pread = (doc->owns_mmap && doc->fd >= 0);
    if (fs->use_pread && len > 0) {
        size_t cap = len < BP_FLATE_IN_CHUNK ? len : BP_FLATE_IN_CHUNK;
        fs->in_buf = (uint8_t *)malloc(cap);
        if (!fs->in_buf) {
            free(fs);
            return NULL;
        }
    }
    if (len == 0) {
        fs->eof = true;
        return fs;
    }
    if (bp_inflateInit(&fs->zs) != Z_OK) {
        free(fs->in_buf);
        free(fs);
        return NULL;
    }
    fs->zs_init = true;
    return fs;
}

void bp_flate_stream_tope(bp_flate_stream *fs, size_t tope) { fs->tope = fs->total_out + tope; }

int64_t bp_flate_stream_read(bp_flate_stream *fs, uint8_t *dst, size_t dst_cap, bool *eof_out) {
    if (eof_out) *eof_out = true;
    if (!fs || !dst || dst_cap == 0) return 0;
    if (fs->eof) {
        if (eof_out) *eof_out = true;
        return 0;
    }

    size_t produced = 0;
    const size_t queda = fs->tope - fs->total_out;
    const bool acaba = queda <= dst_cap;
    if (acaba) dst_cap = queda;
    while (produced < dst_cap) {
        if (fs->zs.avail_in == 0 && fs->in_pos < fs->len) {
            size_t rem = fs->len - fs->in_pos;
            if (fs->use_pread) {
                size_t chunk = rem > BP_FLATE_IN_CHUNK ? BP_FLATE_IN_CHUNK : rem;
                int64_t r = bp_pread_fd(fs->doc->fd, fs->in_buf, chunk, fs->off + fs->in_pos);
                if (r <= 0) {
                    fs->eof = true;
                    break;
                }
                fs->zs.next_in = (Bytef *)fs->in_buf;
                fs->zs.avail_in = (uInt)r;
                fs->in_pos += (size_t)r;
            } else {
                uInt chunk = rem > 0x40000000u ? 0x40000000u : (uInt)rem;
                fs->zs.next_in = (Bytef *)(uintptr_t)(fs->doc->data + fs->off + fs->in_pos);
                fs->zs.avail_in = chunk;
                fs->in_pos += chunk;
            }
        }

        size_t out_rem = dst_cap - produced;
        uInt out_chunk = out_rem > 0x40000000u ? 0x40000000u : (uInt)out_rem;
        fs->zs.next_out = (Bytef *)(dst + produced);
        fs->zs.avail_out = out_chunk;

        int ret = bp_inflate(&fs->zs, Z_NO_FLUSH);
        size_t got = (size_t)(out_chunk - fs->zs.avail_out);
        produced += got;
        fs->total_out += got;

        if (ret == Z_STREAM_END) {
            fs->eof = true;
            break;
        }
        if (ret == Z_OK) {
            if (fs->zs.avail_out == 0) continue;
            if (fs->in_pos < fs->len) continue;
            fs->eof = true;
            break;
        }
        if (ret == Z_BUF_ERROR) {
            if (fs->zs.avail_out == 0) continue;
            if (fs->in_pos < fs->len) continue;
            fs->eof = true;
            break;
        }
        if (ret == Z_DATA_ERROR && !fs->raw_tried && fs->total_out == 0) {
            bp_inflateEnd(&fs->zs);
            memset(&fs->zs, 0, sizeof(fs->zs));
            if (bp_inflateInit2(&fs->zs, -15) != Z_OK) {
                fs->zs_init = false;
                fs->eof = true;
                return -1;
            }
            fs->raw_tried = true;
            fs->in_pos = 0;
            fs->zs.avail_in = 0;
            continue;
        }
        fs->eof = true;
        if (produced == 0) return -1;
        break;
    }

    if (acaba && produced == dst_cap) fs->eof = true;
    if (eof_out) *eof_out = fs->eof;
    return (int64_t)produced;
}

void bp_flate_stream_close(bp_flate_stream *fs) {
    if (!fs) return;
    if (fs->zs_init) bp_inflateEnd(&fs->zs);
    free(fs->in_buf);
    free(fs);
}

/* Other Stream Filters */

static int bp_hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint8_t *bp_decode_ascii_hex(const uint8_t *src, size_t src_len, size_t *out_len) {
    uint8_t *dst = (uint8_t *)bp_o_falta(malloc(src_len / 2 + 1));
    if (!dst) return NULL;

    size_t n = 0;
    int hi = -1;
    for (size_t i = 0; i < src_len; i++) {
        uint8_t c = src[i];
        if (c == '>') break;
        int v = bp_hex_val(c);
        if (v < 0) continue;
        if (hi < 0) {
            hi = v;
        } else {
            dst[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    if (hi >= 0) {
        dst[n++] = (uint8_t)(hi << 4);
    }
    *out_len = n;
    return dst;
}

static uint8_t *bp_decode_ascii85(const uint8_t *src, size_t src_len, size_t *out_len) {
    size_t cap = (src_len / 5 + 1) * 4 + 4;
    uint8_t *dst = (uint8_t *)bp_o_falta(malloc(cap));
    if (!dst) return NULL;

    size_t n = 0;
    uint32_t tuple[5];
    int count = 0;

    for (size_t i = 0; i < src_len; i++) {
        uint8_t c = src[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\0') {
            continue;
        }
        if (c == '~') break; /* fin de datos (~>) */
        if (c == 'z') {
            if (count != 0) continue;
            if (n + 4 > cap) {
                size_t ncap = cap * 2 + 4;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { bp_faltas++; free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            dst[n++] = 0; dst[n++] = 0; dst[n++] = 0; dst[n++] = 0;
            continue;
        }
        if (c < '!' || c > 'u') continue;
        tuple[count++] = (uint32_t)(c - '!');
        if (count == 5) {
            uint64_t val = 0;
            for (int k = 0; k < 5; k++) val = val * 85u + tuple[k];
            if (n + 4 > cap) {
                size_t ncap = cap * 2 + 4;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { bp_faltas++; free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            dst[n++] = (uint8_t)(val >> 24);
            dst[n++] = (uint8_t)(val >> 16);
            dst[n++] = (uint8_t)(val >> 8);
            dst[n++] = (uint8_t)(val);
            count = 0;
        }
    }

    if (count > 1) {
        for (int k = count; k < 5; k++) tuple[k] = 84u;
        uint64_t val = 0;
        for (int k = 0; k < 5; k++) val = val * 85u + tuple[k];
        if (n + 4 > cap) {
            size_t ncap = cap + 8;
            uint8_t *nd = (uint8_t *)realloc(dst, ncap);
            if (!nd) { bp_faltas++; free(dst); return NULL; }
            dst = nd; cap = ncap;
        }
        for (int k = 0; k < count - 1; k++) {
            dst[n++] = (uint8_t)(val >> (24 - k * 8));
        }
    }

    *out_len = n;
    return dst;
}

/* Este y el siguiente: NULL si dan más de tope bytes; con corta, los que quepan. */
static uint8_t *bp_decode_run_length(const uint8_t *src, size_t src_len, size_t *out_len, size_t tope, bool corta) {
    size_t cap = src_len * 2 + 16;
    if (cap < 256) cap = 256;
    uint8_t *dst = (uint8_t *)bp_o_falta(malloc(cap));
    if (!dst) return NULL;

    size_t n = 0;
    size_t i = 0;
    while (i < src_len) {
        uint8_t b = src[i++];
        if (b == 128) break;
        if (b < 128) {
            size_t count = (size_t)b + 1;
            if (i + count > src_len) count = src_len - i;
            if (n + count > tope) {
                if (corta) break;
                free(dst);
                return NULL;
            }
            if (n + count > cap) {
                size_t ncap = (cap * 2 > n + count) ? cap * 2 : n + count + 256;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { bp_faltas++; free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            memcpy(dst + n, src + i, count);
            n += count;
            i += count;
        } else {
            if (i >= src_len) break;
            uint8_t val = src[i++];
            size_t count = (size_t)(257 - b);
            if (n + count > tope) {
                if (corta) break;
                free(dst);
                return NULL;
            }
            if (n + count > cap) {
                size_t ncap = (cap * 2 > n + count) ? cap * 2 : n + count + 256;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { bp_faltas++; free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            memset(dst + n, val, count);
            n += count;
        }
    }
    *out_len = n;
    return dst;
}

static uint8_t *bp_decode_lzw(const uint8_t *src, size_t src_len, int early_change, size_t *out_len, size_t tope, bool corta) {
    size_t cap = src_len * 3 + 256;
    if (cap < 4096) cap = 4096;
    uint8_t *dst = (uint8_t *)bp_o_falta(malloc(cap));
    if (!dst) return NULL;

    int16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t stack[4096];

    for (int i = 0; i < 256; i++) {
        prefix[i] = -1;
        suffix[i] = (uint8_t)i;
    }

    int next_code = 258;
    int code_bits = 9;
    int prev_code = -1;
    uint8_t first_char = 0;

    uint32_t bit_buf = 0;
    int bit_cnt = 0;
    size_t in_pos = 0;
    size_t out_pos = 0;

    for (;;) {
        while (bit_cnt < code_bits && in_pos < src_len) {
            bit_buf = (bit_buf << 8) | src[in_pos++];
            bit_cnt += 8;
        }
        if (bit_cnt < code_bits) break;

        int code = (int)((bit_buf >> (bit_cnt - code_bits)) & ((1u << code_bits) - 1u));
        bit_cnt -= code_bits;

        if (code == 256) {
            next_code = 258;
            code_bits = 9;
            prev_code = -1;
            continue;
        }
        if (code == 257) break;

        if (prev_code < 0) {
            if (code >= 256) break;
            if (out_pos + 1 > tope) {
                if (corta) break;
                free(dst);
                return NULL;
            }
            if (out_pos + 1 > cap) {
                size_t ncap = cap * 2;
                uint8_t *nd = (uint8_t *)realloc(dst, ncap);
                if (!nd) { bp_faltas++; free(dst); return NULL; }
                dst = nd; cap = ncap;
            }
            dst[out_pos++] = (uint8_t)code;
            prev_code = code;
            first_char = (uint8_t)code;
            continue;
        }

        int sp = 0;
        if (code < next_code) {
            int cur = code;
            while (cur >= 0 && sp < 4096) {
                stack[sp++] = suffix[cur];
                cur = prefix[cur];
            }
            first_char = stack[sp - 1];
        } else if (code == next_code) {
            stack[sp++] = first_char;
            int cur = prev_code;
            while (cur >= 0 && sp < 4096) {
                stack[sp++] = suffix[cur];
                cur = prefix[cur];
            }
            first_char = stack[sp - 1];
        } else {
            break;
        }

        if (out_pos + (size_t)sp > tope) {
            if (corta) break;
            free(dst);
            return NULL;
        }
        if (out_pos + (size_t)sp > cap) {
            size_t ncap = cap * 2;
            while (ncap < out_pos + (size_t)sp) ncap *= 2;
            uint8_t *nd = (uint8_t *)realloc(dst, ncap);
            if (!nd) { bp_faltas++; free(dst); return NULL; }
            dst = nd; cap = ncap;
        }
        for (int k = sp - 1; k >= 0; k--) {
            dst[out_pos++] = stack[k];
        }

        if (next_code < 4096) {
            prefix[next_code] = (int16_t)prev_code;
            suffix[next_code] = first_char;
            next_code++;
            int thresh = (1 << code_bits) - (early_change ? 1 : 0);
            if (next_code >= thresh && code_bits < 12) {
                code_bits++;
            }
        }
        prev_code = code;
    }

    *out_len = out_pos;
    return dst;
}

/* Predictors (TIFF 2 & PNG 10..15) */

#include "flujos/kripta_predictor_png.inc"

static void bp_apply_tiff_row(uint8_t *row, size_t row_bytes, size_t columns, int colors, int bpc) {
    if (bpc == 8) {
        size_t stride = (size_t)colors;
        for (size_t i = stride; i < row_bytes; i++) {
            row[i] = (uint8_t)(row[i] + row[i - stride]);
        }
    } else if (bpc == 16) {
        size_t stride = (size_t)colors * 2;
        for (size_t i = stride; i + 1 < row_bytes; i += 2) {
            uint16_t cur = ((uint16_t)row[i] << 8) | row[i + 1];
            uint16_t prv = ((uint16_t)row[i - stride] << 8) | row[i - stride + 1];
            uint16_t sum = (uint16_t)(cur + prv);
            row[i] = (uint8_t)(sum >> 8);
            row[i + 1] = (uint8_t)(sum & 0xFFu);
        }
    } else if (bpc == 1 || bpc == 2 || bpc == 4) {
        uint8_t mask = (uint8_t)((1u << bpc) - 1u);
        int ppb = 8 / bpc;
        uint8_t prev[64];
        if (colors > 64) return;
        memset(prev, 0, (size_t)colors);
        size_t total_samples = columns * (size_t)colors;
        for (size_t s = 0; s < total_samples; s++) {
            size_t byte_idx = s / (size_t)ppb;
            if (byte_idx >= row_bytes) break;
            int shift = (ppb - 1 - (int)(s % (size_t)ppb)) * bpc;
            uint8_t val = (row[byte_idx] >> shift) & mask;
            size_t c = s % (size_t)colors;
            uint8_t sum = (uint8_t)((val + prev[c]) & mask);
            prev[c] = sum;
            row[byte_idx] = (uint8_t)((row[byte_idx] & ~(mask << shift)) | (sum << shift));
        }
    }
}

static uint8_t *bp_apply_predictor(uint8_t *buf, size_t *len_io, const bp_val *parms,
                                   bp_doc *doc, bp_arena *arena) {
    if (!buf || !parms || parms->type != BP_VAL_DICT) return buf;

    int predictor = (int)bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Predictor"), 1);
    if (predictor <= 1) return buf;

    int colors = (int)bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Colors"), 1);
    int bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, parms, "BitsPerComponent"), 8);
    int64_t columns = bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Columns"), 1);

    if (colors < 1 || bpc < 1 || columns < 1) return buf;
    size_t row_bits = (size_t)columns * (size_t)colors * (size_t)bpc;
    size_t row_bytes = (row_bits + 7u) / 8u;
    if (row_bytes == 0) return buf;

    size_t len = *len_io;

    if (predictor == 2) {
        size_t n_rows = len / row_bytes;
        for (size_t r = 0; r < n_rows; r++) {
            bp_apply_tiff_row(buf + r * row_bytes, row_bytes, (size_t)columns, colors, bpc);
        }
        return buf;
    }

    if (predictor >= 10) {
        size_t bpp = ((size_t)colors * (size_t)bpc + 7u) / 8u;
        if (bpp < 1) bpp = 1;
        size_t stride = row_bytes + 1;
        size_t n_rows = len / stride;
        size_t rem = len % stride;

        /* In-place unfiltering: dst offset (r * row_bytes) is always <= src offset (r * (row_bytes + 1) + 1) */
        for (size_t r = 0; r < n_rows; r++) {
            const uint8_t *src_row = buf + r * stride;
            uint8_t ftype = src_row[0];
            uint8_t *dst_row = buf + r * row_bytes;
            const uint8_t *prev = (r > 0) ? (buf + (r - 1) * row_bytes) : NULL;
            bp_png_tramo(ftype, src_row + 1, prev, dst_row, 0, row_bytes, bpp);
        }
        size_t out_len = n_rows * row_bytes;
        if (rem > 1) {
            size_t tail_bytes = rem - 1;
            const uint8_t *src_row = buf + n_rows * stride;
            uint8_t *dst_row = buf + out_len;
            const uint8_t *prev = (n_rows > 0) ? (buf + (n_rows - 1) * row_bytes) : NULL;
            bp_png_tramo(src_row[0], src_row + 1, prev, dst_row, 0, tail_bytes, bpp);
            out_len += tail_bytes;
        }
        *len_io = out_len;
        return buf;
    }

    return buf;
}

/* Stream Decoder */

static bool bp_name_eq(const bp_val *v, const char *a, const char *b) {
    if (!v || v->type != BP_VAL_NAME) return false;
    return strcmp(v->u.str.s, a) == 0 || (b && strcmp(v->u.str.s, b) == 0);
}

/* Lo que bp_fax_decode, que lee con bp_dict_get, mira en p, el /DecodeParms de CCITTFaxDecode: con los valores resueltos y en kvs. */
#define BP_FAX_CLAVES 7
static bp_val bp_fax_parms(bp_doc *doc, bp_arena *arena, const bp_val *p, bp_dict_kv kvs[BP_FAX_CLAVES]) {
    static const char *const clave[BP_FAX_CLAVES] = {"K", "Columns", "Rows", "EndOfLine", "EncodedByteAlign", "EndOfBlock", "BlackIs1"};
    bp_val d = {.type = BP_VAL_DICT, .u.dict = {.kvs = kvs, .cap = BP_FAX_CLAVES}};
    for (int i = 0; i < BP_FAX_CLAVES; i++) {
        bp_val *v = bp_dict_get_resolved(doc, arena, p, clave[i]);
        if (v) kvs[d.u.dict.len++] = (bp_dict_kv){clave[i], v};
    }
    return d;
}

/* Lo que bp_decode_stream da en una página, sumando todos sus flujos (formularios, CharProcs, máscaras, patrones,
 * imágenes...): 16 veces el fichero, entre 2 y 8 GiB (en 32 bits, 2), unos segundos de inflado; y un flujo solo, a lo sumo 2 GiB.
 * Agotado, el flujo no se descodifica (como uno roto); el que pasa de lo que queda gasta lo que se infló. Una
 * bomba Flate de un formulario dibujado mil veces no se infla mil veces, y una de 8 GB no pasa de la memoria de la
 * arena.
 * Las imágenes Flate o sin comprimir llevan otra cuenta, siempre de 8 GiB. Una página normal puede traer muchas grandes, y
 * comprimidas ocupan muy poco: veinte de 8000 x 8000 con su /SMask son 5 GB y caben en 17 MB. La que se repite se cuenta una vez
 * (kripta_imagen_guardada.inc). Aparte, no dejan sin
 * formularios ni fuentes al resto de la página. Ahí solo va lo que cabe en las medidas de la imagen (bp_dec_cabe): lo que
 * el flujo dé de más es de la página, y una de 10 x 10 que se infla a 2 GiB la agota a la primera.
 * De una cadena de filtros se cuenta lo que da cada uno, no solo el último; y si detrás de
 * ASCIIHexDecode o de ASCII85Decode hay otro, lo que dé más de los dos: el mismo contenido no se cuenta dos veces. */
#define BP_DEC_POR_BYTE 16u
#define BP_DEC_MIN ((size_t)2 << 30)
#define BP_DEC_MAX ((size_t)((uint64_t)8 << (sizeof(size_t) > 4u ? 30 : 28))) /* 8 GiB; en 32 bits, 2 */
#define BP_DEC_FLUJO ((size_t)2 << 30)

/* Lo que se saca de un flujo que no es una imagen, o de uno de los filtros de antes del último: 512 MiB, o 32 veces lo que ocupa
 * si es más, sin pasar de BP_DEC_FLUJO. Lo que siga no se saca, y se usa lo leído. De 3.329 PDF, el que más
 * da son 70 MiB, en una prueba hecha para eso; en los 1.000 de internet, 52 MiB. */
#define BP_DEC_OTRO_MIN ((size_t)512 << 20)
#define BP_DEC_OTRO_POR 32u
size_t bp_dec_otro(uint64_t len) {
    const uint64_t n = len < BP_DEC_FLUJO / BP_DEC_OTRO_POR ? len * BP_DEC_OTRO_POR : BP_DEC_FLUJO;
    return n > BP_DEC_OTRO_MIN ? (size_t)n : BP_DEC_OTRO_MIN;
}

_Thread_local bp_cuenta *bp_cuenta_hilo;

void bp_dec_pagina(bp_doc *doc) {
    if (!doc) return;
    __atomic_store_n(&bp_cuenta_de(doc)->dec_pagina, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&bp_cuenta_de(doc)->dec_imagenes, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&bp_cuenta_de(doc)->dec_objstm, 0, __ATOMIC_RELAXED);
}

/* Bytes que pueden llegar a hacer falta de la imagen de este diccionario, con el byte de predictor de cada fila y una fila
 * de más: hay quien la escribe, y no es motivo para perder la imagen si la página está agotada. */
static uint64_t bp_dec_cabe(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    const int64_t w = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0);
    const int64_t h = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0);
    const int64_t bpc = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"), 1);
    if (w <= 0 || h <= 0 || w > INT32_MAX || h > INT32_MAX) return 0;
    const bp_val *cs = bp_dict_get_resolved(doc, arena, dict, "ColorSpace");
    const uint64_t comps = cs && cs->type == BP_VAL_ARRAY ? BP_CS_ESPECIAL_MAX : 4u; /* un nombre da 4 como mucho */
    const uint64_t fila = ((uint64_t)w * comps * (bpc > 8 ? 16u : 8u) + 7u) / 8u + 1u;
    return fila > BP_DEC_IMAGENES / ((uint64_t)h + 1u) ? BP_DEC_IMAGENES : fila * ((uint64_t)h + 1u);
}

/* Los bytes que da una imagen Flate de este diccionario si está bien, con el byte de predictor de cada fila, o alguno más. */
static uint64_t bp_dec_medida(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    const int64_t w = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0);
    const int64_t h = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0);
    const int64_t bpc = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"), 1);
    if (w <= 0 || h <= 0 || w > INT32_MAX || h > INT32_MAX || bpc <= 0 || bpc > 16) return 0;
    const bp_val *cs = bp_dict_get_resolved(doc, arena, dict, "ColorSpace");
    int64_t comps = !cs || bp_val_is_name(cs, "DeviceGray") ? 1 : bp_val_is_name(cs, "DeviceRGB") ? 3 : 4;
    if (cs && cs->type == BP_VAL_ARRAY && cs->u.arr.len > 0) {
        const bp_val *de = bp_resolve(doc, arena, cs->u.arr.items[0]);
        const bp_val *que = cs->u.arr.len > 1 ? bp_resolve(doc, arena, cs->u.arr.items[1]) : NULL;
        if (bp_val_is_name(de, "Indexed") || bp_val_is_name(de, "Separation") || bp_val_is_name(de, "CalGray")) comps = 1;
        else if (bp_val_is_name(de, "CalRGB") || bp_val_is_name(de, "Lab")) comps = 3;
        else if (bp_val_is_name(de, "DeviceN") && que && que->type == BP_VAL_ARRAY) comps = que->u.arr.len;
        else if (que && que->type == BP_VAL_STREAM) comps = bp_val_int(bp_dict_get_resolved(doc, arena, que->u.stream.dict, "N"), 4);
        if (comps < 1 || comps > BP_CS_ESPECIAL_MAX) comps = 4;
    }
    return (((uint64_t)w * (uint64_t)comps * (uint64_t)bpc + 7u) / 8u + 1u) * (uint64_t)h + 64u;
}

/* Con cuántos bytes del último filtro sobra para la imagen de este diccionario: lo que siga no se mira, y no hace falta sacarlo. Dos
 * por cada uno que cabe, que un predictor con filas de un byte lleva otro en cada una, y dos filas del predictor, que pueden no ser
 * las de la imagen. Por debajo de BP_DEC_SOBRA da igual sacarlo todo. SIZE_MAX si no se sabe. */
#define BP_DEC_SOBRA ((uint64_t)16 << 20)
static size_t bp_dec_basta(bp_doc *doc, bp_arena *arena, const bp_val *dict, const bp_val *parms) {
    uint64_t n = 2u * bp_dec_cabe(doc, arena, dict);
    if (n == 0) return SIZE_MAX;
    if (parms) {
        const int64_t cols = bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Columns"), 1);
        const int64_t colores = bp_val_int(bp_dict_get_resolved(doc, arena, parms, "Colors"), 1);
        const int64_t bpc = bp_val_int(bp_dict_get_resolved(doc, arena, parms, "BitsPerComponent"), 8);
        if (cols > INT32_MAX || colores > 255 || bpc > 16) return SIZE_MAX;
        if (cols > 0 && colores > 0 && bpc > 0) n += ((uint64_t)(cols * colores * bpc) + 7u) / 4u + 2u;
    }
    if (n > SIZE_MAX) return SIZE_MAX; /* en 32 bits, con 8200 x 8200 en paleta ya pasa */
    return n > BP_DEC_SOBRA ? (size_t)n : (size_t)BP_DEC_SOBRA;
}

/* Apunta n bytes descodificados: los primeros cabe a la cuenta de las imágenes, y el resto a la de la página. */
static void bp_dec_apuntar(bp_doc *doc, size_t n, uint64_t cabe) {
    const size_t suyo = (uint64_t)n < cabe ? n : (size_t)cabe;
    if (suyo > 0) __atomic_add_fetch(&bp_cuenta_de(doc)->dec_imagenes, (int64_t)suyo, __ATOMIC_RELAXED);
    if (n > suyo) __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, (int64_t)(n - suyo), __ATOMIC_RELAXED);
}

static size_t bp_dec_tope(const bp_doc *doc) {
    size_t t = doc->data_len < BP_DEC_MAX / BP_DEC_POR_BYTE ? doc->data_len * BP_DEC_POR_BYTE : BP_DEC_MAX;
    return t < BP_DEC_MIN ? BP_DEC_MIN : t;
}

bool bp_dec_agotada(bp_doc *doc) { /* JBIG2 y JPX pueden dejar sin gastar unos bytes, por el redondeo */
    const bp_cuenta *const c = bp_cuenta_de(doc);
    if (__atomic_load_n(&c->sin_pila, __ATOMIC_RELAXED)) return true; /* tampoco lo que se ha quedado a medias vale para otra página */
    const int64_t tope = (int64_t)bp_dec_tope(doc) - 4096;
    return __atomic_load_n(&c->dec_pagina, __ATOMIC_RELAXED) >= tope || __atomic_load_n(&c->dec_objstm, __ATOMIC_RELAXED) >= tope;
}

bool bp_dec_a_medias(bp_doc *doc) {
    return bp_dec_dudar(doc) || __atomic_load_n(&bp_cuenta_de(doc)->dudosa, __ATOMIC_RELAXED) || __atomic_load_n(&bp_cuenta_de(doc)->dec_imagenes, __ATOMIC_RELAXED) >= (int64_t)BP_DEC_IMAGENES;
}

bool bp_dec_repetir(bp_doc *doc, size_t n) {
    const int64_t gastado = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    if (gastado < 0 || (uint64_t)gastado + n + 4096u >= bp_dec_tope(doc)) return false;
    bp_dec_apuntar(doc, n, 0);
    return true;
}

int64_t bp_dec_para(const bp_doc *doc, int64_t puede) { return (int64_t)bp_dec_tope(doc) - puede; }

bool bp_dec_queda(bp_doc *doc, int64_t n) {
    const int64_t gastado = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    return gastado >= 0 && gastado + n + 65536 <= (int64_t)bp_dec_tope(doc);
}

static void bp_img_pasar(bp_cuenta *c, struct bp_img_pagadas *de);

void bp_dec_cobrar(bp_doc *doc, const bp_cuenta *aparte) {
    __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, aparte->dec_pagina, __ATOMIC_RELAXED);
    __atomic_add_fetch(&bp_cuenta_de(doc)->dec_imagenes, aparte->dec_imagenes, __ATOMIC_RELAXED);
    __atomic_add_fetch(&bp_cuenta_de(doc)->dec_objstm, aparte->dec_objstm, __ATOMIC_RELAXED);
    if (aparte->imagenes) bp_img_pasar(bp_cuenta_de(doc), aparte->imagenes);
    bp_cuenta_pasar(aparte);
}

/* JBIG2Decode (7.4.7; kripta_jbig2.c): la imagen de /Width x /Height del diccionario. Su trabajo se descuenta también
 * de lo que puede dar la página, tres bytes por unidad (un píxel descodificado cuesta más que un byte inflado), y no pasa
 * de lo que piden sus píxeles y sus datos con holgura: unas medidas dañadas no dejan sin nada al resto de la página. Los
 * /JBIG2Globals son otro flujo, que no puede ser JBIG2 a su vez. */
#define BP_JBIG2_BYTES 3
#define BP_JBIG2_POR_PIXEL 256 /* capas a toda página */
#define BP_JBIG2_POR_DATO 256
#define BP_JBIG2_MIN ((int64_t)1 << 26)
static int64_t bp_jbig2_pide(int64_t w, int64_t h, size_t datos) {
    return BP_JBIG2_MIN + BP_JBIG2_POR_PIXEL * w * h + BP_JBIG2_POR_DATO * (int64_t)datos;
}

/* La máscara JBIG2 de una imagen, que un hilo descodifica mientras otros leen la imagen (bp_jbig2_adelantar). bp_jbig2 la
 * recoge cuando le toca, con el gasto que habría hecho entonces; si con lo que queda no habría podido acabarla, no vale. */
typedef struct bp_jbig2_previa {
    const bp_val *dict; /* el de la máscara; NULL si no hay nada en marcha */
    uint8_t *datos, *glob, *px;
    size_t n, n_glob;
    int w, h;
    int64_t tope, trabajo;
    bp_cuenta gasto; /* el de los /JBIG2Globals */
    pthread_t hilo;
} bp_jbig2_previa;
static _Thread_local bp_jbig2_previa *bp_jbig2_en_marcha;

static void *bp_jbig2_hilo(void *arg) {
    bp_jbig2_previa *a = arg;
    a->px = kripta_jbig2(a->datos, a->n, a->glob, a->n_glob, a->w, a->h, &a->trabajo);
    return NULL;
}

/* Espera al hilo de a y suelta lo que quede. */
static void bp_jbig2_dejar(bp_jbig2_previa *a) {
    if (!a->dict) return;
    pthread_join(a->hilo, NULL);
    a->dict = NULL;
    bp_jbig2_en_marcha = NULL;
    free(a->datos);
    free(a->glob);
    free(a->px);
}

/* La máscara (dict, de n bytes) que se adelantó, o NULL. */
static uint8_t *bp_jbig2_recoger(bp_doc *doc, const bp_val *dict, size_t n) {
    bp_jbig2_previa *a = bp_jbig2_en_marcha;
    if (!a || a->dict != dict || a->n != n) return NULL;
    uint8_t *px = NULL;
    pthread_join(a->hilo, NULL);
    const int64_t queda = (int64_t)bp_dec_tope(doc) - a->gasto.dec_pagina -
                          __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    if (a->trabajo > 0 && a->tope - a->trabajo < queda / BP_JBIG2_BYTES) {
        px = a->px;
        a->px = NULL;
        a->gasto.dec_pagina += (a->tope - a->trabajo) * BP_JBIG2_BYTES;
        if (px) bp_dec_cobrar(doc, &a->gasto);
    }
    a->dict = NULL;
    bp_jbig2_en_marcha = NULL;
    free(a->datos);
    free(a->glob);
    free(a->px);
    return px;
}

/* Los /JBIG2Globals de un documento, ya descodificados: el último flujo que se usó. Un libro escaneado con un diccionario de
 * símbolos común lo descodificaba entero en cada página. El flujo se sigue leyendo cada vez (es poco, y así se apunta y falla
 * igual que siempre); lo que no se repite es descodificar sus segmentos. */
#define BP_JB2_GUARDA ((size_t)64 << 20) /* bytes, y no más de 1/64 de la memoria */
typedef struct bp_jb2_glob {
    int usan; /* el documento y quien lo está usando; con __atomic */
    int num;  /* el flujo */
    size_t off, len, n_glob;
    uint64_t resumen; /* de sus bytes ya leídos: si el flujo sale cortado o distinto, no es este */
    struct kripta_jbig2_glob *g;
} bp_jb2_glob;

static uint64_t bp_jb2_resumen(const uint8_t *p, size_t n) {
    uint64_t r = 0x9E3779B97F4A7C15u ^ (uint64_t)n;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        r = (r ^ v) * 0xFF51AFD7ED558CCDu;
        r ^= r >> 29;
    }
    for (; i < n; i++) r = (r ^ p[i]) * 0x100000001B3u;
    return r;
}

static void bp_jb2_dejar(bp_jb2_glob *x) {
    if (!x || __atomic_sub_fetch(&x->usan, 1, __ATOMIC_ACQ_REL) > 0) return;
    kripta_jbig2_glob_soltar(x->g);
    free(x);
}

void bp_jb2_vaciar(bp_doc *doc) {
    pthread_mutex_lock(&doc->cache_mu);
    bp_jb2_glob *x = doc->jb2;
    doc->jb2 = NULL;
    pthread_mutex_unlock(&doc->cache_mu);
    bp_jb2_dejar(x);
}

static uint8_t *bp_jbig2(bp_doc *doc, bp_arena *arena, const bp_val *dict, const bp_val *parms, const uint8_t *datos,
                         size_t n, size_t *out_len) {
    static _Thread_local bool dentro;
    const int64_t w = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Width") : NULL, 0);
    const int64_t h = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Height") : NULL, 0);
    if (dentro || w <= 0 || h <= 0 || w > BP_IMG_MAX_LADO || h > BP_IMG_MAX_LADO) return NULL;
    *out_len = (((size_t)w + 7u) >> 3) * (size_t)h;
    uint8_t *previa = bp_jbig2_recoger(doc, dict, n);
    if (previa) return previa;
    const bp_val *g = parms ? bp_dict_get_resolved(doc, arena, parms, "JBIG2Globals") : NULL;
    size_t n_glob = 0;
    dentro = true;
    uint8_t *glob = g && g->type == BP_VAL_STREAM ? bp_decode_stream(doc, arena, g, &n_glob) : NULL;
    dentro = false;
    const int64_t queda = (int64_t)bp_dec_tope(doc) - __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    const int64_t pide = bp_jbig2_pide(w, h, n + n_glob);
    const int64_t tope = pide < queda / BP_JBIG2_BYTES ? pide : queda / BP_JBIG2_BYTES;
    int64_t trabajo = tope;
    /* ¿Están ya descodificados estos globales, y con este trabajo saldría lo mismo descodificándolos? */
    const bool guardable = glob && g->u.stream.obj_num > 0 && !g->u.stream.en_memoria;
    const uint64_t resumen = guardable && trabajo > 0 ? bp_jb2_resumen(glob, n_glob) : 0;
    bp_jb2_glob *x = NULL;
    if (guardable && trabajo > 0) {
        pthread_mutex_lock(&doc->cache_mu);
        x = doc->jb2;
        if (x && x->num == g->u.stream.obj_num && x->off == g->u.stream.data_off && x->len == g->u.stream.data_len &&
            x->n_glob == n_glob && x->resumen == resumen && kripta_jbig2_glob_vale(x->g, trabajo))
            __atomic_add_fetch(&x->usan, 1, __ATOMIC_RELAXED);
        else
            x = NULL;
        pthread_mutex_unlock(&doc->cache_mu);
    }
    struct kripta_jbig2_glob *nuevo = NULL;
    const unsigned reservas = bp_reserva_faltas();
    uint8_t *px = trabajo > 0 ? kripta_jbig2_g(datos, n, glob, n_glob, (int)w, (int)h, &trabajo, x ? x->g : NULL,
                                               guardable && !x ? &nuevo : NULL)
                              : NULL;
    free(glob);
    bp_jb2_dejar(x);
    if (nuevo) {
        const size_t parte = doc->mem_budget_bytes / 64u, cabe = doc->mem_budget_bytes == 0 || parte > BP_JB2_GUARDA ? BP_JB2_GUARDA : parte;
        bp_jb2_glob *y = kripta_jbig2_glob_bytes(nuevo) <= cabe && bp_reserva_faltas() == reservas ? (bp_jb2_glob *)malloc(sizeof(*y)) : NULL;
        if (y) {
            *y = (bp_jb2_glob){1, g->u.stream.obj_num, g->u.stream.data_off, g->u.stream.data_len, n_glob, resumen, nuevo};
            pthread_mutex_lock(&doc->cache_mu);
            bp_jb2_glob *viejo = doc->jb2;
            doc->jb2 = y;
            pthread_mutex_unlock(&doc->cache_mu);
            bp_jb2_dejar(viejo);
        } else {
            kripta_jbig2_glob_soltar(nuevo);
        }
    }
    if (tope > 0) __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, (tope - trabajo) * BP_JBIG2_BYTES, __ATOMIC_RELAXED);
    return px;
}

/* Empieza a descodificar la máscara stm en otro hilo, si es JBIG2 sin más filtros y grande. En un escaneo por capas tarda tanto
 * como la imagen que recorta, y va en un hilo solo. */
#define BP_JBIG2_PREVIA (1 << 20)
static void bp_jbig2_adelantar(bp_doc *doc, bp_arena *arena, const bp_val *stm, bp_jbig2_previa *a) {
    const bp_val *dict = stm->u.stream.dict;
    const size_t off = stm->u.stream.data_off, n = stm->u.stream.data_len;
    const bp_val *f = dict ? bp_dict_get_resolved(doc, arena, dict, "Filter") : NULL;
    if (f && f->type == BP_VAL_ARRAY) f = f->u.arr.len == 1 ? bp_resolve(doc, arena, f->u.arr.items[0]) : NULL;
    if (bp_jbig2_en_marcha || !f || !bp_name_eq(f, "JBIG2Decode", NULL) || n == 0) return;
    if (!stm->u.stream.en_memoria && (off > doc->data_len || n > doc->data_len - off)) return;
    const int64_t w = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0);
    const int64_t h = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0);
    if (w <= 0 || h <= 0 || w > BP_IMG_MAX_LADO || h > BP_IMG_MAX_LADO || w * h < BP_JBIG2_PREVIA) return;
    const bp_val *p = bp_dict_get_resolved(doc, arena, dict, "DecodeParms");
    if (!p) p = bp_dict_get_resolved(doc, arena, dict, "DP");
    if (p && p->type == BP_VAL_ARRAY) p = p->u.arr.len > 0 ? bp_resolve(doc, arena, p->u.arr.items[0]) : NULL;
    const bp_val *g = p && p->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, p, "JBIG2Globals") : NULL;
    bp_cuenta *const suya = bp_cuenta_hilo;
    const int64_t pagina = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    const int64_t imagenes = __atomic_load_n(&bp_cuenta_de(doc)->dec_imagenes, __ATOMIC_RELAXED);
    a->gasto.dec_pagina = pagina;
    a->gasto.dec_imagenes = imagenes;
    if (g && g->type == BP_VAL_STREAM) {
        const bp_val *gf = bp_dict_get_resolved(doc, arena, g->u.stream.dict, "Filter");
        if (gf && !bp_name_eq(gf, "FlateDecode", "Fl")) return; /* ni otro JBIG2 ni una cadena */
        bp_cuenta_hilo = &a->gasto; /* lo pagará quien recoja la máscara */
        a->glob = bp_decode_stream(doc, arena, g, &a->n_glob);
        bp_cuenta_hilo = suya;
        if (!a->glob) return;
    }
    const int64_t pide = bp_jbig2_pide(w, h, n + a->n_glob);
    const int64_t queda = ((int64_t)bp_dec_tope(doc) - a->gasto.dec_pagina) / BP_JBIG2_BYTES;
    a->gasto.dec_pagina -= pagina;
    a->gasto.dec_imagenes -= imagenes;
    a->tope = a->trabajo = pide < queda ? pide : queda;
    a->n = n;
    a->w = (int)w;
    a->h = (int)h;
    a->datos = a->tope > 0 ? malloc(n) : NULL;
    if (a->datos) {
        memcpy(a->datos, stm->u.stream.en_memoria ? (const uint8_t *)(uintptr_t)off : doc->data + off, n);
        if (bp_pthread_create_small(&a->hilo, bp_jbig2_hilo, a) == 0) {
            a->dict = dict;
            bp_jbig2_en_marcha = a;
            return;
        }
    }
    free(a->datos);
    free(a->glob);
}

uint8_t *bp_decode_breve(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t tope, size_t *out_len) {
    *out_len = 0;
    const size_t off = stm_val->u.stream.data_off, len = stm_val->u.stream.data_len;
    if (len > tope || (!stm_val->u.stream.en_memoria && (off > doc->data_len || len > doc->data_len - off))) return NULL;
    const uint8_t *datos = stm_val->u.stream.en_memoria ? (const uint8_t *)(uintptr_t)off : doc->data + off;
    const bp_val *dic = stm_val->u.stream.dict, *f = bp_dict_get_resolved(doc, arena, dic, "Filter");
    if (f && f->type == BP_VAL_ARRAY && f->u.arr.len == 1) f = bp_resolve(doc, arena, f->u.arr.items[0]);
    if (bp_dict_get(dic, "DecodeParms") || bp_dict_get(dic, "DP")) return NULL;
    uint8_t *d = NULL;
    if (!f || f->type == BP_VAL_NULL || (f->type == BP_VAL_ARRAY && f->u.arr.len == 0)) {
        d = (uint8_t *)malloc(len + 1);
        if (d && len) memcpy(d, datos, len);
        *out_len = d ? len : 0;
    } else if (f->type == BP_VAL_NAME && bp_name_eq(f, "FlateDecode", "Fl")) {
        if (bp_flate_decompress(datos, len, &d, out_len, tope) != 0) return NULL;
    }
    return d;
}

static uint8_t *bp_adl_flujo(bp_doc *doc, const bp_val *stm, size_t *n);

uint8_t *bp_decode_stream(bp_doc *doc, bp_arena *arena, const bp_val *stm_val, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!doc || !stm_val || stm_val->type != BP_VAL_STREAM) return NULL;
    size_t dados = 0;
    uint8_t *const ya = bp_adl_flujo(doc, stm_val, &dados);
    if (ya) {
        if (out_len) *out_len = dados;
        return ya;
    }

    size_t off = stm_val->u.stream.data_off;
    size_t len = stm_val->u.stream.data_len;
    const uint8_t *mem = NULL;
    if (stm_val->u.stream.en_memoria) mem = (const uint8_t *)(uintptr_t)off;
    else if (off > doc->data_len || len > doc->data_len - off) return NULL;

    const bp_val *dict = stm_val->u.stream.dict;
    bp_val *filter_val = dict ? bp_dict_get_resolved(doc, arena, dict, "Filter") : NULL;
    bp_val *dp_val = dict ? bp_dict_get_resolved(doc, arena, dict, "DecodeParms") : NULL;
    if (!dp_val && dict) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");

    const bp_val *filters[16];
    const bp_val *parms[16];
    int n_filters = 0;

    if (filter_val) {
        if (filter_val->type == BP_VAL_NAME) {
            filters[0] = filter_val;
            parms[0] = (dp_val && dp_val->type == BP_VAL_DICT) ? dp_val : NULL;
            n_filters = 1;
        } else if (filter_val->type == BP_VAL_ARRAY) {
            for (int i = 0; i < filter_val->u.arr.len && n_filters < 16; i++) {
                bp_val *fv = bp_resolve(doc, arena, filter_val->u.arr.items[i]);
                if (!fv || fv->type != BP_VAL_NAME) continue;
                bp_val *pv = NULL;
                if (dp_val) {
                    if (dp_val->type == BP_VAL_ARRAY && i < dp_val->u.arr.len) {
                        pv = bp_resolve(doc, arena, dp_val->u.arr.items[i]);
                    } else if (dp_val->type == BP_VAL_DICT && i == 0) {
                        pv = dp_val;
                    }
                }
                filters[n_filters] = fv;
                parms[n_filters] = (pv && pv->type == BP_VAL_DICT) ? pv : NULL;
                n_filters++;
            }
        }
    }

    const bp_val *sub = dict ? bp_dict_get_resolved(doc, arena, dict, "Subtype") : NULL;
    bool imagen = sub && bp_name_eq(sub, "Image", NULL);
    int ultimo = n_filters - 1; /* el que da los píxeles de una imagen */
    while (ultimo >= 0 && bp_name_eq(filters[ultimo], "Crypt", NULL)) ultimo--;
    const size_t basta = imagen && ultimo >= 0 ? bp_dec_basta(doc, arena, dict, parms[ultimo]) : SIZE_MAX;
    for (int i = 0; i < n_filters; i++)
        imagen = imagen && (bp_name_eq(filters[i], "FlateDecode", "Fl") || bp_name_eq(filters[i], "Crypt", NULL));
    const uint64_t cabe = imagen ? bp_dec_cabe(doc, arena, dict) : 0;
    const int64_t gastado = __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    const size_t tope_pag = bp_dec_tope(doc);
    if (gastado < 0) return NULL;
    uint64_t queda = (size_t)gastado < tope_pag ? tope_pag - (size_t)gastado : 0;
    if (queda == 0 && cabe == 0) return NULL;
    if (cabe > 0) { /* lo que cabe, de la cuenta de las imágenes, aunque la página esté agotada; lo de más, de la página */
        const uint64_t usado = (uint64_t)__atomic_load_n(&bp_cuenta_de(doc)->dec_imagenes, __ATOMIC_RELAXED);
        if (usado >= BP_DEC_IMAGENES) return NULL;
        queda += cabe < BP_DEC_IMAGENES - usado ? cabe : BP_DEC_IMAGENES - usado;
    }
    const size_t tope = queda < BP_DEC_FLUJO ? (size_t)queda : BP_DEC_FLUJO;
    size_t apuntado = 0; /* lo de cur que ya está en su cuenta */

    uint8_t *cur = (uint8_t *)bp_o_falta(malloc(len ? len : 1));
    if (!cur) return NULL;
    if (len > 0 && mem) {
        memcpy(cur, mem, len);
    } else if (len > 0) {
        if (doc->owns_mmap && doc->fd >= 0 && len > 1024u * 1024u) {
            if (bp_pread_fd(doc->fd, cur, len, off) != (int64_t)len) {
                free(cur);
                return NULL;
            }
        } else {
            memcpy(cur, doc->data + off, len);
        }
    }
    size_t cur_len = len;
    bool ascii = false; /* cur salió de un filtro ASCII */
    size_t debe = 0;    /* lo que dio y aún no está en la cuenta */

    for (int i = 0; i < n_filters; i++) {
        const bp_val *f = filters[i];
        const bp_val *p = parms[i];
        uint8_t *next = NULL;
        size_t next_len = 0;
        debe = ascii && apuntado < cur_len ? cur_len - apuntado : 0;
        size_t da = basta; /* con cuánto sobra de este filtro */
        if (i != ultimo || basta == SIZE_MAX) {
            da = bp_dec_otro(cur_len);
            if (basta != SIZE_MAX && basta > da) da = basta;
        }
        const bool corta = da < tope;
        const size_t hasta = corta ? da : tope;

        if (bp_name_eq(f, "FlateDecode", "Fl")) {
            int rf = bp_inflar(cur, cur_len, &next, &next_len, hasta, cabe > 0 ? bp_dec_medida(doc, arena, dict) : 0, corta);
            if (rf != 0) {
                if (rf == -3) bp_dec_apuntar(doc, tope, cabe); /* el trabajo hecho */
                free(cur);
                goto roto;
            }
            free(cur);
            bp_dec_apuntar(doc, next_len, cabe);
            apuntado = SIZE_MAX;
            cur = bp_apply_predictor(next, &next_len, p, doc, arena);
            cur_len = next_len;
        } else if (bp_name_eq(f, "ASCIIHexDecode", "AHx")) {
            next = bp_decode_ascii_hex(cur, cur_len, &next_len);
            free(cur);
            if (!next) goto roto;
            apuntado = next_len > cur_len ? next_len - cur_len : 0;
            ascii = true;
            bp_dec_apuntar(doc, apuntado, 0);
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "ASCII85Decode", "A85")) {
            next = bp_decode_ascii85(cur, cur_len, &next_len);
            free(cur);
            if (!next) goto roto;
            apuntado = next_len > cur_len ? next_len - cur_len : 0;
            ascii = true;
            bp_dec_apuntar(doc, apuntado, 0);
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "RunLengthDecode", "RL")) {
            next = bp_decode_run_length(cur, cur_len, &next_len, hasta, corta);
            free(cur);
            if (!next) {
                __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, (int64_t)tope, __ATOMIC_RELAXED);
                goto roto;
            }
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "LZWDecode", "LZW")) {
            int early = 1;
            if (p) {
                early = (int)bp_val_int(bp_dict_get_resolved(doc, arena, p, "EarlyChange"), 1);
            }
            next = bp_decode_lzw(cur, cur_len, early != 0, &next_len, hasta, corta);
            free(cur);
            if (!next) {
                __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, (int64_t)tope, __ATOMIC_RELAXED);
                goto roto;
            }
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = bp_apply_predictor(next, &next_len, p, doc, arena);
            cur_len = next_len;
        } else if (bp_name_eq(f, "DCTDecode", "DCT") || bp_name_eq(f, "JPXDecode", NULL)) {
            /* Pass through JPEG and JPEG 2000 bytes untouched for bp_render_image_xobject */
            continue;
        } else if (bp_name_eq(f, "CCITTFaxDecode", "CCF")) {
            /* CCITT G3/G4 (bp_fax.c, de kret arena-5f0974a): a 1 bit por muestra, filas alineadas a byte. */
            bp_dict_kv claves[BP_FAX_CLAVES];
            const bp_val resueltos = bp_fax_parms(doc, arena, p, claves), *rp = &resueltos;
            int64_t fw = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Width") : NULL, 0);
            int64_t fh = bp_val_int(dict ? bp_dict_get_resolved(doc, arena, dict, "Height") : NULL, 0);
            if (fw <= 0) fw = bp_val_int(bp_dict_get(rp, "Columns"), 1728);
            if (fh <= 0) fh = bp_val_int(bp_dict_get(rp, "Rows"), 0);
            if (fw <= 0 || fh <= 0 || fw > (int64_t)BP_FAX_MAX_COLUMNS || fh > (int64_t)BP_FAX_MAX_ROWS) {
                free(cur);
                goto roto;
            }
            next = bp_fax_decode(cur, cur_len, (int)fw, (int)fh, rp);
            free(cur);
            if (!next) goto roto;
            next_len = (((size_t)fw + 7u) >> 3) * (size_t)fh;
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "JBIG2Decode", NULL)) {
            next = bp_jbig2(doc, arena, dict, p, cur, cur_len, &next_len);
            free(cur);
            if (!next) goto roto;
            bp_dec_apuntar(doc, next_len, 0);
            apuntado = SIZE_MAX;
            cur = next;
            cur_len = next_len;
        } else if (bp_name_eq(f, "Crypt", NULL)) {
            continue; /* 7.4.10: el descifrado ya está hecho */
        } else {
            /* Un filtro que no está en ISO 32000 (7.4): lo que queda no son los datos, y pintarlo sería ruido. */
            free(cur);
            goto roto;
        }
        if (debe > cur_len) bp_dec_apuntar(doc, debe - cur_len, 0);
    }

    if (apuntado < cur_len) bp_dec_apuntar(doc, cur_len - apuntado, cabe);
    if (out_len) *out_len = cur_len;
    return cur;

roto:
    bp_dec_apuntar(doc, debe, 0);
    return NULL;
}

#include "flujos/kripta_flujo_inicio.inc"

/* ColorSpace & Image Metadata */

typedef enum bp_cs_type {
    BP_CS_GRAY = 0,
    BP_CS_RGB,
    BP_CS_CMYK,
    BP_CS_LAB,
    BP_CS_INDEXED
} bp_cs_type;

typedef struct bp_image_info {
    int64_t img_w;
    int64_t img_h;
    int en_x, en_y; /* el píxel de la página que es el primero de la superficie, si es una ventana y la matriz es la de la página */
    int bpc;
    int comps;
    bp_cs_type cs_type;
    bp_cs_type base_cs;
    bp_val *transformacion;
    bool sin_tinta;
    bp_ps_func *tinta;
    int n_alt;
    kripta_cal cal; /* si él o el alternativo de sus tintas son CalGray o CalRGB, o un ICCBased con perfil; en un Indexed ya va en la paleta */
    const kripta_cal_tabla *cal_tabla; /* NULL: con cal */
    bool is_mask;
    float mask_rgb[3]; /* color con que pinta una ImageMask (el de relleno; negro si no se da) */
    int hival;
    uint8_t palette[256 * 3];
    double dmin[BP_CS_ESPECIAL_MAX]; /* más de cuatro, solo con tintas de DeviceN */
    double dmax[BP_CS_ESPECIAL_MAX];
    bool is_default_decode;

    bool is_dct;
    bool is_jpx;
    bool sin_cs;       /* el diccionario no da /ColorSpace */
    int jpx_bits;      /* los de las muestras de un JPX, que salen a 8 */
    bool suave;        /* /Interpolate true */
    bool is_flate;
    bool is_raw;
    int predictor;
    int pred_colors;
    int pred_bpc;
    int64_t pred_cols;
    /* Tabla por valor de muestra (bp_lut_muestras): 0, ninguna; 1, el píxel sale de su única componente y lut[4 s] es
     * {r, g, b, a}; 3, RGB de 8 bits sin tinta ni Cal y lut[256 c + s] es la componente c. Con 4 (CMYK de 8 bits) y 5 (RGB de 8
     * bits con Cal), lut[256 c + s] es la componente c pasada por su curva y falta mezclarlas. Vale solo con lut_tinta. */
    int lut_tipo;
    const bp_ps_func *lut_tinta;
    const bp_capa *capa; /* si va con recorte (bp_render_image_xobject_capa) */
    const void *jpeg;    /* los planos del JPEG que se lee por filas (stbi_kripta_planos), o NULL; con ellos no hay imagen entera */
    float lut[256 * 4];  /* la última: la copia de un plan no la lleva si lut_tipo es 0 (bp_plan_nuevo) */
} bp_image_info;

static void bp_cmyk_to_rgb(const kripta_cmyk_perfil *t, float c, float m, float y, float k, float *r, float *g, float *b) {
    const float tintas[4] = {c, m, y, k};
    float rgb[3];
    if (t) kripta_cmyk_perfil_rgb(t, tintas, rgb);
    else kripta_cmyk_rgb(tintas, rgb);
    *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
}

static void bp_lab_to_rgb(float L, float a, float b_ch, float *r, float *g, float *b) {
    float fy = (L + 16.0f) / 116.0f;
    float fx = a / 500.0f + fy;
    float fz = fy - b_ch / 200.0f;
    float x = (fx * fx * fx > 0.008856f) ? (fx * fx * fx) : ((fx - 16.0f / 116.0f) / 7.787f);
    float y = (L > 7.9996f) ? (fy * fy * fy) : (L / 903.3f);
    float z = (fz * fz * fz > 0.008856f) ? (fz * fz * fz) : ((fz - 16.0f / 116.0f) / 7.787f);
    /* D65 approximate */
    x *= 0.95047f;
    z *= 1.08883f;
    float rl =  3.2406f * x - 1.5372f * y - 0.4986f * z;
    float gl = -0.9689f * x + 1.8758f * y + 0.0415f * z;
    float bl =  0.0557f * x - 0.2040f * y + 1.0570f * z;
    *r = bp_clampf(rl <= 0.0031308f ? 12.92f * rl : 1.055f * powf(rl > 0 ? rl : 0, 1.0f / 2.4f) - 0.055f, 0.0f, 1.0f);
    *g = bp_clampf(gl <= 0.0031308f ? 12.92f * gl : 1.055f * powf(gl > 0 ? gl : 0, 1.0f / 2.4f) - 0.055f, 0.0f, 1.0f);
    *b = bp_clampf(bl <= 0.0031308f ? 12.92f * bl : 1.055f * powf(bl > 0 ? bl : 0, 1.0f / 2.4f) - 0.055f, 0.0f, 1.0f);
}

static void bp_parse_base_cs(bp_doc *doc, bp_arena *arena, bp_val *cs,
                             bp_cs_type *out_type, int *out_comps, kripta_cal *cal) {
    memset(cal, 0, sizeof(*cal));
    *out_type = BP_CS_RGB;
    *out_comps = 3;
    if (!cs) return;
    cs = bp_resolve(doc, arena, cs);
    if (!cs) return;

    if (cs->type == BP_VAL_NAME) {
        if (bp_name_eq(cs, "DeviceGray", "G")) { *out_type = BP_CS_GRAY; *out_comps = 1; }
        else if (bp_name_eq(cs, "DeviceRGB", "RGB")) { *out_type = BP_CS_RGB; *out_comps = 3; }
        else if (bp_name_eq(cs, "DeviceCMYK", "CMYK")) { *out_type = BP_CS_CMYK; *out_comps = 4; }
        return;
    }

    if (cs->type == BP_VAL_ARRAY && cs->u.arr.len > 0) {
        bp_val *head = bp_resolve(doc, arena, cs->u.arr.items[0]);
        if (bp_name_eq(head, "CalGray", "CalRGB")) kripta_cal_leer(doc, arena, cs, cal);
        if (bp_name_eq(head, "DeviceGray", "G") || bp_name_eq(head, "CalGray", NULL)) {
            *out_type = BP_CS_GRAY; *out_comps = 1;
        } else if (bp_name_eq(head, "DeviceRGB", "RGB") || bp_name_eq(head, "CalRGB", NULL)) {
            *out_type = BP_CS_RGB; *out_comps = 3;
        } else if (bp_name_eq(head, "DeviceCMYK", "CMYK")) {
            *out_type = BP_CS_CMYK; *out_comps = 4;
        } else if (bp_name_eq(head, "Lab", NULL)) {
            *out_type = BP_CS_LAB; *out_comps = 3;
        } else if (bp_name_eq(head, "ICCBased", NULL) && cs->u.arr.len >= 2) {
            bp_val *icc = bp_resolve(doc, arena, cs->u.arr.items[1]);
            const bp_val *icc_dict = (icc && icc->type == BP_VAL_STREAM) ? icc->u.stream.dict : icc;
            int n = (int)bp_val_int(bp_dict_get_resolved(doc, arena, icc_dict, "N"), 3);
            if (n == 1) { *out_type = BP_CS_GRAY; *out_comps = 1; }
            else if (n == 4) { *out_type = BP_CS_CMYK; *out_comps = 4; }
            else { *out_type = BP_CS_RGB; *out_comps = 3; }
            kripta_cal_leer(doc, arena, cs, cal);
        } else if (bp_name_eq(head, "Separation", NULL)) {
            *out_type = BP_CS_GRAY; *out_comps = 1;
        }
    }
}

void bp_lab_rango(bp_doc *doc, bp_arena *arena, const bp_val *cs, double rango[4]) {
    rango[0] = rango[2] = -100.0;
    rango[1] = rango[3] = 100.0;
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 2) return;
    const bp_val *d = bp_resolve(doc, arena, cs->u.arr.items[1]);
    const bp_val *r = d && d->type == BP_VAL_DICT ? bp_dict_get_resolved(doc, arena, d, "Range") : NULL;
    if (!r || r->type != BP_VAL_ARRAY || r->u.arr.len < 4) return;
    for (int k = 0; k < 4; k++) rango[k] = bp_val_num(bp_resolve(doc, arena, r->u.arr.items[k]), rango[k]);
}

bool bp_cs_sin_marca(bp_doc *doc, bp_arena *arena, const bp_val *cs) {
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 4) return false;
    const bp_val *tipo = bp_resolve(doc, arena, cs->u.arr.items[0]);
    const bool varias = bp_val_is_name(tipo, "DeviceN");
    if (!varias && !bp_val_is_name(tipo, "Separation")) return false;
    const bp_val *n = bp_resolve(doc, arena, cs->u.arr.items[1]);
    if (!varias) return bp_val_is_name(n, "None");
    if (!n || n->type != BP_VAL_ARRAY || n->u.arr.len < 1) return false;
    for (int i = 0; i < n->u.arr.len; i++)
        if (!bp_val_is_name(bp_resolve(doc, arena, n->u.arr.items[i]), "None")) return false;
    return true;
}

/* PDF 1.7, 8.6.6.4-5: cada muestra de Separation o DeviceN lleva una
 * concentración por tinta. Primero se aplica Decode, luego la función
 * que convierte esas concentraciones al espacio alternativo. */
static bool bp_tintas_imagen(bp_doc *doc, bp_arena *arena, bp_val *cs, bp_val *tipo, bp_image_info *info) {
    bool varias = bp_name_eq(tipo, "DeviceN", NULL);
    if ((!varias && !bp_name_eq(tipo, "Separation", NULL)) || cs->u.arr.len < 4) return false;
    int n = 1;
    const bp_val *nombres = bp_resolve(doc, arena, cs->u.arr.items[1]);
    if (varias) {
        if (!nombres || nombres->type != BP_VAL_ARRAY || nombres->u.arr.len < 1 ||
            nombres->u.arr.len > BP_CS_ESPECIAL_MAX) return false; /* caben en dmin y dmax */
        n = (int)nombres->u.arr.len;
    }
    bp_val *alt = bp_resolve(doc, arena, cs->u.arr.items[2]);
    bp_val *fn = bp_resolve(doc, arena, cs->u.arr.items[3]);
    if (!alt || !fn) return false;
    bp_parse_base_cs(doc, arena, alt, &info->cs_type, &info->n_alt, &info->cal);
    info->sin_tinta = bp_cs_sin_marca(doc, arena, cs);
    info->comps = n;
    info->transformacion = fn;
    return true;
}

#define BP_PALETA_TINTAS BP_CS_ESPECIAL_MAX

/* La base de un espacio Indexed que es Separation o DeviceN: su transformación compilada (NULL si no lo es o no vale), con
 * las tintas por entrada de la paleta en *n y el espacio alternativo en *alt, *n_alt y *cal. */
static bp_ps_func *bp_tinta_paleta(bp_doc *doc, bp_arena *arena, const bp_val *cs, bp_cs_type *alt, int *n, int *n_alt,
                                   kripta_cal *cal) {
    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 4) return NULL;
    const bp_val *tipo = bp_resolve(doc, arena, cs->u.arr.items[0]);
    int tintas = 1;
    if (bp_name_eq(tipo, "DeviceN", NULL)) {
        const bp_val *nombres = bp_resolve(doc, arena, cs->u.arr.items[1]);
        if (!nombres || nombres->type != BP_VAL_ARRAY || nombres->u.arr.len < 1 ||
            nombres->u.arr.len > BP_PALETA_TINTAS) return NULL;
        tintas = nombres->u.arr.len;
    } else if (!bp_name_eq(tipo, "Separation", NULL)) {
        return NULL;
    }
    bp_ps_func *fn = bp_func_compile(doc, arena, bp_resolve(doc, arena, cs->u.arr.items[3]));
    if (!fn) return NULL;
    bp_parse_base_cs(doc, arena, bp_resolve(doc, arena, cs->u.arr.items[2]), alt, n_alt, cal);
    *n = tintas;
    return fn;
}

/* Una entrada de esa paleta, en RGB de 8 bits. */
static void bp_color_de_tintas(const bp_ps_func *fn, const uint8_t *entrada, int n, bp_cs_type alt, int n_alt,
                               const kripta_cal *cal, uint8_t rgb[3]) {
    double t[BP_PALETA_TINTAS] = {0}, v[4] = {0};
    float c[3];
    for (int i = 0; i < n; i++) t[i] = entrada[i] / 255.0;
    bp_func_eval(fn, t, n, v, n_alt);
    if (alt == BP_CS_CMYK) {
        bp_cmyk_to_rgb(cal->tintas, (float)v[0], (float)v[1], (float)v[2], (float)v[3], &c[0], &c[1], &c[2]);
    } else if (alt == BP_CS_LAB) {
        bp_lab_to_rgb((float)v[0], (float)v[1], (float)v[2], &c[0], &c[1], &c[2]);
    } else {
        for (int i = 0; i < 3; i++) c[i] = (float)v[alt == BP_CS_GRAY ? 0 : i];
        if (cal->hay) kripta_cal_rgb(cal, c);
    }
    for (int i = 0; i < 3; i++) rgb[i] = (uint8_t)(bp_clampf(c[i], 0.0f, 1.0f) * 255.0f + 0.5f);
}

static void bp_parse_indexed_cs(bp_doc *doc, bp_arena *arena, bp_val *cs, bp_image_info *info) {
    info->cs_type = BP_CS_INDEXED;
    info->comps = 1;
    info->base_cs = BP_CS_RGB;
    info->hival = 255;
    memset(info->palette, 0, sizeof(info->palette));

    if (!cs || cs->type != BP_VAL_ARRAY || cs->u.arr.len < 4) return;
    bp_val *base_cs = bp_resolve(doc, arena, cs->u.arr.items[1]);
    int base_comps = 3;
    kripta_cal cal;
    bp_parse_base_cs(doc, arena, base_cs, &info->base_cs, &base_comps, &cal);
    int alt_comps = 0;
    bp_ps_func *tinta = bp_tinta_paleta(doc, arena, base_cs, &info->base_cs, &base_comps, &alt_comps, &cal);

    int hival = (int)bp_val_int(bp_resolve(doc, arena, cs->u.arr.items[2]), 255);
    if (hival < 0) hival = 0;
    if (hival > 255) hival = 255;
    info->hival = hival;

    bp_val *lookup = bp_resolve(doc, arena, cs->u.arr.items[3]);
    const uint8_t *tbl = NULL;
    size_t tbl_len = 0;
    uint8_t *decoded = NULL;

    if (lookup && lookup->type == BP_VAL_STR) {
        tbl = (const uint8_t *)lookup->u.str.s;
        tbl_len = lookup->u.str.len;
    } else if (lookup && lookup->type == BP_VAL_STREAM) {
        decoded = bp_decode_stream(doc, arena, lookup, &tbl_len);
        tbl = decoded;
    }

    double rango[4] = {0};
    if (info->base_cs == BP_CS_LAB) bp_lab_rango(doc, arena, base_cs, rango);
    if (tbl && tbl_len > 0) {
        for (int idx = 0; idx <= hival; idx++) {
            size_t off = (size_t)idx * (size_t)base_comps;
            if (off + (size_t)base_comps > tbl_len) break;
            uint8_t r = 0, g = 0, b = 0;
            if (tinta) {
                bp_color_de_tintas(tinta, tbl + off, base_comps, info->base_cs, alt_comps, &cal,
                                   info->palette + idx * 3);
                continue;
            }
            if (info->base_cs == BP_CS_GRAY) {
                r = g = b = tbl[off];
            } else if (info->base_cs == BP_CS_RGB) {
                r = tbl[off]; g = tbl[off + 1]; b = tbl[off + 2];
            } else if (info->base_cs == BP_CS_CMYK) {
                float fr, fg, fb;
                bp_cmyk_to_rgb(cal.tintas, tbl[off] / 255.0f, tbl[off + 1] / 255.0f,
                               tbl[off + 2] / 255.0f, tbl[off + 3] / 255.0f, &fr, &fg, &fb);
                r = (uint8_t)(fr * 255.0f + 0.5f);
                g = (uint8_t)(fg * 255.0f + 0.5f);
                b = (uint8_t)(fb * 255.0f + 0.5f);
            } else if (info->base_cs == BP_CS_LAB) {
                float fr, fg, fb;
                float L = tbl[off] * (100.0f / 255.0f);
                float a = (float)(rango[0] + tbl[off + 1] / 255.0 * (rango[1] - rango[0]));
                float b_ch = (float)(rango[2] + tbl[off + 2] / 255.0 * (rango[3] - rango[2]));
                bp_lab_to_rgb(L, a, b_ch, &fr, &fg, &fb);
                r = (uint8_t)(fr * 255.0f + 0.5f);
                g = (uint8_t)(fg * 255.0f + 0.5f);
                b = (uint8_t)(fb * 255.0f + 0.5f);
            }
            if (cal.hay) {
                float c[3] = {r / 255.0f, g / 255.0f, b / 255.0f};
                kripta_cal_rgb(&cal, c);
                r = (uint8_t)(c[0] * 255.0f + 0.5f);
                g = (uint8_t)(c[1] * 255.0f + 0.5f);
                b = (uint8_t)(c[2] * 255.0f + 0.5f);
            }
            info->palette[idx * 3 + 0] = r;
            info->palette[idx * 3 + 1] = g;
            info->palette[idx * 3 + 2] = b;
        }
    }
    /* Un índice que pasa de /hival es el último (8.6.6.3), también para quien lee la paleta sin mirar el tope. */
    for (int idx = hival + 1; idx < 256; idx++) memcpy(info->palette + idx * 3, info->palette + hival * 3, 3);
    bp_func_free(tinta);
    free(decoded);
}

static bool bp_parse_image_info(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_image_info *info) {
    memset(info, 0, sizeof(*info));
    if (!img_stm || img_stm->type != BP_VAL_STREAM || !img_stm->u.stream.dict) return false;
    const bp_val *dict = img_stm->u.stream.dict;

    info->img_w = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Width"), 0);
    info->img_h = bp_val_int(bp_dict_get_resolved(doc, arena, dict, "Height"), 0);
    if (info->img_w <= 0 || info->img_h <= 0 || info->img_w > BP_IMG_MAX_LADO || info->img_h > BP_IMG_MAX_LADO) {
        return false;
    }

    bp_val *im_val = bp_dict_get_resolved(doc, arena, dict, "ImageMask");
    info->is_mask = (im_val && im_val->type == BP_VAL_BOOL && im_val->u.b != 0);
    const bp_val *suave = bp_dict_get_resolved(doc, arena, dict, "Interpolate");
    info->suave = suave && suave->type == BP_VAL_BOOL && suave->u.b != 0;

    bp_val *filter_val = bp_dict_get_resolved(doc, arena, dict, "Filter");
    const bp_val *ultimo = filter_val && filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len > 0
        ? bp_resolve(doc, arena, filter_val->u.arr.items[filter_val->u.arr.len - 1]) : filter_val;
    info->is_jpx = bp_name_eq(ultimo, "JPXDecode", NULL);

    info->bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dict, "BitsPerComponent"),
                                info->is_mask ? 1 : 8);
    if (info->is_mask) info->bpc = 1;
    if (info->is_jpx) info->bpc = 8; /* los bits los dice el JPX, y sale a 8 (kripta_jpx.c) */
    /* Estos dos dan siempre muestras de 1 bit, diga lo que diga el diccionario (tabla 89). */
    if (bp_name_eq(ultimo, "JBIG2Decode", NULL) || bp_name_eq(ultimo, "CCITTFaxDecode", "CCF")) info->bpc = 1;
    if (info->bpc != 1 && info->bpc != 2 && info->bpc != 4 && info->bpc != 8 && info->bpc != 16) {
        return false;
    }

    /* Filter inspection */
    bp_val *dp_val = bp_dict_get_resolved(doc, arena, dict, "DecodeParms");
    if (!dp_val) dp_val = bp_dict_get_resolved(doc, arena, dict, "DP");

    if (!filter_val) {
        info->is_raw = true;
    } else if (filter_val->type == BP_VAL_NAME) {
        if (bp_name_eq(filter_val, "DCTDecode", "DCT")) info->is_dct = true;
        else if (bp_name_eq(filter_val, "FlateDecode", "Fl")) info->is_flate = true;
    } else if (filter_val->type == BP_VAL_ARRAY && filter_val->u.arr.len > 0) {
        int last = filter_val->u.arr.len - 1;
        bp_val *last_f = bp_resolve(doc, arena, filter_val->u.arr.items[last]);
        if (bp_name_eq(last_f, "DCTDecode", "DCT")) info->is_dct = true;
        if (filter_val->u.arr.len == 1 && bp_name_eq(last_f, "FlateDecode", "Fl")) {
            info->is_flate = true;
        }
        if (dp_val && dp_val->type == BP_VAL_ARRAY && dp_val->u.arr.len > 0) {
            dp_val = bp_resolve(doc, arena, dp_val->u.arr.items[0]);
        }
    }

    if (info->is_mask) {
        info->cs_type = BP_CS_GRAY;
        info->comps = 1;
    } else {
        bp_val *cs = bp_dict_get_resolved(doc, arena, dict, "ColorSpace");
        info->sin_cs = cs == NULL;
        if (cs && cs->type == BP_VAL_ARRAY && cs->u.arr.len > 0) {
            bp_val *head = bp_resolve(doc, arena, cs->u.arr.items[0]);
            if (bp_name_eq(head, "Indexed", "I")) {
                bp_parse_indexed_cs(doc, arena, cs, info);
            } else if (!bp_tintas_imagen(doc, arena, cs, head, info)) {
                bp_parse_base_cs(doc, arena, cs, &info->cs_type, &info->comps, &info->cal);
            }
        } else {
            bp_parse_base_cs(doc, arena, cs, &info->cs_type, &info->comps, &info->cal);
        }
    }

    /* Decode array */
    for (int c = 0; c < info->comps && c < BP_CS_ESPECIAL_MAX; c++) {
        info->dmin[c] = 0.0;
        if (info->cs_type == BP_CS_INDEXED) {
            info->dmax[c] = (double)((1u << info->bpc) - 1u);
        } else if (info->cs_type == BP_CS_LAB && !info->transformacion) {
            /* La tabla 90 dice el /Range del espacio; MuPDF, PDFium y PDFKit leen de -128 a 127, y así se queda. */
            info->dmin[0] = 0.0; info->dmax[0] = 100.0;
            info->dmin[1] = -128.0; info->dmax[1] = 127.0;
            info->dmin[2] = -128.0; info->dmax[2] = 127.0;
        } else {
            info->dmax[c] = 1.0;
        }
    }
    info->is_default_decode = true;
    bp_val *dec_val = bp_dict_get_resolved(doc, arena, dict, "Decode");
    if (dec_val && dec_val->type == BP_VAL_ARRAY && dec_val->u.arr.len >= info->comps * 2) {
        info->is_default_decode = false;
        for (int c = 0; c < info->comps && c < BP_CS_ESPECIAL_MAX; c++) {
            info->dmin[c] = bp_val_num(bp_resolve(doc, arena, dec_val->u.arr.items[c * 2]), info->dmin[c]);
            info->dmax[c] = bp_val_num(bp_resolve(doc, arena, dec_val->u.arr.items[c * 2 + 1]), info->dmax[c]);
        }
        /* Check if explicitly specified decode happens to be identity [0 1 ...] */
        if (info->cs_type != BP_CS_INDEXED && info->cs_type != BP_CS_LAB) {
            bool ident = true;
            for (int c = 0; c < info->comps && c < BP_CS_ESPECIAL_MAX; c++) {
                if (fabs(info->dmin[c] - 0.0) > 1e-6 || fabs(info->dmax[c] - 1.0) > 1e-6) {
                    ident = false;
                    break;
                }
            }
            info->is_default_decode = ident;
        }
    }

    info->predictor = 1;
    info->pred_colors = info->comps;
    info->pred_bpc = info->bpc;
    info->pred_cols = info->img_w;
    if (dp_val && dp_val->type == BP_VAL_DICT) {
        info->predictor = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Predictor"), 1);
        info->pred_colors = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Colors"), info->comps);
        info->pred_bpc = (int)bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "BitsPerComponent"), info->bpc);
        info->pred_cols = bp_val_int(bp_dict_get_resolved(doc, arena, dp_val, "Columns"), info->img_w);
    }

    return true;
}

/* La parte de una imagen que se ve en los píxeles [dx0, dx1) x [dy0, dy1): u0, v0, u1 y v1 de 0 a 1, con v hacia abajo.
 * inv lleva de los píxeles al cuadrado unidad. Cuenta con lo que abarca la media de un píxel a cada lado. */
static void bp_caja_vista(bp_mat inv, int dx0, int dy0, int dx1, int dy1, double caja[4]) {
    const double x = 0.5 * ((double)dx0 + dx1), y = 0.5 * ((double)dy0 + dy1);
    const double mx = 0.5 * ((double)dx1 - dx0), my = 0.5 * ((double)dy1 - dy0);
    double u, v;
    bp_mat_apply(inv, x, y, &u, &v);
    const double mu = fabs(inv.a) * mx + fabs(inv.c) * my + hypot(inv.a, inv.c);
    const double mv = fabs(inv.b) * mx + fabs(inv.d) * my + hypot(inv.b, inv.d);
    const double c[4] = {u - mu, 1.0 - v - mv, u + mu, 1.0 - v + mv};
    for (int i = 0; i < 4; i++) caja[i] = c[i] > 0.0 ? (c[i] < 1.0 ? c[i] : 1.0) : 0.0;
}

/* Deja en info lo que dice img, descodificada de la imagen de dict: sus medidas y, si hace falta, su espacio (bp_jpx). */
static void bp_jpx_info(bp_doc *doc, bp_arena *arena, const bp_val *dict, const kripta_jpx_img *img, bp_image_info *info) {
    info->img_w = img->w;
    info->img_h = img->h;
    info->jpx_bits = img->bits;
    if (!info->sin_cs && info->comps == img->comps) return;
    info->comps = img->comps;
    info->cs_type = img->comps == 1 ? BP_CS_GRAY : img->comps == 3 ? BP_CS_RGB : BP_CS_CMYK;
    info->transformacion = NULL; /* la de Separation o DeviceN es para otras componentes */
    info->sin_tinta = false;
    info->cal.hay = false;
    info->cal.tintas = NULL;
    info->is_default_decode = true;
    const bp_val *dec = bp_dict_get_resolved(doc, arena, dict, "Decode");
    const bool hay = info->sin_cs && dec && dec->type == BP_VAL_ARRAY && dec->u.arr.len >= 2 * img->comps;
    for (int c = 0; c < img->comps; c++) {
        info->dmin[c] = hay ? bp_val_num(bp_resolve(doc, arena, dec->u.arr.items[2 * c]), 0.0) : 0.0;
        info->dmax[c] = hay ? bp_val_num(bp_resolve(doc, arena, dec->u.arr.items[2 * c + 1]), 1.0) : 1.0;
        if (info->dmin[c] != 0.0 || info->dmax[c] != 1.0) info->is_default_decode = false;
    }
}

/* Unidades de trabajo de kripta_jpx.c por byte de lo que puede dar la página: son coeficientes por pasada, y una foto muy
 * poco comprimida gasta unas quince por muestra. */
#define BP_JPX_POR_BYTE 2

/* Descodifica los n bytes JPXDecode de la imagen que describe info y la deja como sale: a 8 bits, con sus medidas (al
 * menos min_w x min_h si las tenía) y, si el PDF no da /ColorSpace o da uno con más componentes de las que hay, con su
 * espacio. Si alfa no es NULL, deja en *alfa la opacidad de /SMaskInData. Solo valen las muestras de caja (bp_caja_vista)
 * y sus vecinas. En *gasto, lo que apunta a la página. false si no se puede. */
static bool bp_jpx(bp_doc *doc, bp_arena *arena, const bp_val *dict, const uint8_t *datos, size_t n,
                       bp_image_info *info, uint32_t min_w, uint32_t min_h, const double caja[4], int hilos,
                       uint8_t **alfa, int64_t *gasto, kripta_jpx_img *sale) {
    const kripta_jpx_op op = {
        .min_w = min_w, .min_h = min_h, .comps = info->sin_cs ? 0 : info->comps,
        .indices = info->cs_type == BP_CS_INDEXED,
        .opacidad = alfa != NULL,
        .parte = true, .u0 = caja[0], .v0 = caja[1], .u1 = caja[2], .v1 = caja[3],
        .hilos = hilos,
        .mem = doc->mem_budget_bytes > 0 && doc->mem_budget_bytes / 4u < BP_DEC_FLUJO ? doc->mem_budget_bytes / 4u : BP_DEC_FLUJO
    };
    const int64_t queda = (int64_t)bp_dec_tope(doc) - __atomic_load_n(&bp_cuenta_de(doc)->dec_pagina, __ATOMIC_RELAXED);
    if (queda <= 0) return false;
    int64_t trabajo = queda * BP_JPX_POR_BYTE;
    kripta_jpx_img img;
    const bool ok = kripta_jpx(datos, n, &op, &trabajo, &img);
    *gasto = queda - trabajo / BP_JPX_POR_BYTE;
    __atomic_add_fetch(&bp_cuenta_de(doc)->dec_pagina, *gasto, __ATOMIC_RELAXED);
    if (!ok) return false;
    bp_jpx_info(doc, arena, dict, &img, info);
    if (alfa) *alfa = img.alfa;
    else free(img.alfa);
    if (img.alfa && img.premultiplicada) {
        const size_t k = (size_t)img.comps, m = (size_t)img.w * (size_t)img.h;
        for (size_t i = 0; i < m; i++) {
            const uint32_t a = img.alfa[i];
            for (size_t c = 0; a > 0 && c < k; c++) {
                const uint32_t v = (img.px[i * k + c] * 255u + a / 2u) / a;
                img.px[i * k + c] = v > 255u ? 255 : (uint8_t)v;
            }
        }
    }
    *sale = img;
    return true;
}

/* Giant-Image Multi-Thread Streaming Fast Path */

#define BP_MAX_RING_SLOTS 6
#define BP_READ_SLOTS     4
#define BP_READ_BUF_SZ    (1024u * 1024u)

typedef struct bp_chunk_slot {
    uint8_t *data;
    int64_t row_count;
} bp_chunk_slot;

typedef struct bp_row_ring {
    bp_chunk_slot slots[BP_MAX_RING_SLOTS];
    int num_slots;
    int64_t chunk_rows;
    size_t row_bytes;
    int64_t total_rows;
    int64_t head;
    int64_t tail;
    bool producer_done;
    int error;
    pthread_mutex_t mu;
    pthread_cond_t can_push;
    pthread_cond_t can_pop;
} bp_row_ring;

typedef struct bp_file_reader {
    int fd;
    size_t file_off;
    size_t total_len;
    uint8_t *bufs[BP_READ_SLOTS];
    size_t lens[BP_READ_SLOTS];
    int64_t head;
    int64_t tail;
    bool done;
    bool abort_flag;
    int error;
    pthread_mutex_t mu;
    pthread_cond_t can_push;
    pthread_cond_t can_pop;
} bp_file_reader;

typedef struct bp_producer_args {
    bp_row_ring *ring;
    const uint8_t *src;
    int fd;
    size_t file_off;
    size_t src_len;
    bool use_pread;
    bool is_flate;
    int predictor;
    int comps;
    uint8_t *arriba; /* con predictor PNG, la última fila de la ranura anterior; NULL: el filtro lo deshace quien lee la ranura */
    bool hay_arriba;
    int64_t hechas; /* sin comprimir, las filas que ya están puestas */
} bp_producer_args;

static void *bp_reader_thread(void *arg) {
    bp_file_reader *r = (bp_file_reader *)arg;
    size_t rem = r->total_len;
    size_t cur_off = r->file_off;

    while (rem > 0) {
        pthread_mutex_lock(&r->mu);
        while ((r->head - r->tail) >= BP_READ_SLOTS && !r->abort_flag) {
            pthread_cond_wait(&r->can_push, &r->mu);
        }
        if (r->abort_flag) {
            pthread_mutex_unlock(&r->mu);
            return NULL;
        }
        int idx = (int)(r->head % BP_READ_SLOTS);
        pthread_mutex_unlock(&r->mu);

        size_t want = rem > BP_READ_BUF_SZ ? BP_READ_BUF_SZ : rem;
        int64_t got = bp_pread_fd(r->fd, r->bufs[idx], want, cur_off);
        if (got <= 0) {
            pthread_mutex_lock(&r->mu);
            r->error = (got < 0) ? -1 : 0;
            r->done = true;
            pthread_cond_broadcast(&r->can_pop);
            pthread_mutex_unlock(&r->mu);
            return NULL;
        }
#ifdef POSIX_FADV_DONTNEED
        if (r->total_len > 32u * 1024u * 1024u) {
            (void)posix_fadvise(r->fd, (off_t)cur_off, (off_t)got, POSIX_FADV_DONTNEED);
        }
#endif
        cur_off += (size_t)got;
        rem -= (size_t)got;

        pthread_mutex_lock(&r->mu);
        r->lens[idx] = (size_t)got;
        r->head++;
        if ((r->head - r->tail) == 1) {
            pthread_cond_signal(&r->can_pop);
        }
        pthread_mutex_unlock(&r->mu);
    }

    pthread_mutex_lock(&r->mu);
    r->done = true;
    pthread_cond_broadcast(&r->can_pop);
    pthread_mutex_unlock(&r->mu);
    return NULL;
}

typedef struct bp_producer_input {
    bool use_reader;
    bool use_pread;
    int fd;
    size_t file_off;
    const uint8_t *mem_src;
    size_t total_len;
    size_t pos;
    bp_file_reader reader;
    pthread_t reader_tid;
    bool reader_started;
    bool reader_inited;
    bool has_held_slot;
    uint8_t *sync_buf;
    size_t sync_cap;
    bool eof;
    int err;
} bp_producer_input;

static inline void bp_pin_free_reader(bp_producer_input *pin) {
    for (int i = 0; i < BP_READ_SLOTS; i++) {
        free(pin->reader.bufs[i]);
        pin->reader.bufs[i] = NULL;
    }
    pthread_mutex_destroy(&pin->reader.mu);
    pthread_cond_destroy(&pin->reader.can_push);
    pthread_cond_destroy(&pin->reader.can_pop);
    pin->reader_inited = false;
}

static void bp_pin_stop_reader(bp_producer_input *pin) {
    if (!pin->reader_started) return;
    pthread_mutex_lock(&pin->reader.mu);
    pin->reader.abort_flag = true;
    pthread_cond_broadcast(&pin->reader.can_push);
    pthread_cond_broadcast(&pin->reader.can_pop);
    pthread_mutex_unlock(&pin->reader.mu);
    pthread_join(pin->reader_tid, NULL);
    pin->reader_started = false;
    pin->has_held_slot = false;
}

static int bp_pin_init(bp_producer_input *pin, const bp_producer_args *p) {
    memset(pin, 0, sizeof(*pin));
    pin->fd = p->fd;
    pin->file_off = p->file_off;
    pin->mem_src = p->src;
    pin->total_len = p->src_len;
    pin->use_pread = p->use_pread;

    if (!p->use_pread || !p->is_flate) return 0;

    if (p->src_len > 16u * 1024u * 1024u) {
        pin->reader.fd = p->fd;
        pin->reader.file_off = p->file_off;
        pin->reader.total_len = p->src_len;
        pthread_mutex_init(&pin->reader.mu, NULL);
        pthread_cond_init(&pin->reader.can_push, NULL);
        pthread_cond_init(&pin->reader.can_pop, NULL);
        pin->reader_inited = true;

        bool alloc_ok = true;
        for (int i = 0; i < BP_READ_SLOTS; i++) {
            pin->reader.bufs[i] = (uint8_t *)malloc(BP_READ_BUF_SZ);
            if (!pin->reader.bufs[i]) { alloc_ok = false; break; }
        }
        if (alloc_ok && bp_hilo_crear(&pin->reader_tid, NULL, bp_reader_thread, &pin->reader) == 0) {
            pin->use_reader = true;
            pin->reader_started = true;
            return 0;
        }
        /* Fallback to synchronous pread if thread/buffer creation fails */
        bp_pin_free_reader(pin);
    }

    pin->sync_cap = p->src_len < BP_READ_BUF_SZ ? (p->src_len ? p->src_len : 1u) : BP_READ_BUF_SZ;
    pin->sync_buf = (uint8_t *)malloc(pin->sync_cap);
    return pin->sync_buf ? 0 : -1;
}

static void bp_pin_destroy(bp_producer_input *pin) {
    bp_pin_stop_reader(pin);
    if (pin->reader_inited) {
        for (int i = 0; i < BP_READ_SLOTS; i++) {
            free(pin->reader.bufs[i]);
        }
        pthread_mutex_destroy(&pin->reader.mu);
        pthread_cond_destroy(&pin->reader.can_push);
        pthread_cond_destroy(&pin->reader.can_pop);
        pin->reader_inited = false;
    }
    free(pin->sync_buf);
    pin->sync_buf = NULL;
}

static void bp_pin_reset(bp_producer_input *pin) {
    pin->pos = 0;
    pin->eof = false;
    pin->err = 0;
    if (pin->use_reader) {
        bp_pin_stop_reader(pin);
        pin->reader.head = 0;
        pin->reader.tail = 0;
        pin->reader.done = false;
        pin->reader.abort_flag = false;
        pin->reader.error = 0;
        if (bp_hilo_crear(&pin->reader_tid, NULL, bp_reader_thread, &pin->reader) == 0) {
            pin->reader_started = true;
        } else {
            pin->use_reader = false;
            if (!pin->sync_buf) {
                pin->sync_cap = pin->total_len < BP_READ_BUF_SZ ? (pin->total_len ? pin->total_len : 1u) : BP_READ_BUF_SZ;
                pin->sync_buf = (uint8_t *)malloc(pin->sync_cap);
            }
        }
    }
}

static void bp_pin_fill(bp_producer_input *pin, bp_zstream *zs) {
    if (pin->use_reader) {
        bp_file_reader *r = &pin->reader;
        if (pin->has_held_slot) {
            pthread_mutex_lock(&r->mu);
            bool was_full = (r->head - r->tail) >= BP_READ_SLOTS;
            r->tail++;
            if (was_full) pthread_cond_signal(&r->can_push);
            pthread_mutex_unlock(&r->mu);
            pin->has_held_slot = false;
        }

        pthread_mutex_lock(&r->mu);
        while (r->tail == r->head && !r->done && !r->abort_flag) {
            pthread_cond_wait(&r->can_pop, &r->mu);
        }
        if (r->tail == r->head) {
            if (r->error) pin->err = -1;
            pin->eof = true;
            pthread_mutex_unlock(&r->mu);
            return;
        }
        int idx = (int)(r->tail % BP_READ_SLOTS);
        zs->next_in = (Bytef *)r->bufs[idx];
        zs->avail_in = (uInt)r->lens[idx];
        pin->has_held_slot = true;
        pthread_mutex_unlock(&r->mu);
        return;
    }

    if (pin->pos >= pin->total_len) {
        pin->eof = true;
        return;
    }

    if (pin->use_pread) {
        size_t rem = pin->total_len - pin->pos;
        size_t want = rem > pin->sync_cap ? pin->sync_cap : rem;
        int64_t got = bp_pread_fd(pin->fd, pin->sync_buf, want, pin->file_off + pin->pos);
        if (got < 0) {
            pin->err = -1;
            pin->eof = true;
            return;
        }
        if (got == 0) {
            pin->eof = true;
            return;
        }
        pin->pos += (size_t)got;
        zs->next_in = (Bytef *)pin->sync_buf;
        zs->avail_in = (uInt)got;
        return;
    }

    size_t rem = pin->total_len - pin->pos;
    uint32_t chunk = rem > 0x40000000u ? 0x40000000u : (uint32_t)rem;
    zs->next_in = (Bytef *)(uintptr_t)(pin->mem_src + pin->pos);
    zs->avail_in = chunk;
    pin->pos += chunk;
}

/* Espera a que haya un hueco libre. No hay aviso de abandono: el consumidor vacía el anillo hasta que el productor
 * acaba, así que siempre lo habrá. */
static bp_chunk_slot *bp_ring_acquire_slot(bp_row_ring *ring) {
    pthread_mutex_lock(&ring->mu);
    while ((ring->head - ring->tail) >= ring->num_slots) {
        pthread_cond_wait(&ring->can_push, &ring->mu);
    }
    bp_chunk_slot *slot = &ring->slots[ring->head % ring->num_slots];
    pthread_mutex_unlock(&ring->mu);
    return slot;
}

static void bp_ring_commit_slot(bp_row_ring *ring) {
    pthread_mutex_lock(&ring->mu);
    ring->head++;
    if ((ring->head - ring->tail) == 1) {
        pthread_cond_signal(&ring->can_pop);
    }
    pthread_mutex_unlock(&ring->mu);
}

static void bp_ring_finish_producer(bp_row_ring *ring, int error) {
    pthread_mutex_lock(&ring->mu);
    ring->error = error;
    ring->producer_done = true;
    pthread_cond_broadcast(&ring->can_pop);
    pthread_mutex_unlock(&ring->mu);
}

/* Deshace, en su sitio, el filtro PNG de n filas seguidas de `ancho` bytes, el primero el filtro. arriba es la de antes, ya
 * deshecha, o NULL. Devuelve la última. */
static const uint8_t *bp_filas_sin_png(uint8_t *fila, int64_t n, size_t ancho, size_t bpp, const uint8_t *arriba) {
    for (int64_t i = 0; i < n; i++, fila += ancho) {
        bp_png_tramo(fila[0], fila + 1, arriba, fila + 1, 0, ancho - 1u, bpp);
        arriba = fila + 1;
    }
    return arriba;
}

/* Deshace el predictor de las n primeras filas de una ranura; el de PNG, solo si no lo deja para quien las lee. */
static void bp_ranura_sin_predictor(bp_producer_args *p, uint8_t *filas, int64_t n) {
    const size_t ancho = p->ring->row_bytes;
    if (p->predictor == 2) {
        for (int64_t i = 0; i < n; i++)
            bp_apply_tiff_row(filas + (size_t)i * ancho, ancho, ancho / (size_t)p->comps, p->comps, 8);
    } else if (p->arriba && n > 0) {
        const uint8_t *u = bp_filas_sin_png(filas, n, ancho, (size_t)p->comps, p->hay_arriba ? p->arriba : NULL);
        memcpy(p->arriba, u, ancho - 1u);
        p->hay_arriba = true;
    }
}

/* Pone filas sin comprimir en las ranuras. espera: a que se vacíe alguna, hasta ponerlas todas; si no, solo en las que haya libres. */
static void bp_filas_crudas(bp_producer_args *p, bool espera) {
    bp_row_ring *const ring = p->ring;
    const size_t row_bytes = ring->row_bytes;
    while (p->hechas < ring->total_rows) {
        if (!espera && ring->head - ring->tail >= ring->num_slots) return;
        const size_t pos = (size_t)p->hechas * row_bytes;
        int64_t rem_rows = ring->total_rows - p->hechas;
        int64_t batch = rem_rows < ring->chunk_rows ? rem_rows : ring->chunk_rows;
        const size_t quedan = (p->src_len - pos) / row_bytes; /* filas enteras */
        if ((size_t)batch > quedan) batch = (int64_t)quedan;
        if (batch == 0) {
            bp_ring_finish_producer(ring, p->hechas > 0 ? 0 : -1);
            return;
        }
        size_t need = (size_t)batch * row_bytes;
        bp_chunk_slot *slot = bp_ring_acquire_slot(ring);
        if (p->use_pread) {
            if (bp_pread_fd(p->fd, slot->data, need, p->file_off + pos) != (int64_t)need) {
                bp_ring_finish_producer(ring, -1);
                return;
            }
        } else {
            memcpy(slot->data, p->src + pos, need);
        }
        slot->row_count = batch;
        bp_ring_commit_slot(ring);
        p->hechas += batch;
    }
    bp_ring_finish_producer(ring, 0);
}

static void *bp_stream_producer_thread(void *arg) {
    bp_producer_args *p = (bp_producer_args *)arg;
    bp_row_ring *ring = p->ring;
    size_t row_bytes = ring->row_bytes;

    if (!p->is_flate) {
        bp_filas_crudas(p, true);
        return NULL;
    }

    /* FlateDecode streaming inflation */
    bp_producer_input pin;
    if (bp_pin_init(&pin, p) != 0) {
        bp_pin_destroy(&pin);
        bp_ring_finish_producer(ring, -1);
        return NULL;
    }

    int window_bits = 0;
    int err = 0;

retry_raw:
    {
        bp_zstream zs;
        memset(&zs, 0, sizeof(zs));
        int rc = (window_bits == 0) ? bp_inflateInit(&zs) : bp_inflateInit2(&zs, window_bits);
        if (rc != Z_OK) {
            bp_pin_destroy(&pin);
            bp_ring_finish_producer(ring, -1);
            return NULL;
        }

        int64_t rows_done = 0;
        bp_chunk_slot *slot = NULL;
        size_t slot_fill = 0;
        size_t slot_cap_bytes = 0;
        bool need_retry = false;
        err = 0;

        while (rows_done < ring->total_rows) {
            if (zs.avail_in == 0 && !pin.eof) {
                bp_pin_fill(&pin, &zs);
                if (pin.err != 0) { err = -1; break; }
            }

            if (!slot) {
                slot = bp_ring_acquire_slot(ring);
                int64_t rem_rows = ring->total_rows - rows_done;
                int64_t want_rows = rem_rows < ring->chunk_rows ? rem_rows : ring->chunk_rows;
                slot_cap_bytes = (size_t)want_rows * row_bytes;
                slot_fill = 0;
            }
            size_t need = slot_cap_bytes - slot_fill;
            uint32_t out_chunk = need > 0x40000000u ? 0x40000000u : (uint32_t)need;
            zs.next_out = (Bytef *)(slot->data + slot_fill);
            zs.avail_out = out_chunk;

            int ret = bp_inflate(&zs, Z_NO_FLUSH);
            size_t got = (size_t)(out_chunk - zs.avail_out);
            slot_fill += got;

            if (slot_fill == slot_cap_bytes) {
                int64_t n_rows = (int64_t)(slot_fill / row_bytes);
                bp_ranura_sin_predictor(p, slot->data, n_rows);
                slot->row_count = n_rows;
                bp_ring_commit_slot(ring);
                slot = NULL;
                rows_done += n_rows;
                slot_fill = 0;
                if (rows_done >= ring->total_rows) break;
            }

            if (ret == Z_STREAM_END) {
                if (slot && slot_fill >= row_bytes) {
                    int64_t n_rows = (int64_t)(slot_fill / row_bytes);
                    bp_ranura_sin_predictor(p, slot->data, n_rows);
                    slot->row_count = n_rows;
                    bp_ring_commit_slot(ring);
                    slot = NULL;
                    rows_done += n_rows;
                }
                break;
            }
            if (ret == Z_DATA_ERROR && window_bits == 0 && rows_done == 0 && slot_fill == 0) {
                need_retry = true;
                break;
            }
            const bool roto = ret != Z_OK && ret != Z_BUF_ERROR;
            if (roto || (ret == Z_BUF_ERROR && zs.avail_in == 0 && pin.eof && got == 0)) {
                if (slot && slot_fill >= row_bytes) {
                    int64_t n_rows = (int64_t)(slot_fill / row_bytes);
                    bp_ranura_sin_predictor(p, slot->data, n_rows);
                    slot->row_count = n_rows;
                    bp_ring_commit_slot(ring);
                    slot = NULL;
                    rows_done += n_rows;
                }
                err = (rows_done > 0) ? 0 : -1;
                break;
            }
        }

        bp_inflateEnd(&zs);

        if (need_retry) {
            window_bits = -15;
            bp_pin_reset(&pin);
            goto retry_raw;
        }
    }

    bp_pin_destroy(&pin);
    bp_ring_finish_producer(ring, err);
    return NULL;
}

static void bp_compute_axis_spans(int64_t img_len, double scale, double trans,
                                  int dst0, int dst_len, int *span_s, int *span_e) {
    /* px(col) = scale * ((col + 0.5) / img_len) + trans */
    double inv_scale = 1.0 / scale;
    int *bounds = (int *)malloc((size_t)(dst_len + 1) * sizeof(int));
    if (!bounds) {
        for (int i = 0; i < dst_len; i++) { span_s[i] = 0; span_e[i] = 0; }
        return;
    }

    if (scale > 0.0) {
        for (int b = 0; b <= dst_len; b++) {
            double target = (double)(dst0 + b);
            double est = ceil((target - trans) * inv_scale * (double)img_len - 0.5);
            int64_t c = (int64_t)est;
            if (c < 0) c = 0;
            if (c > img_len) c = img_len;
            while (c > 0 && floor(scale * (((double)(c - 1) + 0.5) / (double)img_len) + trans) >= target) c--;
            while (c < img_len && floor(scale * (((double)c + 0.5) / (double)img_len) + trans) < target) c++;
            bounds[b] = (int)c;
        }
        for (int i = 0; i < dst_len; i++) {
            span_s[i] = bounds[i];
            span_e[i] = bounds[i + 1];
        }
    } else {
        for (int b = 0; b <= dst_len; b++) {
            double target = (double)(dst0 + b);
            double est = ceil((target - trans) * inv_scale * (double)img_len - 0.5);
            int64_t c = (int64_t)est;
            if (c < 0) c = 0;
            if (c > img_len) c = img_len;
            while (c > 0 && floor(scale * (((double)(c - 1) + 0.5) / (double)img_len) + trans) < target) c--;
            while (c < img_len && floor(scale * (((double)c + 0.5) / (double)img_len) + trans) >= target) c++;
            bounds[b] = (int)c;
        }
        for (int i = 0; i < dst_len; i++) {
            span_s[i] = bounds[i + 1];
            span_e[i] = bounds[i];
        }
    }

    /* Handle upscaling along this axis so no in-bounds pixel is left empty */
    if (fabs(scale) > (double)img_len) {
        for (int i = 0; i < dst_len; i++) {
            if (span_s[i] >= span_e[i]) {
                double center = (double)(dst0 + i) + 0.5;
                int64_t c = (int64_t)floor((center - trans) * inv_scale * (double)img_len);
                if (c >= 0 && c < img_len) {
                    span_s[i] = (int)c;
                    span_e[i] = (int)c + 1;
                }
            }
        }
    }
    free(bounds);
}

/* Deja x (float o vector) ya redondeado: el compilador no puede reasociarlo ni fundirlo con lo que sigue. */
#define BP_FILAS_FIJAR(x) __asm__("" : "+m"(x))
/* n muestras RGB seguidas a RGBA opaco, con kripta_cal_tabla_de_lineal: de las curvas ya leídas en lut, la matriz m y la curva t.
 * Solo donde se sabe en qué orden suma el compilador (abajo). */
#define BP_CURVAS_FILA false
#define BP_CAL_FILA(lut, m, t, p, n, o) ((void)(o))
/* Ocho píxeles de una imagen opaca que va directa a los bytes (kripta_imagen_filas.inc). De dos filas ya estiradas a lo ancho, a y b
 * (RGBA en float), escribe en d los 32 bytes de a + ty (b - a), con la conversión de bp_conv_bloques. Devuelve true si algún canal queda
 * a `um` o menos (en unidades de byte) de un cambio de nivel: entonces lo escrito no vale y quien llama repite el bloque con la cuenta de
 * siempre. Solo donde hay vectores (abajo); si no, BP_DIRECTA_VECTOR es falso y nadie la llama. */
#define BP_DIRECTA_VECTOR false
#define BP_DIRECTA_BLOQUE(a, b, ty, um, d) true
/* Ocho trozos de un píxel de una imagen de 1 bit reducida (kripta_imagen_bits.inc), de hasta nueve muestras seguidas cada uno. De cada
 * uno: los dos bytes de la fila en los que está, contados desde b0 y el primero en la posición impar; por cuánto se multiplican para que
 * empiece en el bit más alto; y entonces, qué bits son suyos, cuál es el último y lo que se quita si valen uno el primero y el último. */
typedef struct bp_bits_ocho {
    uint8_t byte[16];
    uint16_t por[8], vale[8], ultimo[8], falta0[8], falta1[8];
    int64_t b0;
} bp_bits_ocho;
/* En h, lo que pesan los unos de la fila p en n grupos de ocho píxeles, de uno o dos trozos cada píxel. Lee dieciséis bytes desde cada b0.
 * Solo donde hay vectores (abajo); si no, BP_BITS_VECTOR es falso y nadie la llama. */
#define BP_BITS_VECTOR false
#define BP_BITS_PESAN(p, o, n, partes, h) ((void)(o))
#if defined(__x86_64__)
#include <immintrin.h>
#undef BP_FILAS_FIJAR
#define BP_FILAS_FIJAR(x) __asm__("" : "+x"(x))
BP_X86_AVX2 static inline __m128i bp_bits_ocho_avx2(const uint8_t *p, const bp_bits_ocho *o) {
    const __m128i cuantos = _mm_setr_epi8(0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4), medio = _mm_set1_epi8(15);
    const __m128i junto = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(p + o->b0)), _mm_loadu_si128((const __m128i *)(const void *)o->byte));
    const __m128i t = _mm_and_si128(_mm_mullo_epi16(junto, _mm_loadu_si128((const __m128i *)(const void *)o->por)),
                                    _mm_loadu_si128((const __m128i *)(const void *)o->vale));
    if (_mm_testz_si128(t, t)) return t; /* el papel */
    const __m128i u = _mm_loadu_si128((const __m128i *)(const void *)o->ultimo);
    const __m128i a = _mm_and_si128(_mm_srai_epi16(t, 15), _mm_loadu_si128((const __m128i *)(const void *)o->falta0));
    const __m128i b = _mm_and_si128(_mm_cmpeq_epi16(_mm_and_si128(t, u), u), _mm_loadu_si128((const __m128i *)(const void *)o->falta1));
    const __m128i c = _mm_add_epi8(_mm_shuffle_epi8(cuantos, _mm_and_si128(t, medio)),
                                   _mm_shuffle_epi8(cuantos, _mm_and_si128(_mm_srli_epi16(t, 4), medio)));
    return _mm_sub_epi16(_mm_slli_epi16(_mm_maddubs_epi16(c, _mm_set1_epi8(1)), 8), _mm_add_epi16(a, b));
}
BP_X86_AVX2 static void bp_bits_pesan_avx2(const uint8_t *p, const bp_bits_ocho *o, int n, int partes, uint16_t *restrict h) {
    for (int i = 0; i < n; i++, o += partes, h += 8) {
        __m128i v = bp_bits_ocho_avx2(p, o);
        if (partes == 2) v = _mm_hadd_epi16(v, bp_bits_ocho_avx2(p, o + 1));
        _mm_storeu_si128((__m128i *)(void *)h, v);
    }
}
#undef BP_BITS_VECTOR
#define BP_BITS_VECTOR (bp_x86_v3() != 0)
#undef BP_BITS_PESAN
#define BP_BITS_PESAN(p, o, n, partes, h) bp_bits_pesan_avx2(p, o, n, partes, h)
BP_X86_AVX2 static inline __m256i bp_directa_2px(const float *a, const float *b, __m256 t, __m256 um, __m256 *cerca) {
    const __m256 u = _mm256_loadu_ps(a);
    __m256 v = _mm256_fmadd_ps(t, _mm256_sub_ps(_mm256_loadu_ps(b), u), u);
    v = _mm256_min_ps(_mm256_max_ps(v, _mm256_setzero_ps()), _mm256_set1_ps(1.0f)); /* como bp_conv_2px */
    const __m256 e = _mm256_fmadd_ps(v, _mm256_set1_ps(255.0f), _mm256_set1_ps(0.5f));
    const __m256 lejos = _mm256_sub_ps(e, _mm256_round_ps(e, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC));
    *cerca = _mm256_or_ps(*cerca, _mm256_cmp_ps(_mm256_andnot_ps(_mm256_set1_ps(-0.0f), lejos), um, _CMP_LE_OQ));
    return _mm256_cvttps_epi32(e);
}
BP_X86_AVX2 static inline bool bp_directa_bloque_avx2(const float *a, const float *b, float ty, float um, uint8_t *d) {
    const __m256 t = _mm256_set1_ps(ty), u = _mm256_set1_ps(um);
    __m256 cerca = _mm256_setzero_ps();
    const __m256i p0 = bp_directa_2px(a, b, t, u, &cerca), p1 = bp_directa_2px(a + 8, b + 8, t, u, &cerca);
    const __m256i p2 = bp_directa_2px(a + 16, b + 16, t, u, &cerca), p3 = bp_directa_2px(a + 24, b + 24, t, u, &cerca);
    const __m256i v = _mm256_packus_epi16(_mm256_packs_epi32(p0, p1), _mm256_packs_epi32(p2, p3));
    _mm256_storeu_si256((__m256i *)(void *)d, _mm256_permutevar8x32_epi32(v, _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7)));
    return _mm256_movemask_ps(cerca) != 0;
}
#undef BP_DIRECTA_VECTOR
#define BP_DIRECTA_VECTOR (bp_x86_v3() != 0)
#undef BP_DIRECTA_BLOQUE
#define BP_DIRECTA_BLOQUE(a, b, ty, um, d) bp_directa_bloque_avx2(a, b, ty, um, d)
#elif KRIPTA_NEON
#include "sistema/kripta_neon_wasm.h"
#undef BP_FILAS_FIJAR
#define BP_FILAS_FIJAR(x) __asm__("" : "+" KRIPTA_REG_V(x))
#undef BP_MAS4
#define BP_MAS4(s, p, w) ((s) = (bp_v4f)vfmaq_n_f32((float32x4_t)(s), (float32x4_t)(p), (w)))
#undef BP_CURVAS_FILA
#undef BP_CAL_FILA
#define BP_CURVAS_FILA (BP_SUMA4_ORDEN == 1) /* el orden de clang en arm64 */
#define BP_CAL_FILA bp_cal_fila_neon
static void bp_cal_fila_neon(const float *restrict lut, const float m[3][3], const float *restrict t, const uint8_t *restrict p, size_t n,
                             float *restrict o) {
    const float32x4_t c0 = {m[0][0], m[1][0], m[2][0], 0.0f}, c1 = {m[0][1], m[1][1], m[2][1], 0.0f},
                      c2 = {m[0][2], m[1][2], m[2][2], 0.0f};
    for (size_t i = 0; i < n; i++, p += 3, o += 4) {
        float32x4_t a = vmulq_n_f32(c0, lut[p[0]]), b = vmulq_n_f32(c1, lut[256 + p[1]]), c = vmulq_n_f32(c2, lut[512 + p[2]]);
        BP_FILAS_FIJAR(a); /* cada producto y cada suma, redondeados y en este orden */
        BP_FILAS_FIJAR(b);
        BP_FILAS_FIJAR(c);
        a = vaddq_f32(a, b);
        BP_FILAS_FIJAR(a);
        a = vaddq_f32(a, c);
        BP_FILAS_FIJAR(a);
        a = vmulq_n_f32(vminq_f32(vmaxq_f32(a, vdupq_n_f32(0.0f)), vdupq_n_f32(1.0f)), (float)BP_CAL_TRAMOS);
        const int32x4_t k = vcvtq_s32_f32(a);
        const float32x4_t f = vsubq_f32(a, vcvtq_f32_s32(k)); /* exacta */
        const float32x4_t rg = vcombine_f32(vld1_f32(t + vgetq_lane_s32(k, 0)), vld1_f32(t + vgetq_lane_s32(k, 1)));
        const float32x4_t ba = vcombine_f32(vld1_f32(t + vgetq_lane_s32(k, 2)), vdup_n_f32(1.0f));
        const float32x4_t desde = vuzp1q_f32(rg, ba);
        float32x4_t salto = vsubq_f32(vuzp2q_f32(rg, ba), desde);
        BP_FILAS_FIJAR(salto);
        vst1q_f32(o, vfmaq_f32(desde, salto, f));
    }
}
static inline uint16x8_t bp_bits_ocho_neon(const uint8_t *p, const bp_bits_ocho *o) {
    const uint16x8_t junto = vreinterpretq_u16_u8(vqtbl1q_u8(vld1q_u8(p + o->b0), vld1q_u8(o->byte)));
    const uint16x8_t t = vandq_u16(vmulq_u16(junto, vld1q_u16(o->por)), vld1q_u16(o->vale));
    if (vmaxvq_u32(vreinterpretq_u32_u16(t)) == 0) return t; /* el papel */
    const uint16x8_t primero = vreinterpretq_u16_s16(vshrq_n_s16(vreinterpretq_s16_u16(t), 15)), ultimo = vtstq_u16(t, vld1q_u16(o->ultimo));
    const uint16x8_t sobra = vaddq_u16(vandq_u16(primero, vld1q_u16(o->falta0)), vandq_u16(ultimo, vld1q_u16(o->falta1)));
    return vsubq_u16(vshlq_n_u16(vpaddlq_u8(vcntq_u8(vreinterpretq_u8_u16(t))), 8), sobra);
}
static void bp_bits_pesan_neon(const uint8_t *p, const bp_bits_ocho *o, int n, int partes, uint16_t *restrict h) {
    for (int i = 0; i < n; i++, o += partes, h += 8) {
        uint16x8_t v = bp_bits_ocho_neon(p, o);
        if (partes == 2) v = vpaddq_u16(v, bp_bits_ocho_neon(p, o + 1));
        vst1q_u16(h, v);
    }
}
#undef BP_BITS_VECTOR
#define BP_BITS_VECTOR true
#undef BP_BITS_PESAN
#define BP_BITS_PESAN(p, o, n, partes, h) bp_bits_pesan_neon(p, o, n, partes, h)
static inline bool bp_directa_bloque_neon(const float *a, const float *b, float ty, float um, uint8_t *d) {
    const float32x4_t t = vdupq_n_f32(ty), medio = vdupq_n_f32(0.5f), escala = vdupq_n_f32(255.0f), u = vdupq_n_f32(um);
    uint32x4_t cerca = vdupq_n_u32(0), z[8];
    for (int j = 0; j < 8; j++) {
        const float32x4_t p = vld1q_f32(a + 4 * j);
        const float32x4_t v = vfmaq_f32(p, t, vsubq_f32(vld1q_f32(b + 4 * j), p));
        const float32x4_t e = vfmaq_f32(medio, v, escala); /* como bp_conv_2px: la conversión satura */
        cerca = vorrq_u32(cerca, vcleq_f32(vabdq_f32(e, vrndnq_f32(e)), u));
        z[j] = vcvtq_u32_f32(e);
    }
    vst1q_u8(d, vqmovn_high_u16(vqmovn_u16(vqmovn_high_u32(vqmovn_u32(z[0]), z[1])), vqmovn_high_u32(vqmovn_u32(z[2]), z[3])));
    vst1q_u8(d + 16, vqmovn_high_u16(vqmovn_u16(vqmovn_high_u32(vqmovn_u32(z[4]), z[5])), vqmovn_high_u32(vqmovn_u32(z[6]), z[7])));
    return vmaxvq_u32(cerca) != 0;
}
#undef BP_DIRECTA_VECTOR
#define BP_DIRECTA_VECTOR true
#undef BP_DIRECTA_BLOQUE
#define BP_DIRECTA_BLOQUE(a, b, ty, um, d) bp_directa_bloque_neon(a, b, ty, um, d)
#endif

#if defined(KRIPTA_K40) && KRIPTA_NEON && !defined(__AVX2__)
#define BP_K40_SUMAR bp_k40_sum_rgb_neon
/* K40: suma exacta de los canales de n>=16 pixeles RGB8 contiguos en p[0 .. 3n).
 *  - Cada bloque de 16 px: LD3 + un UADALP por canal (u8 -> pares en u16); cada
 *    carril u16 recibe <= 2*255 = 510 por bloque.
 *  - Resto r = n & 15 (si r>0): se recarga el bloque [n-16, n) (siempre dentro del
 *    intervalo, pues n>=16) y se anulan con mascara exacta sus 16-r primeros
 *    carriles, ya sumados. Sin cola escalar ni salto dependiente de r.
 *  - Los acumuladores u16 se vacian a u64 (UADDLV) como mucho cada
 *    BP_K40_CHUNK_BLOCKS bloques completos + 1 bloque de resto: sin desbordamiento
 *    para cualquier n (limite general, no ligado a ningun ancho concreto). */
#define BP_K40_CHUNK_BLOCKS ((int)(65535 / (2 * 255)) - 1)
_Static_assert((BP_K40_CHUNK_BLOCKS + 1) * 2 * 255 <= 65535,
               "K40: acumuladores u16 desbordarian");
static inline void bp_k40_sum_rgb_neon(const uint8_t * restrict p, int n,
                                       uint64_t *out_r, uint64_t *out_g,
                                       uint64_t *out_b) {
    /* tail_mask[r + i] == 0xFF  <=>  i >= 16 - r  (carril aun no sumado) */
    static const uint8_t tail_mask[32] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
    };
    int nblk = n >> 4;
    const int rem = n & 15;
    const uint8_t * restrict q = p;
    uint64_t sr = 0, sg = 0, sb = 0;
    for (;;) {
        int nb = nblk < BP_K40_CHUNK_BLOCKS ? nblk : BP_K40_CHUNK_BLOCKS;
        nblk -= nb;
        /* Dos juegos de acumuladores para dos cadenas de dependencia
         * independientes; su suma tampoco desborda (<= 128 bloques en total). */
        uint16x8_t r0 = vdupq_n_u16(0), g0 = r0, b0 = r0;
        uint16x8_t r1 = r0, g1 = r0, b1 = r0;
        for (; nb >= 2; nb -= 2, q += 96) {
            uint8x16x3_t x = vld3q_u8(q);
            uint8x16x3_t y = vld3q_u8(q + 48);
            r0 = vpadalq_u8(r0, x.val[0]);
            g0 = vpadalq_u8(g0, x.val[1]);
            b0 = vpadalq_u8(b0, x.val[2]);
            r1 = vpadalq_u8(r1, y.val[0]);
            g1 = vpadalq_u8(g1, y.val[1]);
            b1 = vpadalq_u8(b1, y.val[2]);
        }
        if (nb) {
            uint8x16x3_t x = vld3q_u8(q);
            q += 48;
            r0 = vpadalq_u8(r0, x.val[0]);
            g0 = vpadalq_u8(g0, x.val[1]);
            b0 = vpadalq_u8(b0, x.val[2]);
        }
        if (nblk == 0) {
            if (rem) {
                const uint8x16_t m = vld1q_u8(tail_mask + rem);
                uint8x16x3_t t = vld3q_u8(p + (size_t)(n - 16) * 3u);
                r1 = vpadalq_u8(r1, vandq_u8(t.val[0], m));
                g1 = vpadalq_u8(g1, vandq_u8(t.val[1], m));
                b1 = vpadalq_u8(b1, vandq_u8(t.val[2], m));
            }
            sr += vaddlvq_u16(vaddq_u16(r0, r1));
            sg += vaddlvq_u16(vaddq_u16(g0, g1));
            sb += vaddlvq_u16(vaddq_u16(b0, b1));
            break;
        }
        sr += vaddlvq_u16(vaddq_u16(r0, r1));
        sg += vaddlvq_u16(vaddq_u16(g0, g1));
        sb += vaddlvq_u16(vaddq_u16(b0, b1));
    }
    *out_r += sr;
    *out_g += sg;
    *out_b += sb;
}
#elif defined(__x86_64__)
#define BP_K40_SUMAR bp_k40_sum_rgb_x86
static inline __m128i bp_k40_lee(const uint8_t *p, int t) { return _mm_loadu_si128((const __m128i *)(const void *)p + t); }
static inline uint64_t bp_k40_total(__m128i a) {
    return (uint64_t)_mm_cvtsi128_si64(a) + (uint64_t)_mm_cvtsi128_si64(_mm_unpackhi_epi64(a, a));
}
/* Suma en a[k] el canal k de los 16 píxeles RGB8 de v (3 vectores). m[r]: las posiciones j con j % 3 = r; las del canal k
 * en el vector t son las de r = (k + 2 * t) % 3. Cada canal se junta en un vector con máscaras disjuntas y psadbw lo suma. */
static inline __attribute__((always_inline)) void bp_k40_canales(__m128i a[3], __m128i v0, __m128i v1, __m128i v2,
                                                                 const __m128i m[3]) {
#define BP_K40_CANAL(k) a[k] = _mm_add_epi64(a[k], _mm_sad_epu8(_mm_or_si128(_mm_or_si128( \
        _mm_and_si128(v0, m[k]), _mm_and_si128(v1, m[((k) + 2) % 3])), \
        _mm_and_si128(v2, m[((k) + 4) % 3])), _mm_setzero_si128()))
    BP_K40_CANAL(0);
    BP_K40_CANAL(1);
    BP_K40_CANAL(2);
#undef BP_K40_CANAL
}
/* Lo mismo que bp_k40_sum_rgb_neon con SSE2 (n >= 16). Los n % 16 del final, con los 16 últimos y los ya sumados a cero
 * (sin_sumar + 3 * r: solo los r últimos píxeles). */
static inline void bp_k40_sum_rgb_x86(const uint8_t * restrict p, int n, uint64_t *out_r, uint64_t *out_g, uint64_t *out_b) {
    static const uint8_t sin_sumar[96] = {
        [48] = 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
        255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
    const __m128i m0 = _mm_setr_epi8(-1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1, 0, 0, -1);
    const __m128i m[3] = {m0, _mm_slli_si128(m0, 1), _mm_slli_si128(m0, 2)};
    __m128i a[3] = {_mm_setzero_si128(), _mm_setzero_si128(), _mm_setzero_si128()};
    const uint8_t *q = p;
    for (int k = n >> 4; k > 0; k--, q += 48) bp_k40_canales(a, bp_k40_lee(q, 0), bp_k40_lee(q, 1), bp_k40_lee(q, 2), m);
    if (n & 15) {
        const uint8_t *t = sin_sumar + 3 * (n & 15);
        q = p + (size_t)(n - 16) * 3u;
        bp_k40_canales(a, _mm_and_si128(bp_k40_lee(q, 0), bp_k40_lee(t, 0)),
                       _mm_and_si128(bp_k40_lee(q, 1), bp_k40_lee(t, 1)),
                       _mm_and_si128(bp_k40_lee(q, 2), bp_k40_lee(t, 2)), m);
    }
    *out_r += bp_k40_total(a[0]);
    *out_g += bp_k40_total(a[1]);
    *out_b += bp_k40_total(a[2]);
}
#endif

static inline void bp_accum_span_rgb(const uint8_t * restrict row_ptr, int sx0, int sx1,
                                       uint64_t * restrict dst_acc, bp_cs_type cs,
                                       const uint8_t * restrict palette, kripta_cmyk8 *cmyk) {
    int n = sx1 - sx0;
    uint64_t sr64 = 0, sg64 = 0, sb64 = 0;

    if (cs == BP_CS_RGB) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0 * 3u;
        int sx = 0;
#if defined(BP_K40_SUMAR)
        if (n >= 16) {
            BP_K40_SUMAR(p, n, &sr64, &sg64, &sb64);
            sx = n; /* la cola escalar de abajo queda vacia */
        }
#endif
        if (n - sx <= 16000000) {
            uint32_t sr = 0, sg = 0, sb = 0;
            for (; sx < n; sx++, p += 3) {
                sr += p[0];
                sg += p[1];
                sb += p[2];
            }
            sr64 += sr; sg64 += sg; sb64 += sb;
        } else {
            for (; sx < n; sx++, p += 3) {
                sr64 += p[0];
                sg64 += p[1];
                sb64 += p[2];
            }
        }
    } else if (cs == BP_CS_GRAY) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0;
        if (n <= 16000000) {
            uint32_t sr = 0;
            for (int sx = 0; sx < n; sx++) sr += p[sx];
            sr64 = sg64 = sb64 = sr;
        } else {
            for (int sx = 0; sx < n; sx++) sr64 += p[sx];
            sg64 = sb64 = sr64;
        }
    } else if (cs == BP_CS_CMYK) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0 * 4u;
        for (int sx = 0; sx < n; sx++, p += 4) {
            const uint32_t rgb = kripta_cmyk8_rgb(cmyk, p);
            sr64 += rgb & 255u;
            sg64 += rgb >> 8 & 255u;
            sb64 += rgb >> 16 & 255u;
        }
    } else if (cs == BP_CS_INDEXED) {
        const uint8_t * restrict p = row_ptr + (size_t)sx0;
        for (int sx = 0; sx < n; sx++) {
            const uint8_t *rgb = palette + (size_t)p[sx] * 3u;
            sr64 += rgb[0];
            sg64 += rgb[1];
            sb64 += rgb[2];
        }
    }

    dst_acc[0] += sr64;
    dst_acc[1] += sg64;
    dst_acc[2] += sb64;
    dst_acc[3] += (uint64_t)n;
}

/* El color de una muestra de la imagen info, de sus componentes calibradas a RGB. */
static inline void bp_imagen_cal(const bp_image_info *info, float *r, float *g, float *b) {
    float c[3] = {*r, *g, *b};
    if (info->cal_tabla) kripta_cal_tabla_rgb(info->cal_tabla, c);
    else kripta_cal_rgb(&info->cal, c);
    *r = c[0];
    *g = c[1];
    *b = c[2];
}

/* Compone una fila de celdas {r, g, b, peso}: el color es la suma entre el peso. Con cob > 0, el peso por cob es la
 * parte del píxel que cubre la imagen (menos de 1 en sus bordes) y multiplica al alfa; con 0, el píxel es entero. */
static inline void bp_componer_celdas(bp_surface *surf, int sy, int dx0, int dst_w,
                                      const uint64_t * restrict row_acc,
                                      const bp_image_info *info, float alpha,
                                      bp_blend_mode bm, bool apply_decode, double cob) {
    int base = sy * surf->w + dx0;
    for (int dx = 0; dx < dst_w; dx++) {
        const uint64_t *cell = row_acc + (size_t)dx * 4u;
        uint64_t cnt = cell[3];
        if (cnt == 0) continue;
        /* Los pesos van redondeados: a menos de un cuarto de nivel de 8 bits del píxel entero, es entero. */
        float cubierto = (float)((double)cnt * cob);
        float a = (cob > 0.0 && cubierto < 0.999f) ? alpha * cubierto : alpha;

        float inv = 1.0f / ((float)cnt * 255.0f);
        float r = (float)cell[0] * inv;
        float g = (float)cell[1] * inv;
        float b = (float)cell[2] * inv;

        if (apply_decode) {
            if (info->cs_type == BP_CS_GRAY) {
                float v = (float)(info->dmin[0] + (double)r * (info->dmax[0] - info->dmin[0]));
                r = g = b = bp_clampf(v, 0.0f, 1.0f);
            } else {
                r = bp_clampf((float)(info->dmin[0] + (double)r * (info->dmax[0] - info->dmin[0])), 0.0f, 1.0f);
                g = bp_clampf((float)(info->dmin[1] + (double)g * (info->dmax[1] - info->dmin[1])), 0.0f, 1.0f);
                b = bp_clampf((float)(info->dmin[2] + (double)b * (info->dmax[2] - info->dmin[2])), 0.0f, 1.0f);
            }
        }
        if (info->cal.hay) bp_imagen_cal(info, &r, &g, &b); /* a la media de lo que cae en el píxel */

        if (surf->rgba8_direct && !surf->rgba) {
            uint8_t *d = surf->rgba8_direct + (size_t)(base + dx) * 4u;
            if (a >= 0.9999f && bm == BP_BM_NORMAL) {
                d[0] = bp_canal8(r);
                d[1] = bp_canal8(g);
                d[2] = bp_canal8(b);
                d[3] = 255u;
            } else {
                float inv_a = 1.0f - a;
                d[0] = bp_canal8(r * a + ((float)d[0] / 255.0f) * inv_a);
                d[1] = bp_canal8(g * a + ((float)d[1] / 255.0f) * inv_a);
                d[2] = bp_canal8(b * a + ((float)d[2] / 255.0f) * inv_a);
                d[3] = 255u;
            }
        } else {
            bp_composite_pixel(surf, base + dx, r, g, b, a, bm);
        }
    }
}

static inline void bp_composite_accum_row(bp_surface *surf, int sy, int dx0, int dst_w, const uint64_t *row_acc,
                                          const bp_image_info *info, float alpha, bp_blend_mode bm, bool apply_decode,
                                          double cob) {
    if (!info->capa) {
        bp_componer_celdas(surf, sy, dx0, dst_w, row_acc, info, alpha, bm, apply_decode, cob);
        return;
    }
    float px[4 * BP_CAPA_TROZO];
    for (int x = 0; x < dst_w; x += BP_CAPA_TROZO) {
        const int n = dst_w - x < BP_CAPA_TROZO ? dst_w - x : BP_CAPA_TROZO, corta = bp_capa_corta(info->capa->clip + sy * surf->w + dx0 + x, n);
        if (corta == 0) continue;
        bool directo = corta == 2 && alpha >= 0.9999f && bm == BP_BM_NORMAL && bp_capa_sobra(info->capa, surf);
        for (int k = 0; directo && cob > 0.0 && k < n; k++) {
            const uint64_t cnt = row_acc[(size_t)(x + k) * 4u + 3u];
            directo = cnt == 0 || !((float)((double)cnt * cob) < 0.999f); /* como en bp_componer_celdas */
        }
        if (directo) {
            bp_componer_celdas(surf, sy, dx0 + x, n, row_acc + (size_t)x * 4u, info, alpha, bm, apply_decode, cob);
            continue;
        }
        bp_surface trozo = {n, 1, px, false, NULL, 0.0f};
        memset(px, 0, (size_t)n * 4u * sizeof(float));
        bp_componer_celdas(&trozo, 0, 0, n, row_acc + (size_t)x * 4u, info, alpha, bm, apply_decode, cob);
        bp_capa_componer(surf, sy * surf->w + dx0 + x, n, px, info->capa);
    }
}

/* Los píxeles de una imagen que se pinta de uno en uno, en orden: a la superficie o, si lleva capa, por trozos. */
typedef struct bp_pincel {
    bp_surface *surf;
    const bp_capa *capa;
    int i, n; /* el trozo de la capa: n píxeles desde el i de surf */
    int limpios; /* los primeros de px que están a cero o pintados */
    float px[4 * BP_CAPA_TROZO];
} bp_pincel;

static inline void bp_pincel_iniciar(bp_pincel *p, bp_surface *surf, const bp_image_info *info) {
    p->surf = surf;
    p->capa = info->capa;
    p->i = p->n = p->limpios = 0;
}

static void bp_pincel_vaciar(bp_pincel *p) {
    if (p->n > 0) bp_capa_componer(p->surf, p->i, p->n, p->px, p->capa);
    p->n = 0;
}

static inline void bp_pincel_pixel(bp_pincel *p, int i, float r, float g, float b, float a, bp_blend_mode bm) {
    if (!p->capa) {
        bp_composite_pixel(p->surf, i, r, g, b, a, bm);
        return;
    }
    if (p->n == 0 || i - p->i >= BP_CAPA_TROZO) {
        bp_pincel_vaciar(p);
        p->i = i;
        p->limpios = 0;
    }
    /* a cero, solo lo que se va a componer: una imagen estrecha estrena trozo en cada fila */
    const int n = i - p->i + 1;
    if (n > p->limpios) {
        const int hasta = n + 31 < BP_CAPA_TROZO ? n + 31 : BP_CAPA_TROZO;
        memset(p->px + (size_t)p->limpios * 4u, 0, (size_t)(hasta - p->limpios) * 4u * sizeof(float));
        p->limpios = hasta;
    }
    p->n = n;
    bp_surface trozo = {BP_CAPA_TROZO, 1, p->px, false, NULL, 0.0f};
    bp_composite_pixel(&trozo, i - p->i, r, g, b, a, bm);
}

/* Reparto por área */

/* Bits del peso de una fila o columna entera de la imagen en la media por área (menos si las sumas no cabrían). */
#define BP_REPARTO_BITS 15

/* Lo que cae en una columna de celdas: las columnas enteras [s, e) de la imagen y las partidas con la celda anterior
 * y con la siguiente (-1 si no hay), cada una con la parte de su peso que toca aquí. */
typedef struct bp_reparto_col {
    int s, e;
    int izq, der;
    uint32_t peso_izq, peso_der;
} bp_reparto_col;

/* Cómo se reparte una imagen alineada con los ejes entre los píxeles (celdas). Si está reducida en los dos ejes, cada
 * fila y cada columna pesa 1 << bits y se divide entre las dos celdas que pisa según lo que cae en cada una: la celda
 * recibe la media por área exacta. Si no, bits = 0 y cada una va entera a la celda de su centro. */
typedef struct bp_reparto {
    int bits;
    double cob;              /* píxeles que cubre una unidad de peso; 0 con bits = 0 */
    bp_mat ctm;
    int64_t img_h;
    int dy0;
    bp_reparto_col *cols;    /* una por celda */
    int sumas;               /* las sumas {r, g, b, peso} de una fila: una por celda o, estrecha, una por columna */
    bool estrecha;           /* bp_reparto_estrechar */
    uint64_t *celdas;        /* estrecha, sitio para una fila de celdas */
} bp_reparto;

/* Celda en la que empieza la muestra i de n, que ocupa de trans + escala * i / n a trans + escala * (i + 1) / n (a lo
 * sumo un píxel), y en *sig la parte de su peso `uno` que cae en la celda siguiente. */
static inline int bp_reparto_muestra(double escala, double trans, int64_t n, int64_t i, uint32_t uno, uint32_t *sig) {
    double a = escala * ((double)i / (double)n) + trans;
    double b = escala * ((double)(i + 1) / (double)n) + trans;
    if (a > b) {
        double t = a;
        a = b;
        b = t;
    }
    double c = floor(a), corte = c + 1.0;
    *sig = 0;
    if (b > corte) {
        uint32_t p = (uint32_t)((b - corte) / (b - a) * (double)uno + 0.5);
        if (p >= uno) return bp_ent(corte);
        *sig = p;
    }
    return bp_ent(c);
}

/* Celda (relativa a dy0) de la fila r y, en *sig, el peso que va a la siguiente. Fuera de línea: todas las rutas y
 * todos los hilos reparten cada fila con las mismas operaciones. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static int bp_reparto_fila(const bp_reparto *rp, int64_t r, uint32_t *sig) {
    const bp_mat *m = &rp->ctm;
    if (rp->bits > 0) return bp_reparto_muestra(-m->d, m->d + m->f, rp->img_h, r, 1u << rp->bits, sig) - rp->dy0;
    double v = 1.0 - ((double)r + 0.5) / (double)rp->img_h;
    *sig = 0;
    return bp_ent(floor(m->d * v + m->f)) - rp->dy0;
}

/* Prepara el reparto de la imagen (alineada con los ejes) entre dst_w celdas desde (dx0, dy0). false: sin memoria. */
static bool bp_reparto_iniciar(bp_reparto *rp, const bp_image_info *info, bp_mat ctm, int dx0, int dy0, int dst_w) {
    const int64_t w = info->img_w, h = info->img_h;
    memset(rp, 0, sizeof(*rp));
    dx0 += info->en_x;
    dy0 += info->en_y;
    rp->ctm = ctm;
    rp->img_h = h;
    rp->dy0 = dy0;
    rp->sumas = dst_w;
    rp->cols = (bp_reparto_col *)malloc((size_t)dst_w * sizeof(bp_reparto_col));
    if (!rp->cols) return false;
    for (int dx = 0; dx < dst_w; dx++) rp->cols[dx] = (bp_reparto_col){0, 0, -1, -1, 0, 0};

    if (fabs(ctm.a) <= (double)w && fabs(ctm.d) <= (double)h) {
        /* La suma de una celda, a lo sumo 255 por sus muestras por 4^bits, cabe en 64 bits. */
        double nx = fmin((double)w, (double)w / fabs(ctm.a) + 2.0), ny = fmin((double)h, (double)h / fabs(ctm.d) + 2.0);
        rp->bits = BP_REPARTO_BITS;
        while (rp->bits > 1 && 255.0 * nx * ny * ldexp(1.0, 2 * rp->bits) >= 9e18) rp->bits--;
        const uint32_t uno = 1u << rp->bits;
        rp->cob = fabs(ctm.a) / (double)w * (fabs(ctm.d) / (double)h) / ((double)uno * (double)uno);
        for (int64_t col = 0; col < w; col++) {
            uint32_t sig;
            int dx = bp_reparto_muestra(ctm.a, ctm.e, w, col, uno, &sig) - dx0;
            if (sig) {
                if (dx >= 0 && dx < dst_w) {
                    rp->cols[dx].der = (int)col;
                    rp->cols[dx].peso_der = uno - sig;
                }
                if (dx + 1 >= 0 && dx + 1 < dst_w) {
                    rp->cols[dx + 1].izq = (int)col;
                    rp->cols[dx + 1].peso_izq = sig;
                }
            } else if (dx >= 0 && dx < dst_w) {
                if (rp->cols[dx].s >= rp->cols[dx].e) rp->cols[dx].s = (int)col;
                rp->cols[dx].e = (int)col + 1;
            }
        }
        return true;
    }

    int *s = (int *)malloc((size_t)dst_w * 2u * sizeof(int));
    if (!s) return false;
    bp_compute_axis_spans(w, ctm.a, ctm.e, dx0, dst_w, s, s + dst_w);
    for (int dx = 0; dx < dst_w; dx++) {
        rp->cols[dx].s = s[dx];
        rp->cols[dx].e = s[dst_w + dx];
    }
    free(s);
    return true;
}

/* Suma cada una de las n primeras columnas de la fila en su {r, g, b, cuántas}. */
static void bp_sumar_columnas(const uint8_t *fila, int n, const bp_image_info *info, uint64_t *sumas) {
    kripta_cmyk8 cmyk = {.perfil = info->cal.tintas};
    for (int c = 0; c < n; c++) bp_accum_span_rgb(fila, c, c + 1, sumas + (size_t)c * 4u, info->cs_type, info->palette, &cmyk);
}

/* Con menos columnas que celdas, las filas de la imagen se suman por columnas, y a las celdas pasa solo la suma: son enteros
 * y sale lo mismo, pero una imagen de tres columnas y millones de filas no recorre la página en cada una. */
static bool bp_reparto_estrechar(bp_reparto *rp, int64_t img_w, int dst_w) {
    if (img_w >= dst_w) return true;
    rp->celdas = (uint64_t *)malloc((size_t)dst_w * 4u * sizeof(uint64_t));
    if (!rp->celdas) return false;
    rp->estrecha = true;
    rp->sumas = (int)img_w;
    return true;
}

static void bp_reparto_soltar(bp_reparto *rp) {
    free(rp->cols);
    free(rp->celdas);
    rp->cols = NULL;
    rp->celdas = NULL;
}

/* Las celdas de una fila de salida, de sus sumas. De un hilo a la vez. */
static const uint64_t *bp_reparto_celdas(const bp_reparto *rp, const uint64_t *sumas, int dst_w) {
    if (!rp->estrecha) return sumas;
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        uint64_t *d = rp->celdas + (size_t)dx * 4u;
        for (int k = 0; k < 4; k++) {
            uint64_t t = 0;
            for (int i = c->s; i < c->e; i++) t += sumas[(size_t)i * 4u + (size_t)k];
            t <<= rp->bits;
            if (c->izq >= 0) t += sumas[(size_t)c->izq * 4u + (size_t)k] * c->peso_izq;
            if (c->der >= 0) t += sumas[(size_t)c->der * 4u + (size_t)k] * c->peso_der;
            d[k] = t;
        }
    }
    return rp->celdas;
}

/* Suma la fila de la imagen en sus celdas {r, g, b, peso}, con el peso horizontal de cada columna; estrecha, por columnas. */
static void bp_reparto_sumar(const bp_reparto *rp, const uint8_t *fila, int dst_w, const bp_image_info *info,
                             uint64_t * restrict celdas) {
    if (rp->estrecha) {
        bp_sumar_columnas(fila, rp->sumas, info, celdas);
        return;
    }
    kripta_cmyk8 cmyk = {.perfil = info->cal.tintas};
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        uint64_t t[4] = {0, 0, 0, 0}, borde[4] = {0, 0, 0, 0}, *d = celdas + (size_t)dx * 4u;
        if (c->s < c->e) bp_accum_span_rgb(fila, c->s, c->e, t, info->cs_type, info->palette, &cmyk);
        for (int k = 0; k < 4; k++) t[k] <<= rp->bits;
        if (c->izq >= 0) {
            bp_accum_span_rgb(fila, c->izq, c->izq + 1, borde, info->cs_type, info->palette, &cmyk);
            for (int k = 0; k < 4; k++) t[k] += borde[k] * c->peso_izq;
        }
        if (c->der >= 0) {
            memset(borde, 0, sizeof(borde));
            bp_accum_span_rgb(fila, c->der, c->der + 1, borde, info->cs_type, info->palette, &cmyk);
            for (int k = 0; k < 4; k++) t[k] += borde[k] * c->peso_der;
        }
        for (int k = 0; k < 4; k++) d[k] += t[k];
    }
}

/* Las celdas de salida (visibles) de la fila r en el orden en que las recorre la imagen, con su peso; devuelve cuántas
 * (0, 1 o 2). Así una fila de salida no se vuelve a tocar después de pasar a otra. */
static int bp_reparto_filas(const bp_reparto *rp, int64_t r, int dst_h, int dy[2], uint32_t peso[2]) {
    uint32_t sig;
    const int c = bp_reparto_fila(rp, r, &sig);
    const int primera = rp->ctm.d > 0.0;   /* la imagen baja: antes la celda siguiente */
    int n = 0;
    for (int k = 0; k < 2; k++) {
        const int siguiente = k ^ primera;
        const uint32_t p = siguiente ? sig : (1u << rp->bits) - sig;
        if (p == 0 || c + siguiente < 0 || c + siguiente >= dst_h) continue;
        dy[n] = c + siguiente;
        peso[n++] = p;
    }
    return n;
}

static void bp_reparto_acumular(uint64_t * restrict acc, const uint64_t * restrict fila, size_t n, uint32_t peso) {
    for (size_t i = 0; i < n; i++) acc[i] += fila[i] * peso;
}

/* La imagen girada un cuarto y sin ampliar: cada fila es una columna de celdas, y las que caen en la misma se suman antes de
 * pasar a accum; por celdas o, si tiene menos columnas, por columnas. */
typedef struct bp_girada {
    const bp_image_info *info;
    const int *s, *e;        /* de cada celda, sus columnas */
    int dst_w, dst_h, sumas;
    uint64_t *accum;
    pthread_mutex_t *mu;     /* 64, por filas de celdas; NULL con un hilo */
} bp_girada;

static void bp_girada_volcar(const bp_girada *g, int dx, uint64_t *sumas) {
    for (int dy = 0; dy < g->dst_h; dy++) {
        if (g->s[dy] >= g->e[dy]) continue;
        uint64_t t[4] = {0, 0, 0, 0};
        if (g->sumas < g->dst_h) {
            for (int i = g->s[dy]; i < g->e[dy]; i++)
                for (int k = 0; k < 4; k++) t[k] += sumas[(size_t)i * 4u + (size_t)k];
        } else {
            memcpy(t, sumas + (size_t)dy * 4u, sizeof(t));
        }
        if (g->mu) pthread_mutex_lock(&g->mu[dy & 63]);
        uint64_t *d = g->accum + ((size_t)dy * (size_t)g->dst_w + (size_t)dx) * 4u;
        for (int k = 0; k < 4; k++) d[k] += t[k];
        if (g->mu) pthread_mutex_unlock(&g->mu[dy & 63]);
    }
    memset(sumas, 0, (size_t)g->sumas * 4u * sizeof(uint64_t));
}

/* La fila de la columna de celdas px; en *cur, la que hay en sumas (-1, ninguna). */
static void bp_girada_fila(const bp_girada *g, double px, const uint8_t *fila, int *cur, uint64_t *sumas) {
    if (!(px >= 0.0 && px < (double)g->dst_w)) return;
    const int dx = (int)px;
    if (*cur != dx) {
        if (*cur >= 0) bp_girada_volcar(g, *cur, sumas);
        *cur = dx;
    }
    if (g->sumas < g->dst_h) {
        bp_sumar_columnas(fila, g->sumas, g->info, sumas);
        return;
    }
    kripta_cmyk8 cmyk = {.perfil = g->info->cal.tintas};
    for (int dy = 0; dy < g->dst_h; dy++)
        if (g->s[dy] < g->e[dy])
            bp_accum_span_rgb(fila, g->s[dy], g->e[dy], sumas + (size_t)dy * 4u, g->info->cs_type, g->info->palette, &cmyk);
}

/* Parallel Flate Giant-Image Fast Path */

/* La imagen va alineada con los ejes, o girada 90 grados (sus filas, en vertical). */
#define BP_CTM_ALINEADA(m) (fabs((m).b) < 1e-6 && fabs((m).c) < 1e-6 && fabs((m).a) > 1e-9 && fabs((m).d) > 1e-9)
#define BP_CTM_TRASPUESTA(m) (fabs((m).a) < 1e-6 && fabs((m).d) < 1e-6 && fabs((m).b) > 1e-9 && fabs((m).c) > 1e-9)

/* Imágenes enormes ampliadas, por filas */

/* Cada muestra de una imagen enorme va a la celda donde cae. Ampliada, hay celdas donde no cae ninguna, y hay que ir al
 * revés: de cada celda a sus muestras. Las filas siguen llegando de una en una y en cualquier orden, sin guardar la imagen,
 * y las sumas son de enteros: sale lo mismo con un hilo que con ocho, y con recorte que sin él.
 *  - Alineada o girada un cuarto, con la fila de más de un píxel: cada línea de celdas (una fila; girada, una columna)
 *    toma la fila de la imagen de su centro o, suave, las dos vecinas, cada una con su peso. A lo largo de la línea, la
 *    media de las muestras que caen en la celda o, si también está ampliada, igual que entre filas.
 *  - Oblicua, con muestras a más de medio píxel: cada muestra se parte en puntos a medio píxel como mucho, y así en todo
 *    píxel cae alguno. Si en el otro eje sobran, se suman antes en bloques: cuentan todas, y los puntos van con el tamaño
 *    de lo que se pinta. */
enum { BP_AMP_NO = 0, BP_AMP_ALINEADA, BP_AMP_TRASPUESTA, BP_AMP_OBLICUA };
#define BP_AMP_UNO 256          /* el peso de una fila o columna entera */
#define BP_AMP_SUAVE 2.0        /* desde esta ampliación, cada muestra es un rectángulo plano: como MuPDF; PDFium, algo después */
#define BP_AMP_DENSA 8.0        /* bloques de filas (o de columnas) por píxel si en el otro eje hay que partir las muestras... */
#define BP_AMP_BLOQUES 16.0     /* ...y, si la imagen es más fina que eso, en toda ella */
#define BP_AMP_PUNTOS 64.0      /* los puntos por píxel que se admiten para que el sesgo no se note */

typedef struct bp_ampliada {
    int modo;
    const bp_image_info *info;
    bp_mat ctm, inv;
    float alpha;
    bp_blend_mode bm;
    bool apply_decode, fallo;
    bp_surface *surf;
    int dx0, dy0, dst_w, dst_h;
    uint64_t *accum;            /* todas las celdas; alineada no hace falta */
    pthread_mutex_t mu[64];     /* por filas de celdas */
    int n;                      /* líneas; oblicua, bloques de filas que se ven */
    int largo;                  /* celdas de cada línea; oblicua, los bloques de columnas que caben en tmp */
    uint64_t **pend;            /* lo que espera más filas: una línea alineada o un bloque */
    int *hecho;                 /* el peso, o las filas, que ya tiene */
    bool *pintadas;             /* bp_fila_sin_pintar */
    /* alineada y traspuesta */
    int64_t *fila;              /* de cada línea, en el orden de la imagen, su primera fila... */
    int *sig;                   /* ...y lo que pesa la siguiente */
    int *cols;                  /* de cada celda, [s, e) y, si es suave, lo que pesa la columna s + 1 */
    /* oblicua */
    int64_t ka, kc;             /* partes de cada columna y de cada fila */
    int64_t junta_c, junta_f;   /* columnas y filas de cada bloque: 1, o su parte es 1 */
    int64_t nb;                 /* bloques de columnas de la imagen */
    int64_t f0;                 /* el primer bloque de filas que se ve */
    double s0, s1;              /* filas de la imagen que se ven */
} bp_ampliada;

/* Una fila de la superficie se compone una vez, aunque la imagen se quede a medias con varios hilos y se repita en serie:
 * true la primera vez que se pide la fila dy. */
static inline bool bp_fila_sin_pintar(bool *pintadas, int dy) {
    if (pintadas[dy]) return false;
    pintadas[dy] = true;
    return true;
}

static void bp_ampliada_soltar(bp_ampliada *A) {
    if (A->modo == BP_AMP_NO) return;
    for (int i = 0; A->pend && i < A->n; i++) free(A->pend[i]);
    free(A->pend);
    free(A->hecho);
    free(A->fila);
    free(A->sig);
    free(A->cols);
    free(A->accum);
    for (int i = 0; i < 64; i++) pthread_mutex_destroy(&A->mu[i]);
    A->modo = BP_AMP_NO;
}

/* De la coordenada s (en muestras, de n) a la muestra primera y, si es suave, el peso de la siguiente. */
static inline int64_t bp_amp_muestra(double s, int64_t n, bool suave, int *sig) {
    *sig = 0;
    if (suave) s -= 0.5;
    if (!(s > 0.0)) return 0;
    if (s >= (double)(n - 1)) return n - 1;
    int64_t i = (int64_t)s;
    if (suave) *sig = (int)((s - (double)i) * BP_AMP_UNO + 0.5);
    if (*sig == BP_AMP_UNO) {
        *sig = 0;
        i++;
    }
    return i;
}

static bool bp_amp_lineas(bp_ampliada *A) {
    const bp_image_info *info = A->info;
    const bool tras = A->modo == BP_AMP_TRASPUESTA;
    const bp_mat m = A->ctm;
    const double ef = tras ? m.c : m.d, tf = tras ? m.e : m.f, ec = tras ? m.b : m.a, tc = tras ? m.f : m.e;
    const int o_lin = tras ? A->dx0 : A->dy0, o_cel = tras ? A->dy0 : A->dx0;
    const double w = (double)info->img_w, h = (double)info->img_h;
    const int n = A->n = tras ? A->dst_w : A->dst_h, largo = A->largo = tras ? A->dst_h : A->dst_w;
    const bool suave = info->cs_type != BP_CS_INDEXED && fmax(fabs(ef) / h, fabs(ec) / w) < BP_AMP_SUAVE;

    A->fila = (int64_t *)malloc((size_t)n * sizeof(int64_t));
    A->sig = (int *)malloc((size_t)n * sizeof(int));
    A->cols = (int *)malloc((size_t)largo * 3u * sizeof(int));
    int *se = (int *)malloc((size_t)largo * 2u * sizeof(int));
    if (tras) {
        A->accum = (uint64_t *)calloc((size_t)A->dst_w * (size_t)A->dst_h * 4u, sizeof(uint64_t));
    } else {
        A->pend = (uint64_t **)calloc((size_t)n, sizeof(uint64_t *));
        A->hecho = (int *)calloc((size_t)n, sizeof(int));
    }
    if (!A->fila || !A->sig || !A->cols || !se || (tras ? !A->accum : !A->pend || !A->hecho)) {
        free(se);
        return false;
    }
    for (int i = 0; i < n; i++) {
        const int k = ef < 0.0 ? i : n - 1 - i;
        const double v = ((double)(o_lin + k) + 0.5 - tf) / ef;
        A->fila[i] = bp_amp_muestra((1.0 - v) * h, info->img_h, suave, &A->sig[i]);
    }
    bp_compute_axis_spans(info->img_w, ec, tc, o_cel, largo, se, se + largo);
    for (int j = 0; j < largo; j++) {
        int *c = A->cols + 3 * j;
        c[0] = se[j];
        c[1] = se[largo + j];
        c[2] = 0;
        const double s = ((double)(o_cel + j) + 0.5 - tc) / ec * w;
        if (suave && fabs(ec) > w && s >= 0.0 && s < w) {
            c[0] = (int)bp_amp_muestra(s, info->img_w, true, &c[2]);
            c[1] = c[0] + 1;
        }
    }
    free(se);
    return true;
}

/* ancho, lo que mide una fila de la imagen, en píxeles, y alto, lo que mide ella en perpendicular. */
static bool bp_amp_puntos(bp_ampliada *A, double ancho, double alto) {
    const double w = (double)A->info->img_w, h = (double)A->info->img_h;
    const double diagonal = hypot((double)A->dst_w, (double)A->dst_h);
    A->accum = (uint64_t *)calloc((size_t)A->dst_w * (size_t)A->dst_h * 4u, sizeof(uint64_t));
    if (!A->accum) return false;
    /* Las filas que se ven, con un punto de margen: una parte de fila, y no una fila, que puede tener millones. */
    double s0 = h, s1 = 0.0;
    for (int i = 0; i < 4; i++) {
        double u, v;
        bp_mat_apply(A->inv, (double)A->dx0 + (i & 1 ? (double)A->dst_w : 0.0), (double)A->dy0 + (i & 2 ? (double)A->dst_h : 0.0), &u, &v);
        s0 = fmin(s0, (1.0 - v) * h);
        s1 = fmax(s1, (1.0 - v) * h);
    }

    const double jc = A->ka == 1 ? w / fmax(ancho * BP_AMP_DENSA, BP_AMP_BLOQUES) : 1.0;
    if (jc >= 2.0) A->junta_c = (int64_t)jc;
    A->nb = (A->info->img_w + A->junta_c - 1) / A->junta_c;
    /* De una línea se ve como mucho la diagonal, y de un bloque al siguiente hay más de un dieciseisavo de píxel, salvo que
     * toda la fila sean unos pocos. En tmp cabe el doble: las partes de una fila sesgada se corren, y así se suman menos veces. */
    const double ven = 2.0 * BP_AMP_DENSA * diagonal + 40.0;
    A->largo = (int)fmin((double)A->nb, 2.0 * ven);

    /* Con sesgo, de una línea a la siguiente la imagen se corre: que sea poco también a lo largo de su columna, partiendo
     * más las filas o juntando menos, mientras los puntos no sean demasiados. Se cuentan por píxel, y no los que caben en la
     * superficie, para que un trozo de la página salga como la página. */
    const double largo_col = hypot(A->ctm.c, A->ctm.d), puntos = (double)A->nb * (double)A->ka / fmax(ancho, 1.0);
    const double caben = BP_AMP_PUNTOS / puntos * fmax(alto, 1.0); /* líneas en toda la imagen */
    const double kc = fmin(fmin(ceil(2.0 * largo_col / h), floor(caben / h)), 1e12);
    if (kc > (double)A->kc) A->kc = (int64_t)kc;
    A->s0 = s0 - 2.0 / (double)A->kc;
    A->s1 = s1 + 2.0 / (double)A->kc;
    s0 = fmin(fmax(floor(A->s0), 0.0), h);
    s1 = fmin(fmax(ceil(A->s1), s0), h);
    if (A->kc == 1) {
        const double jf = h / fmin(fmax(largo_col * BP_AMP_DENSA, BP_AMP_BLOQUES), caben);
        if (jf >= 2.0) A->junta_f = (int64_t)jf;
    }
    A->f0 = (int64_t)s0 / A->junta_f;
    if (A->junta_f > 1) {
        A->n = (int)(((int64_t)s1 + A->junta_f - 1) / A->junta_f - A->f0);
        if (A->n < 0) A->n = 0;
        A->pend = (uint64_t **)calloc((size_t)A->n + 1u, sizeof(uint64_t *));
        A->hecho = (int *)calloc((size_t)A->n + 1u, sizeof(int));
        if (!A->pend || !A->hecho) return false;
    }
    return true;
}

/* Deja en A lo que hace falta para pintar por filas la imagen ampliada: 1; 0 si no lo está (A->modo, BP_AMP_NO) y -1 sin
 * memoria. */
static int bp_ampliada_iniciar(bp_ampliada *A, const bp_image_info *info, bp_mat ctm, float alpha, bp_blend_mode bm,
                               bp_surface *surf, int dx0, int dy0, int dst_w, int dst_h, bool *pintadas) {
    memset(A, 0, sizeof(*A));
    const double w = (double)info->img_w, h = (double)info->img_h;
    double ancho = 0.0, alto = 0.0;
    int modo = BP_AMP_NO;
    int64_t ka = 1, kc = 1;
    if (BP_CTM_ALINEADA(ctm)) {
        if (fabs(ctm.d) > h) modo = BP_AMP_ALINEADA;
    } else if (BP_CTM_TRASPUESTA(ctm)) {
        if (fabs(ctm.c) > h) modo = BP_AMP_TRASPUESTA;
    } else {
        /* El ancho de la imagen y su alto en perpendicular, en píxeles. */
        ancho = hypot(ctm.a, ctm.b);
        alto = ancho > 0.0 ? fabs(ctm.a * ctm.d - ctm.b * ctm.c) / ancho : 0.0;
        if ((ancho > 0.5 * w || alto > 0.5 * h) && ancho < 1e12 && alto < 1e12 && bp_mat_invert(ctm, &A->inv)) {
            modo = BP_AMP_OBLICUA;
            if (ancho > 0.5 * w) ka = (int64_t)ceil(2.0 * ancho / w);
            if (alto > 0.5 * h) kc = (int64_t)ceil(2.0 * alto / h);
        }
    }
    if (modo == BP_AMP_NO) return 0;
    A->modo = modo;
    A->info = info;
    A->ctm = ctm;
    A->alpha = alpha;
    A->bm = bm;
    A->apply_decode = !info->is_default_decode && (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY);
    A->surf = surf;
    A->pintadas = pintadas;
    A->dx0 = dx0;
    A->dy0 = dy0;
    A->dst_w = dst_w;
    A->dst_h = dst_h;
    A->ka = ka;
    A->kc = kc;
    A->junta_c = A->junta_f = 1;
    for (int i = 0; i < 64; i++) pthread_mutex_init(&A->mu[i], NULL);
    if (modo == BP_AMP_OBLICUA ? bp_amp_puntos(A, ancho, alto) : bp_amp_lineas(A)) return 1;
    bp_ampliada_soltar(A);
    return -1;
}

static void bp_amp_componer(const bp_ampliada *A, int dy, const uint64_t *celdas) {
    if (!bp_fila_sin_pintar(A->pintadas, dy)) return;
    bp_composite_accum_row(A->surf, A->dy0 + dy, A->dx0, A->dst_w, celdas, A->info, A->alpha, A->bm, A->apply_decode, 0.0);
}

/* Los puntos t de [*t0, *t1) que pueden caer en [0, largo) si t está en x0 + (t + 0,5) * paso. */
static inline void bp_amp_recorta(double x0, double paso, int largo, double *t0, double *t1) {
    if (fabs(paso) < 1e-12) {
        if (x0 < -1.0 || x0 > (double)largo + 1.0) *t1 = *t0;
        return;
    }
    const double p = -x0 / paso - 0.5, q = ((double)largo - x0) / paso - 0.5;
    *t0 = fmax(*t0, floor(fmin(p, q)) - 1.0);
    *t1 = fmin(*t1, ceil(fmax(p, q)) + 2.0);
}

/* Lo que se ve de la línea de la imagen de altura v: sus puntos [t0, t1), que salen de los bloques de columnas [c0, c1). */
typedef struct bp_amp_linea {
    double x0, y0;
    int64_t t0, t1, c0, c1;
} bp_amp_linea;

static bool bp_amp_ver(const bp_ampliada *A, double v, bp_amp_linea *l) {
    /* De un punto al siguiente: una parte de columna o un bloque de columnas. */
    const double paso = (double)A->junta_c / ((double)A->info->img_w * (double)A->ka);
    l->x0 = A->ctm.c * v + A->ctm.e;
    l->y0 = A->ctm.d * v + A->ctm.f;
    double t0 = 0.0, t1 = (double)(A->nb * A->ka);
    bp_amp_recorta(l->x0 - (double)A->dx0, A->ctm.a * paso, A->dst_w, &t0, &t1);
    bp_amp_recorta(l->y0 - (double)A->dy0, A->ctm.b * paso, A->dst_h, &t0, &t1);
    if (!(t0 < t1)) return false;
    l->t0 = (int64_t)t0;
    l->t1 = (int64_t)t1;
    l->c0 = l->t0 / A->ka;
    l->c1 = (l->t1 - 1) / A->ka + 1;
    if (l->c1 - l->c0 > A->largo) { /* no pasa: caben (bp_amp_puntos) */
        l->c1 = l->c0 + A->largo;
        l->t1 = l->c1 * A->ka;
    }
    return true;
}

/* El bloque de filas que un hilo está sumando en su tmp: a los demás les llega de una vez. */
typedef struct bp_amp_mano {
    int i;                   /* -1, ninguno */
    int filas, total;        /* las que lleva y las que tiene el bloque; 0 si no se ve */
    bp_amp_linea l;
} bp_amp_mano;
#define BP_AMP_MANO {-1, 0, 0, {0.0, 0.0, 0, 0, 0, 0}}

/* Añade las sumas de los bloques de columnas [c0, c1) de una fila. */
static void bp_amp_bloques(const bp_ampliada *A, const uint8_t *fila, int64_t c0, int64_t c1, uint64_t *tmp) {
    const bp_image_info *info = A->info;
    kripta_cmyk8 cmyk = {.perfil = info->cal.tintas};
    for (int64_t c = c0; c < c1; c++) {
        const int64_t a = c * A->junta_c, b = a + A->junta_c < info->img_w ? a + A->junta_c : info->img_w;
        bp_accum_span_rgb(fila, (int)a, (int)b, tmp + (size_t)(c - c0) * 4u, info->cs_type, info->palette, &cmyk);
    }
}

/* Reparte entre las celdas los puntos de la línea l; bloques, las sumas de sus columnas desde el bloque c0. */
static void bp_amp_puntear(bp_ampliada *A, const bp_amp_linea *l, const uint64_t *bloques, int64_t c0) {
    const double paso = (double)A->junta_c / ((double)A->info->img_w * (double)A->ka), sx = A->ctm.a * paso, sy = A->ctm.b * paso;
    /* El último bloque puede tener menos columnas, y su centro va antes. */
    const int64_t ultimo = A->junta_c > 1 ? A->nb - 1 : -1;
    const double medio = 0.5 * ((double)ultimo + (double)A->info->img_w / (double)A->junta_c);
    int cerrada = -1;
    for (int64_t t = l->t0; t < l->t1; t++) {
        const double p = t == ultimo ? medio : (double)t + 0.5;
        const int dx = bp_ent(floor(l->x0 + p * sx)) - A->dx0, dy = bp_ent(floor(l->y0 + p * sy)) - A->dy0;
        if ((unsigned)dx >= (unsigned)A->dst_w || (unsigned)dy >= (unsigned)A->dst_h) continue;
        const uint64_t *c = bloques + (size_t)((A->ka == 1 ? t : t / A->ka) - c0) * 4u;
        if ((dy & 63) != cerrada) {
            if (cerrada >= 0) pthread_mutex_unlock(&A->mu[cerrada]);
            cerrada = dy & 63;
            pthread_mutex_lock(&A->mu[cerrada]);
        }
        uint64_t *d = A->accum + ((size_t)dy * (size_t)A->dst_w + (size_t)dx) * 4u;
        for (int k = 0; k < 4; k++) d[k] += c[k];
    }
    if (cerrada >= 0) pthread_mutex_unlock(&A->mu[cerrada]);
}

/* Suma los n_u64 de tmp, con el peso p, a lo que espera en i, que lleva hechos otros `mas`; si con eso llega a total, lo
 * devuelve y ya no espera. */
static uint64_t *bp_amp_esperar(bp_ampliada *A, int i, const uint64_t *tmp, size_t n_u64, uint32_t p, int mas, int total) {
    uint64_t *listo = NULL;
    pthread_mutex_lock(&A->mu[i & 63]);
    if (!A->pend[i]) A->pend[i] = (uint64_t *)calloc(n_u64, sizeof(uint64_t));
    if (A->pend[i]) {
        bp_reparto_acumular(A->pend[i], tmp, n_u64, p);
        A->hecho[i] += mas;
        if (A->hecho[i] == total) {
            listo = A->pend[i];
            A->pend[i] = NULL;
        }
    } else {
        __atomic_store_n(&A->fallo, true, __ATOMIC_RELAXED);
    }
    pthread_mutex_unlock(&A->mu[i & 63]);
    return listo;
}

/* Las filas del bloque i, y su línea en l, la del medio. 0 si no se ve. */
static int bp_amp_bloque_filas(const bp_ampliada *A, int i, bp_amp_linea *l) {
    const int64_t r = (A->f0 + i) * A->junta_f, h = A->info->img_h, n = h - r < A->junta_f ? h - r : A->junta_f;
    return bp_amp_ver(A, 1.0 - ((double)r + 0.5 * (double)n) / (double)h, l) ? (int)n : 0;
}

/* Entrega el bloque que hay en tmp, si lo hay. */
static void bp_amp_entregar(bp_ampliada *A, const uint64_t *tmp, bp_amp_mano *m) {
    if (m->filas > 0 && m->filas == m->total) {
        bp_amp_puntear(A, &m->l, tmp, m->l.c0);
    } else if (m->filas > 0) {
        uint64_t *listo = bp_amp_esperar(A, m->i, tmp, (size_t)(m->l.c1 - m->l.c0) * 4u, 1, m->filas, m->total);
        if (listo) bp_amp_puntear(A, &m->l, listo, m->l.c0);
        free(listo);
    }
    m->i = -1;
    m->filas = 0;
}

static void bp_amp_fila_oblicua(bp_ampliada *A, int64_t r, const uint8_t *fila, uint64_t *tmp, bp_amp_mano *m) {
    bp_amp_linea l, o;
    if (A->junta_f > 1) {
        const int64_t i = r / A->junta_f - A->f0;
        if (i < 0 || i >= A->n) return;
        if (m->i != (int)i) {
            bp_amp_entregar(A, tmp, m);
            m->i = (int)i;
            m->total = bp_amp_bloque_filas(A, (int)i, &m->l);
            if (m->total > 0) memset(tmp, 0, (size_t)(m->l.c1 - m->l.c0) * 4u * sizeof(uint64_t));
        }
        if (m->total == 0) return;
        bp_amp_bloques(A, fila, m->l.c0, m->l.c1, tmp);
        m->filas++;
        return;
    }
    if ((double)(r + 1) < A->s0 || (double)r > A->s1) return;
    const double kc = (double)A->kc, h = (double)A->info->img_h;
    const int64_t j0 = (int64_t)fmax(0.0, floor((A->s0 - (double)r) * kc) - 1.0);
    const int64_t j1 = (int64_t)fmin(kc, ceil((A->s1 - (double)r) * kc) + 1.0);
    int64_t c0 = 0, c1 = 0; /* los bloques que hay en tmp */
#define BP_AMP_V(j) (1.0 - ((double)r + ((double)(j) + 0.5) / kc) / h)
    for (int64_t j = j0; j < j1; j++) {
        if (!bp_amp_ver(A, BP_AMP_V(j), &l)) continue;
        if (l.c0 < c0 || l.c1 > c1) { /* los suyos y los de las partes siguientes, hasta que no quepan */
            c0 = l.c0;
            c1 = l.c1;
            for (int64_t k = j + 1; k < j1; k++) {
                if (!bp_amp_ver(A, BP_AMP_V(k), &o)) continue;
                const int64_t a = o.c0 < c0 ? o.c0 : c0, b = o.c1 > c1 ? o.c1 : c1;
                if (b - a > A->largo) break;
                c0 = a;
                c1 = b;
            }
            memset(tmp, 0, (size_t)(c1 - c0) * 4u * sizeof(uint64_t));
            bp_amp_bloques(A, fila, c0, c1, tmp);
        }
        bp_amp_puntear(A, &l, tmp, c0);
    }
#undef BP_AMP_V
}

/* Reparte la fila r de la imagen; tmp, 4 enteros por cada uno de A->largo. Se puede llamar desde varios hilos, cada uno con
 * su tmp y su mano, y después de la última, bp_amp_entregar. */
static void bp_ampliada_fila(bp_ampliada *A, int64_t r, const uint8_t *fila, uint64_t *tmp, bp_amp_mano *mano) {
    if (A->modo == BP_AMP_OBLICUA) {
        bp_amp_fila_oblicua(A, r, fila, tmp, mano);
        return;
    }
    /* Las líneas [i0, i1) que llevan la fila r, como primera o como siguiente. */
    int i0 = 0, i1 = A->n;
    while (i0 < i1) {
        const int m = i0 + (i1 - i0) / 2;
        if (A->fila[m] < r - 1) i0 = m + 1;
        else i1 = m;
    }
    while (i0 < A->n && A->fila[i0] == r - 1 && A->sig[i0] == 0) i0++;
    for (i1 = i0; i1 < A->n && A->fila[i1] <= r;) i1++;
    if (i0 >= i1) return;

    const bp_image_info *info = A->info;
    kripta_cmyk8 cmyk = {.perfil = info->cal.tintas};
    memset(tmp, 0, (size_t)A->largo * 4u * sizeof(uint64_t));
    for (int j = 0; j < A->largo; j++) {
        const int *c = A->cols + 3 * j;
        uint64_t *d = tmp + (size_t)j * 4u;
        if (c[0] >= c[1]) continue;
        bp_accum_span_rgb(fila, c[0], c[1], d, info->cs_type, info->palette, &cmyk);
        if (c[2] == 0) continue;
        uint64_t s[4] = {0, 0, 0, 0};
        bp_accum_span_rgb(fila, c[0] + 1, c[0] + 2, s, info->cs_type, info->palette, &cmyk);
        for (int k = 0; k < 4; k++) d[k] = d[k] * (uint64_t)(BP_AMP_UNO - c[2]) + s[k] * (uint64_t)c[2];
    }

#define BP_AMP_PESO(i) (uint32_t)(A->fila[i] == r ? BP_AMP_UNO - A->sig[i] : A->sig[i])
    if (A->modo == BP_AMP_TRASPUESTA) {
        for (int j = 0; j < A->largo; j++) {
            const uint64_t *s = tmp + (size_t)j * 4u;
            if (s[3] == 0) continue;
            uint64_t *linea = A->accum + (size_t)j * (size_t)A->dst_w * 4u;
            pthread_mutex_lock(&A->mu[j & 63]);
            for (int i = i0; i < i1; i++) {
                uint64_t *d = linea + (size_t)(A->ctm.c < 0.0 ? i : A->n - 1 - i) * 4u;
                const uint32_t p = BP_AMP_PESO(i);
                for (int k = 0; k < 4; k++) d[k] += s[k] * p;
            }
            pthread_mutex_unlock(&A->mu[j & 63]);
        }
        return;
    }
    for (int i = i0; i < i1; i++) {
        const uint32_t p = BP_AMP_PESO(i);
        const int dy = A->ctm.d < 0.0 ? i : A->n - 1 - i;
        if (p == 0) continue;
        if (p == BP_AMP_UNO) { /* no le falta nada */
            bp_amp_componer(A, dy, tmp);
            continue;
        }
        uint64_t *lista = bp_amp_esperar(A, i, tmp, (size_t)A->largo * 4u, p, (int)p, BP_AMP_UNO);
        if (lista) bp_amp_componer(A, dy, lista);
        free(lista);
    }
#undef BP_AMP_PESO
}

/* Ya han llegado todas las filas que hay: pinta lo que queda y suelta A. false si faltó memoria. */
static bool bp_ampliada_acabar(bp_ampliada *A) {
    const bool bien = !A->fallo;
    if (A->modo == BP_AMP_ALINEADA) {
        for (int i = 0; i < A->n; i++) /* a un flujo cortado le falta la fila siguiente */
            if (A->pend[i]) bp_amp_componer(A, A->ctm.d < 0.0 ? i : A->n - 1 - i, A->pend[i]);
    } else {
        for (int i = 0; A->junta_f > 1 && i < A->n; i++) /* y al último bloque, filas */
            if (A->pend[i]) {
                bp_amp_linea l;
                if (bp_amp_bloque_filas(A, i, &l)) bp_amp_puntear(A, &l, A->pend[i], l.c0);
            }
        /* Oblicua, un píxel del borde es de la imagen si lo es su centro; si es más fina que eso, todo lo que toca. */
        const double det = fabs(A->ctm.a * A->ctm.d - A->ctm.b * A->ctm.c);
        const bool borde = A->modo == BP_AMP_OBLICUA && det >= 2.0 * hypot(A->ctm.a, A->ctm.b) && det >= 2.0 * hypot(A->ctm.c, A->ctm.d);
        for (int dy = 0; dy < A->dst_h; dy++) {
            uint64_t *linea = A->accum + (size_t)dy * (size_t)A->dst_w * 4u;
            for (int dx = 0; borde && dx < A->dst_w; dx++) {
                double u, v;
                bp_mat_apply(A->inv, (double)(A->dx0 + dx) + 0.5, (double)(A->dy0 + dy) + 0.5, &u, &v);
                if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) linea[(size_t)dx * 4u + 3u] = 0;
            }
            bp_amp_componer(A, dy, linea);
        }
    }
    bp_ampliada_soltar(A);
    return bien;
}

typedef struct bp_par_row_frag {
    bool     active;
    int64_t  row_idx;
    size_t   filled;
    uint8_t *buf;
} bp_par_row_frag;

typedef struct bp_par_render_ctx {
    const bp_image_info *info;
    bp_mat        ctm;
    float         alpha;
    bp_blend_mode bm;
    bp_surface   *surf;
    int           dx0, dy0, dst_w, dst_h;
    size_t        row_bytes;
    uint64_t      total_img_bytes;
    bool          axis_aligned;
    bool          transposed;
    bool          single_row_accum;
    bool          apply_decode;
    bp_ampliada  *amp;       /* NULL si no está ampliada */
    bool         *pintadas;  /* bp_fila_sin_pintar */
    int64_t       r_vis_min;
    int64_t       r_vis_max;
    uint64_t      stop_out_bytes;
    bp_girada     girada;    /* transposed */
    bp_reparto    reparto;   /* single_row_accum */

    /* single_row_accum streaming row table (low memory) */
    uint64_t    **dy_rows;
    uint64_t    **free_rows;
    int           free_count;
    int           free_cap;
    int           composited_lo;
    int           composited_hi;
    uint64_t     *thread_row_acc[32];   /* fila de salida en curso y, con single_row_accum, detrás la de la imagen */
    pthread_mutex_t acc_mu;

    /* Non-single_row_accum fallback */
    uint64_t     *accum;
    pthread_mutex_t row_mu[64];

    /* Partial-row boundary fragments */
    bp_par_row_frag *frags;
    int              frag_cap;
    uint8_t        **frag_free;
    int              frag_free_count;
    int              frag_free_cap;
    pthread_mutex_t  frag_mu;
} bp_par_render_ctx;

static void bp_par_flush_local_row(bp_par_render_ctx *c, int dy, const uint64_t *local_acc) {
    size_t n_u64 = (size_t)c->reparto.sumas * 4u;
    pthread_mutex_lock(&c->acc_mu);
    uint64_t *dst = c->dy_rows[dy];
    if (!dst) {
        if (c->free_count > 0) {
            dst = c->free_rows[--c->free_count];
            memset(dst, 0, n_u64 * sizeof(uint64_t));
        } else {
            dst = (uint64_t *)calloc(n_u64, sizeof(uint64_t));
        }
        c->dy_rows[dy] = dst;
    }
    if (dst) {
        for (size_t i = 0; i < n_u64; i++) {
            dst[i] += local_acc[i];
        }
    }
    pthread_mutex_unlock(&c->acc_mu);
}

static void bp_par_release_dy_row(bp_par_render_ctx *c, int dy) {
    uint64_t *row_acc = c->dy_rows[dy];
    if (!row_acc) return;
    c->dy_rows[dy] = NULL;
    c->pintadas[dy] = true;
    bp_composite_accum_row(c->surf, c->dy0 + dy, c->dx0, c->dst_w, bp_reparto_celdas(&c->reparto, row_acc, c->dst_w),
                           c->info, c->alpha, c->bm, c->apply_decode, c->reparto.cob);
    if (c->free_count >= c->free_cap) {
        int ncap = c->free_cap ? c->free_cap * 2 : 32;
        uint64_t **nf = (uint64_t **)realloc(c->free_rows, (size_t)ncap * sizeof(uint64_t *));
        if (nf) { c->free_rows = nf; c->free_cap = ncap; }
    }
    if (c->free_count < c->free_cap) {
        c->free_rows[c->free_count++] = row_acc;
    } else {
        free(row_acc);
    }
}

/* Lo que un hilo lleva sumado en su thread_row_acc: la línea de celdas en curso (-1, ninguna) o el bloque de la ampliada. */
typedef struct bp_par_curso {
    int cur;
    bp_amp_mano mano;
} bp_par_curso;
#define BP_PAR_CURSO {-1, BP_AMP_MANO}

/* Entrega lo que haya en curso. */
static void bp_par_vaciar(bp_par_render_ctx *c, bp_par_curso *q, uint64_t *local_row_acc) {
    if (c->amp) {
        bp_amp_entregar(c->amp, local_row_acc, &q->mano);
    } else if (q->cur >= 0 && c->single_row_accum) {
        bp_par_flush_local_row(c, q->cur, local_row_acc);
        memset(local_row_acc, 0, (size_t)c->reparto.sumas * 4u * sizeof(uint64_t));
    } else if (q->cur >= 0) {
        bp_girada_volcar(&c->girada, q->cur, local_row_acc);
    }
    q->cur = -1;
}

static void bp_par_process_row(bp_par_render_ctx *c, int64_t r, const uint8_t *row_ptr,
                               bp_par_curso *q, uint64_t *local_row_acc) {
    if (c->amp) {
        bp_ampliada_fila(c->amp, r, row_ptr, local_row_acc, &q->mano);
        return;
    }
    double v = 1.0 - ((double)r + 0.5) / (double)c->info->img_h;
    int dst_w = c->dst_w;
    int dst_h = c->dst_h;
    kripta_cmyk8 cmyk = {.perfil = c->info->cal.tintas};

    if (c->single_row_accum) {
        const size_t n_u64 = (size_t)c->reparto.sumas * 4u;
        uint64_t *fila = local_row_acc + n_u64;
        int dy[2];
        uint32_t peso[2];
        const int n = bp_reparto_filas(&c->reparto, r, dst_h, dy, peso);
        if (n == 0) return;
        memset(fila, 0, n_u64 * sizeof(uint64_t));
        bp_reparto_sumar(&c->reparto, row_ptr, dst_w, c->info, fila);
        for (int k = 0; k < n; k++) {
            if (dy[k] != q->cur) {
                bp_par_vaciar(c, q, local_row_acc);
                q->cur = dy[k];
            }
            bp_reparto_acumular(local_row_acc, fila, n_u64, peso[k]);
        }
        return;
    }

    if (c->transposed) {
        bp_girada_fila(&c->girada, floor(c->ctm.c * v + c->ctm.e) - (double)c->dx0, row_ptr, &q->cur, local_row_acc);
    } else {
        double px = c->ctm.c * v + c->ctm.e;
        double py = c->ctm.d * v + c->ctm.f;
        double dpx = c->ctm.a / (double)c->info->img_w;
        double dpy = c->ctm.b / (double)c->info->img_w;
        px += 0.5 * dpx;
        py += 0.5 * dpy;
        int64_t w = c->info->img_w;
        for (int64_t col = 0; col < w; col++) {
            int dx = (int)floor(px) - c->dx0;
            int dy = (int)floor(py) - c->dy0;
            if ((unsigned)dx < (unsigned)dst_w && (unsigned)dy < (unsigned)dst_h) {
                uint64_t r0 = 0, g0 = 0, b0 = 0;
                if (c->info->cs_type == BP_CS_RGB) {
                    const uint8_t *p = row_ptr + (size_t)col * 3u;
                    r0 = p[0]; g0 = p[1]; b0 = p[2];
                } else if (c->info->cs_type == BP_CS_GRAY) {
                    r0 = g0 = b0 = row_ptr[col];
                } else if (c->info->cs_type == BP_CS_CMYK) {
                    const uint32_t rgb = kripta_cmyk8_rgb(&cmyk, row_ptr + (size_t)col * 4u);
                    r0 = rgb & 255u; g0 = rgb >> 8 & 255u; b0 = rgb >> 16 & 255u;
                } else if (c->info->cs_type == BP_CS_INDEXED) {
                    const uint8_t *rgb = c->info->palette + (size_t)row_ptr[col] * 3u;
                    r0 = rgb[0]; g0 = rgb[1]; b0 = rgb[2];
                }
                pthread_mutex_lock(&c->row_mu[dy & 63]);
                uint64_t *cell = c->accum + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 4u;
                cell[0] += r0; cell[1] += g0; cell[2] += b0; cell[3] += 1;
                pthread_mutex_unlock(&c->row_mu[dy & 63]);
            }
            px += dpx;
            py += dpy;
        }
    }
}

static int bp_par_submit_frag(bp_par_render_ctx *c, int64_t row_idx, size_t off_in_row,
                              const uint8_t *src, size_t frag_len, uint8_t **completed_out) {
    *completed_out = NULL;
    pthread_mutex_lock(&c->frag_mu);

    int match = -1;
    int empty = -1;
    for (int i = 0; i < c->frag_cap; i++) {
        if (c->frags[i].active) {
            if (c->frags[i].row_idx == row_idx) { match = i; break; }
        } else if (empty < 0) {
            empty = i;
        }
    }

    int slot_idx = match;
    if (slot_idx < 0) {
        if (empty < 0) {
            int ncap = c->frag_cap ? c->frag_cap * 2 : 16;
            bp_par_row_frag *nf = (bp_par_row_frag *)realloc(c->frags, (size_t)ncap * sizeof(bp_par_row_frag));
            if (!nf) { pthread_mutex_unlock(&c->frag_mu); return -1; }
            for (int i = c->frag_cap; i < ncap; i++) {
                memset(&nf[i], 0, sizeof(nf[i]));
            }
            c->frags = nf;
            slot_idx = c->frag_cap;
            c->frag_cap = ncap;
        } else {
            slot_idx = empty;
        }
        bp_par_row_frag *s = &c->frags[slot_idx];
        s->active = true;
        s->row_idx = row_idx;
        s->filled = 0;
        if (!s->buf) {
            if (c->frag_free_count > 0) {
                s->buf = c->frag_free[--c->frag_free_count];
            } else {
                s->buf = (uint8_t *)malloc(c->row_bytes);
                if (!s->buf) {
                    s->active = false;
                    pthread_mutex_unlock(&c->frag_mu);
                    return -1;
                }
            }
        }
    }

    bp_par_row_frag *s = &c->frags[slot_idx];
    memcpy(s->buf + off_in_row, src, frag_len);
    s->filled += frag_len;
    if (s->filled == c->row_bytes) {
        *completed_out = s->buf;
        s->buf = NULL;
        s->active = false;
        s->filled = 0;
    }

    pthread_mutex_unlock(&c->frag_mu);
    return 0;
}

static void bp_par_recycle_frag_buf(bp_par_render_ctx *c, uint8_t *buf) {
    if (!buf) return;
    pthread_mutex_lock(&c->frag_mu);
    if (c->frag_free_count >= c->frag_free_cap) {
        int ncap = c->frag_free_cap ? c->frag_free_cap * 2 : 16;
        uint8_t **nf = (uint8_t **)realloc(c->frag_free, (size_t)ncap * sizeof(uint8_t *));
        if (nf) { c->frag_free = nf; c->frag_free_cap = ncap; }
    }
    if (c->frag_free_count < c->frag_free_cap) {
        c->frag_free[c->frag_free_count++] = buf;
    } else {
        free(buf);
    }
    pthread_mutex_unlock(&c->frag_mu);
}

static int bp_par_on_chunk(int thread_idx, uint64_t global_off,
                           const uint8_t *data, size_t len, void *user_ctx) {
    bp_par_render_ctx *c = (bp_par_render_ctx *)user_ctx;
    if (global_off >= c->total_img_bytes || len == 0) return 0;
    uint64_t rem_img = c->total_img_bytes - global_off;
    if ((uint64_t)len > rem_img) len = (size_t)rem_img;

    if (c->axis_aligned) {
        uint64_t min_byte = (uint64_t)c->r_vis_min * (uint64_t)c->row_bytes;
        uint64_t max_byte = c->stop_out_bytes;
        if (global_off + (uint64_t)len <= min_byte || global_off >= max_byte) {
            return 0;
        }
    }

    uint64_t *local_row_acc = c->thread_row_acc[thread_idx];
    bp_par_curso q = BP_PAR_CURSO;

    size_t row_bytes = c->row_bytes;
    size_t pos = 0;

    size_t mod = (size_t)(global_off % (uint64_t)row_bytes);
    if (mod != 0) {
        int64_t lead_row = (int64_t)(global_off / (uint64_t)row_bytes);
        size_t need = row_bytes - mod;
        size_t take = len < need ? len : need;
        uint8_t *full_row = NULL;
        if (bp_par_submit_frag(c, lead_row, mod, data, take, &full_row) != 0) return -1;
        if (full_row) {
            bp_par_process_row(c, lead_row, full_row, &q, local_row_acc);
            bp_par_recycle_frag_buf(c, full_row);
        }
        pos += take;
        global_off += (uint64_t)take;
    }

    size_t rem = len - pos;
    size_t full_rows = rem / row_bytes;
    int64_t r = (int64_t)(global_off / (uint64_t)row_bytes);
    const uint8_t *rp = data + pos;

    for (size_t i = 0; i < full_rows; i++, r++, rp += row_bytes) {
        bp_par_process_row(c, r, rp, &q, local_row_acc);
    }

    size_t tail = rem % row_bytes;
    if (tail > 0) {
        uint8_t *full_row = NULL;
        if (bp_par_submit_frag(c, r, 0, rp, tail, &full_row) != 0) return -1;
        if (full_row) {
            bp_par_process_row(c, r, full_row, &q, local_row_acc);
            bp_par_recycle_frag_buf(c, full_row);
        }
    }

    bp_par_vaciar(c, &q, local_row_acc);
    return 0;
}

static int bp_par_on_wave(uint64_t total_out_so_far, void *user_ctx) {
    bp_par_render_ctx *c = (bp_par_render_ctx *)user_ctx;
    if (c->single_row_accum && total_out_so_far < c->total_img_bytes) {
        int64_t next_full_row = (int64_t)(total_out_so_far / (uint64_t)c->row_bytes);
        if (next_full_row > 0 && next_full_row < c->info->img_h) {
            /* Las filas que faltan solo tocan de esta celda (y la siguiente, si está partida) en adelante. */
            uint32_t sig;
            int dy_bound = bp_reparto_fila(&c->reparto, next_full_row, &sig);

            if (c->ctm.d < 0.0) {
                int lim = dy_bound;
                if (lim < 0) lim = 0;
                if (lim > c->dst_h) lim = c->dst_h;
                for (int dy = c->composited_lo; dy < lim; dy++) {
                    bp_par_release_dy_row(c, dy);
                }
                if (lim > c->composited_lo) c->composited_lo = lim;
            } else {
                int lim = dy_bound + (sig > 0);
                if (lim >= c->dst_h) lim = c->dst_h - 1;
                if (lim < -1) lim = -1;
                for (int dy = c->composited_hi; dy > lim; dy--) {
                    bp_par_release_dy_row(c, dy);
                }
                if (lim < c->composited_hi) c->composited_hi = lim;
            }
        }
    }
    if (c->axis_aligned && c->stop_out_bytes > 0 && total_out_so_far >= c->stop_out_bytes) {
        return 2; /* Clean early stop: all visible rows have been decoded and composited */
    }
    return 0;
}

#if defined(KRIPTA_G60)
#include "imagen/kripta_imagen_gigante.inc"
#endif

static int bp_render_giant_par_flate(bp_doc *doc, size_t off, size_t src_len,
                                     const bp_image_info *info, bp_mat ctm,
                                     float alpha, bp_blend_mode bm,
                                     bp_surface *surf, int dx0, int dy0, int dx1, int dy1,
                                     int num_threads, bool *pintadas) {
    int dst_w = dx1 - dx0;
    int dst_h = dy1 - dy0;
    size_t row_bytes = (size_t)info->img_w * (size_t)info->comps;

    bool axis_aligned = BP_CTM_ALINEADA(ctm);
    bool transposed = !axis_aligned && BP_CTM_TRASPUESTA(ctm);
    bool single_row_accum = (axis_aligned && fabs(ctm.d) <= (double)info->img_h);

    int max_pf_threads = 24;
    if (doc->mem_budget_bytes > 0) {
        if (doc->mem_budget_bytes <= 64u * 1024u * 1024u) max_pf_threads = 2;
        else if (doc->mem_budget_bytes <= 160u * 1024u * 1024u) max_pf_threads = 4;
        else if (doc->mem_budget_bytes <= 512u * 1024u * 1024u) max_pf_threads = 8;
    }
    int nthreads = num_threads > max_pf_threads ? max_pf_threads : num_threads;
    if (nthreads < 2) return 1;

    bp_par_render_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.info = info;
    ctx.ctm = ctm;
    ctx.alpha = alpha;
    ctx.bm = bm;
    ctx.surf = surf;
    ctx.pintadas = pintadas;
    ctx.dx0 = dx0;
    ctx.dy0 = dy0;
    ctx.dst_w = dst_w;
    ctx.dst_h = dst_h;
    ctx.row_bytes = row_bytes;
    ctx.total_img_bytes = (uint64_t)info->img_h * (uint64_t)row_bytes;
    ctx.axis_aligned = axis_aligned;
    ctx.transposed = transposed;
    ctx.single_row_accum = single_row_accum;
    ctx.apply_decode = (!info->is_default_decode &&
                        (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY));
    ctx.composited_lo = 0;
    ctx.composited_hi = dst_h - 1;
    if (axis_aligned) {
        double v0 = ((double)dy0 - ctm.f) / ctm.d;
        double v1 = ((double)dy1 - ctm.f) / ctm.d;
        double ra = (1.0 - v0) * (double)info->img_h;
        double rb = (1.0 - v1) * (double)info->img_h;
        double rlo = ra < rb ? ra : rb;
        double rhi = ra > rb ? ra : rb;
        int64_t rmin = (int64_t)floor(rlo) - 1;
        int64_t rmax = (int64_t)ceil(rhi) + 1;
        if (rmin < 0) rmin = 0;
        if (rmax > info->img_h) rmax = info->img_h;
        if (rmin >= rmax) return 0;
        ctx.r_vis_min = rmin;
        ctx.r_vis_max = rmax;
        ctx.stop_out_bytes = (uint64_t)rmax * (uint64_t)row_bytes;
    } else {
        ctx.r_vis_min = 0;
        ctx.r_vis_max = info->img_h;
        ctx.stop_out_bytes = ctx.total_img_bytes;
    }

    pthread_mutex_init(&ctx.acc_mu, NULL);
    pthread_mutex_init(&ctx.frag_mu, NULL);
    for (int i = 0; i < 64; i++) pthread_mutex_init(&ctx.row_mu[i], NULL);

    int *span_s = NULL, *span_e = NULL;
    bp_ampliada amp;
    const int hay = bp_ampliada_iniciar(&amp, info, ctm, alpha, bm, surf, dx0, dy0, dst_w, dst_h, pintadas);
    if (hay < 0) goto oom;
    if (hay > 0) {
        ctx.amp = &amp;
        if (info->predictor > 1) goto oom; /* devuelve -1, y con predictor eso es seguir en serie */
    } else if (single_row_accum) {
        if (!bp_reparto_iniciar(&ctx.reparto, info, ctm, dx0, dy0, dst_w) ||
            !bp_reparto_estrechar(&ctx.reparto, info->img_w, dst_w))
            goto oom;
    } else if (transposed) {
        span_s = (int *)malloc((size_t)dst_h * sizeof(int));
        span_e = (int *)malloc((size_t)dst_h * sizeof(int));
        if (!span_s || !span_e) goto oom;
        bp_compute_axis_spans(info->img_w, ctm.b, ctm.f, dy0, dst_h, span_s, span_e);
    }

    if (single_row_accum) {
        ctx.dy_rows = (uint64_t **)calloc((size_t)dst_h, sizeof(uint64_t *));
        if (!ctx.dy_rows) goto oom;
    } else if (!ctx.amp) {
        ctx.accum = (uint64_t *)calloc((size_t)dst_w * (size_t)dst_h * 4u, sizeof(uint64_t));
        if (!ctx.accum) goto oom;
        ctx.girada = (bp_girada){info, span_s, span_e, dst_w, dst_h, info->img_w < dst_h ? (int)info->img_w : dst_h, ctx.accum,
                                 ctx.row_mu};
    }

    const size_t tmp_celdas = (size_t)(ctx.amp ? amp.largo > 0 ? amp.largo : 1 : transposed ? dst_h : dst_w);
    for (int t = 0; t < nthreads; t++) {
        ctx.thread_row_acc[t] = (uint64_t *)calloc(tmp_celdas * (single_row_accum ? 8u : 4u), sizeof(uint64_t));
        if (!ctx.thread_row_acc[t]) goto oom;
    }

    bool use_pread = (doc->owns_mmap && doc->fd >= 0);
#ifdef POSIX_FADV_SEQUENTIAL
    if (use_pread && src_len > 1024u * 1024u) {
        (void)posix_fadvise(doc->fd, (off_t)off, (off_t)src_len, POSIX_FADV_SEQUENTIAL);
    }
#endif

    size_t par_chunk = 0;
    if (src_len >= 64u * 1024u * 1024u && doc->mem_budget_bytes >= (size_t)2u * 1024u * 1024u * 1024u) {
        par_chunk = (nthreads <= 8) ? (1536u * 1024u) : (1024u * 1024u);
    }

    bp_par_flate_opts pf_opts = {
        .src = use_pread ? NULL : (doc->data + off),
        .fd = doc->fd,
        .file_off = off,
        .src_len = src_len,
        .use_pread = use_pread,
        .work_steal = true,
        .num_threads = nthreads,
        .chunk_comp_bytes = par_chunk,
        .on_chunk = bp_par_on_chunk,
        .on_wave = axis_aligned ? bp_par_on_wave : NULL,
        .ctx = &ctx,
#ifdef KRIPTA_K25
        /* K25: solo la ruta single_row_accum admite subtramos alineados a fila global (acumulacion entera uint64
         * por dy, conmutativa; filas completas sin fragmentos nuevos; thread_row_acc se vacia al final de cada
         * llamada). */
        .split_row_bytes = single_row_accum ? row_bytes : 0u,
#endif
    };

    uint64_t total_out = 0;
#if defined(KRIPTA_G60)
    /* Devuelve 1 si no aplica, sin haber leído ni compuesto nada: entonces decodifica bp_par_flate_run. */
    int rc = bp_g60_intentar(&ctx, doc, off, src_len, use_pread, nthreads);
    if (rc == 1 && info->predictor <= 1) rc = bp_par_flate_run(&pf_opts, &total_out);
#else
    int rc = info->predictor <= 1 ? bp_par_flate_run(&pf_opts, &total_out) : 1;
#endif

    if (rc == 0) {
        if (single_row_accum) {
            if (ctm.d < 0.0) {
                for (int dy = ctx.composited_lo; dy < dst_h; dy++) {
                    bp_par_release_dy_row(&ctx, dy);
                }
            } else {
                for (int dy = ctx.composited_hi; dy >= 0; dy--) {
                    bp_par_release_dy_row(&ctx, dy);
                }
            }
        } else if (ctx.amp) {
            if (!bp_ampliada_acabar(&amp)) rc = -1;
        } else {
            for (int dy = 0; dy < dst_h; dy++) {
                bp_composite_accum_row(surf, dy0 + dy, dx0, dst_w,
                                       ctx.accum + (size_t)dy * (size_t)dst_w * 4u,
                                       info, alpha, bm, ctx.apply_decode, 0.0);
            }
        }
    }

    /* Cortada o rota: en serie sale lo que haya, en las filas que no están en pintadas. */
    if (rc < 0) rc = 1;

    for (int t = 0; t < nthreads; t++) free(ctx.thread_row_acc[t]);
    if (ctx.dy_rows) {
        for (int dy = 0; dy < dst_h; dy++) free(ctx.dy_rows[dy]);
        free(ctx.dy_rows);
    }
    for (int i = 0; i < ctx.free_count; i++) free(ctx.free_rows[i]);
    free(ctx.free_rows);
    free(ctx.accum);
    for (int i = 0; i < ctx.frag_cap; i++) free(ctx.frags[i].buf);
    free(ctx.frags);
    for (int i = 0; i < ctx.frag_free_count; i++) free(ctx.frag_free[i]);
    free(ctx.frag_free);
    bp_reparto_soltar(&ctx.reparto);
    bp_ampliada_soltar(&amp);
    free(span_s);
    free(span_e);
    pthread_mutex_destroy(&ctx.acc_mu);
    pthread_mutex_destroy(&ctx.frag_mu);
    for (int i = 0; i < 64; i++) pthread_mutex_destroy(&ctx.row_mu[i]);
    return rc;

oom:
    for (int t = 0; t < nthreads; t++) free(ctx.thread_row_acc[t]);
    free(ctx.dy_rows);
    free(ctx.accum);
    bp_reparto_soltar(&ctx.reparto);
    bp_ampliada_soltar(&amp);
    free(span_s);
    free(span_e);
    pthread_mutex_destroy(&ctx.acc_mu);
    pthread_mutex_destroy(&ctx.frag_mu);
    for (int i = 0; i < 64; i++) pthread_mutex_destroy(&ctx.row_mu[i]);
    return -1;
}

/* Las filas de la imagen que caen en una fila de salida, sumadas muestra a muestra antes de repartirlas por columnas: se reparte
 * una vez por fila de salida y no una por fila de la imagen. Son enteros y sale lo mismo que con bp_reparto_sumar y
 * bp_reparto_acumular. Las filas enteras se suman en 16 bits y las partidas, por su peso, en 32: con BP_SUMA_FILAS caben. */
#define BP_SUMA_FILAS 250
_Static_assert((BP_SUMA_FILAS + 4) * 255 < 65536 && (BP_SUMA_FILAS + 4) * 255.0 * (1 << BP_REPARTO_BITS) < 4294967296.0, "bp_suma_filas");
typedef struct bp_suma_filas {
    uint32_t *sumas; /* NULL: no se usa */
    uint16_t *enteras;
    uint8_t *rgb;    /* la fila en RGB, si no está en gris ni en RGB */
    int xa, xb;      /* las columnas de la imagen que usan las celdas */
    int canales;
    uint32_t peso;
    bool corta;      /* las sumas de una celda caben en 32 bits */
} bp_suma_filas;

typedef uint32_t bp_suma_v4 __attribute__((vector_size(16)));

static size_t bp_suma_n(const bp_suma_filas *u) { return (size_t)(u->xb - u->xa) * (size_t)u->canales; }

/* La prepara si la imagen cabe en ella; si no, o sin memoria, deja sumas a NULL. */
static void bp_suma_iniciar(bp_suma_filas *u, const bp_reparto *rp, const bp_image_info *info, int dst_w) {
    memset(u, 0, sizeof(*u));
    const double filas = (double)info->img_h / fabs(rp->ctm.d), cols = (double)info->img_w / fabs(rp->ctm.a);
    if (rp->estrecha || !(filas <= BP_SUMA_FILAS)) return;
    u->xa = (int)info->img_w;
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        const int de[3] = {c->s < c->e ? c->s : -1, c->izq, c->der}, a[3] = {c->e, c->izq + 1, c->der + 1};
        for (int k = 0; k < 3; k++) {
            if (de[k] < 0) continue;
            if (de[k] < u->xa) u->xa = de[k];
            if (a[k] > u->xb) u->xb = a[k];
        }
    }
    if (u->xb <= u->xa) return;
    u->canales = info->cs_type == BP_CS_GRAY ? 1 : 3;
    u->corta = (filas + 4.0) * (cols + 4.0) * 255.0 * ldexp(1.0, rp->bits) < 4294967296.0;
    const size_t n = bp_suma_n(u) + 4u; /* se lee de cuatro en cuatro */
    u->sumas = (uint32_t *)calloc(n, sizeof(uint32_t) + sizeof(uint16_t) + 1u);
    if (!u->sumas) return;
    u->enteras = (uint16_t *)(void *)(u->sumas + n);
    u->rgb = (uint8_t *)(void *)(u->enteras + n);
}

/* Las columnas que se usan de la fila, en gris o en RGB. */
static const uint8_t *bp_suma_muestras(const bp_suma_filas *u, const uint8_t *fila, const bp_image_info *info, kripta_cmyk8 *cmyk) {
    if (info->cs_type == BP_CS_GRAY || info->cs_type == BP_CS_RGB) return fila + (size_t)u->xa * (size_t)u->canales;
    uint8_t *d = u->rgb;
    for (int x = u->xa; x < u->xb; x++, d += 3) {
        if (info->cs_type == BP_CS_CMYK) {
            const uint32_t v = kripta_cmyk8_rgb(cmyk, fila + (size_t)x * 4u);
            d[0] = (uint8_t)v;
            d[1] = (uint8_t)(v >> 8);
            d[2] = (uint8_t)(v >> 16);
        } else {
            memcpy(d, info->palette + (size_t)fila[x] * 3u, 3);
        }
    }
    return u->rgb;
}

static void bp_suma_mas(bp_suma_filas *u, const uint8_t * restrict f, uint32_t peso, uint32_t uno) {
    const size_t n = bp_suma_n(u);
    u->peso += peso;
    if (peso == uno) {
        uint16_t * restrict e = u->enteras;
        for (size_t i = 0; i < n; i++) e[i] = (uint16_t)(e[i] + f[i]);
    } else {
        uint32_t * restrict q = u->sumas;
        for (size_t i = 0; i < n; i++) q[i] += (uint32_t)f[i] * peso;
    }
}

/* Reparte lo sumado entre las celdas {r, g, b, peso} de la fila de salida, y vuelve a cero. */
static void bp_suma_volcar(bp_suma_filas *u, const bp_reparto *rp, int dst_w, uint64_t * restrict celdas) {
    const size_t n = bp_suma_n(u);
    uint32_t * restrict q = u->sumas;
    const uint16_t * restrict ent = u->enteras;
    for (size_t i = 0; i < n; i++) q[i] += (uint32_t)ent[i] << rp->bits;
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp->cols[dx];
        uint64_t *d = celdas + (size_t)dx * 4u, t[3] = {0, 0, 0}, cols = c->s < c->e ? (uint64_t)(c->e - c->s) << rp->bits : 0u;
        if (u->canales == 1) {
            for (int x = c->s; x < c->e; x++) t[0] += q[x - u->xa];
        } else if (u->corta) {
            bp_suma_v4 v = {0, 0, 0, 0}, w;
            for (int x = c->s; x < c->e; x++) {
                memcpy(&w, q + (size_t)(x - u->xa) * 3u, sizeof(w));
                v += w;
            }
            for (int k = 0; k < 3; k++) t[k] = v[k];
        } else {
            for (int x = c->s; x < c->e; x++)
                for (int k = 0; k < 3; k++) t[k] += q[(size_t)(x - u->xa) * 3u + (size_t)k];
        }
        for (int k = 0; k < u->canales; k++) {
            t[k] <<= rp->bits;
            if (c->izq >= 0) t[k] += (uint64_t)q[(size_t)(c->izq - u->xa) * (size_t)u->canales + (size_t)k] * c->peso_izq;
            if (c->der >= 0) t[k] += (uint64_t)q[(size_t)(c->der - u->xa) * (size_t)u->canales + (size_t)k] * c->peso_der;
        }
        if (c->izq >= 0) cols += c->peso_izq;
        if (c->der >= 0) cols += c->peso_der;
        d[0] = t[0];
        d[1] = u->canales == 1 ? t[0] : t[1];
        d[2] = u->canales == 1 ? t[0] : t[2];
        d[3] = cols * u->peso;
    }
    memset(u->sumas, 0, n * sizeof(uint32_t));
    memset(u->enteras, 0, n * sizeof(uint16_t));
    u->peso = 0;
}

/* Las filas de la imagen que hay en el anillo, para pintarlas por filas de salida: las que ya están enteras, entre hilos, y la
 * última, a la que pueden faltarle filas, en la suma del primero, que sigue con ella en la vuelta siguiente. */
typedef struct bp_serie_trozo { int dy; int64_t a, b; } bp_serie_trozo; /* las filas [a, b) de la imagen caen en la dy de salida */
typedef struct bp_serie_mano {
    bp_suma_filas suma;
    uint64_t *celdas;
    kripta_cmyk8 cmyk;
} bp_serie_mano;
typedef struct bp_serie {
    const bp_image_info *info;
    const bp_reparto *reparto;
    bp_surface *surf;
    bool *pintadas;
    float alpha;
    bp_blend_mode bm;
    bool apply_decode;
    int dx0, dy0, dst_w, dst_h, manos;
    bp_serie_mano mano[16];
    const uint8_t **filas; /* las del anillo; la primera es la r0 de la imagen */
    int64_t r0;
    bp_serie_trozo *trozos;
    int n, tareas; /* los trozos que se reparten y entre cuántas tareas */
} bp_serie;

static void bp_serie_sumar(const bp_serie *s, bp_serie_mano *m, const bp_serie_trozo *t, int n, bool pintar) {
    const uint8_t *f = NULL;
    for (int64_t de = -1; n > 0; n--, t++) {
        for (int64_t r = t->a; r < t->b; r++) {
            int dy[2];
            uint32_t peso[2];
            const int k = bp_reparto_filas(s->reparto, r, s->dst_h, dy, peso);
            if (r != de) f = bp_suma_muestras(&m->suma, s->filas[r - s->r0], s->info, &m->cmyk); /* puede caer en dos */
            de = r;
            for (int i = 0; i < k; i++)
                if (dy[i] == t->dy) bp_suma_mas(&m->suma, f, peso[i], 1u << s->reparto->bits);
        }
        if (!pintar) continue;
        bp_suma_volcar(&m->suma, s->reparto, s->dst_w, m->celdas);
        if (bp_fila_sin_pintar(s->pintadas, t->dy))
            bp_composite_accum_row(s->surf, s->dy0 + t->dy, s->dx0, s->dst_w, m->celdas, s->info, s->alpha, s->bm, s->apply_decode,
                                   s->reparto->cob);
    }
}

static void bp_serie_tarea(void *arg, int k) {
    bp_serie *s = (bp_serie *)arg;
    const int a = (int)((int64_t)s->n * k / s->tareas), b = (int)((int64_t)s->n * (k + 1) / s->tareas);
    bp_serie_sumar(s, &s->mano[k], s->trozos + a, b - a, true);
}

/* Las filas [r0, r0 + n) de la imagen, que siguen a las de la llamada anterior; *dy es la fila de salida a medias, o -1. */
static void bp_serie_filas(bp_serie *s, int64_t n, int *dy) {
    bp_serie_trozo *const todos = s->trozos;
    int m = 0;
    for (int64_t r = s->r0; r < s->r0 + n; r++) {
        int d[2];
        uint32_t peso[2];
        const int k = bp_reparto_filas(s->reparto, r, s->dst_h, d, peso);
        for (int i = 0; i < k; i++) {
            if (m == 0 || todos[m - 1].dy != d[i]) todos[m++] = (bp_serie_trozo){d[i], r, r};
            todos[m - 1].b = r + 1;
        }
    }
    if (m == 0) return;
    int i = 0;
    if (*dy >= 0) { /* la que estaba a medias, que puede acabar justo antes de estas filas */
        if (todos[0].dy != *dy) {
            const bp_serie_trozo nada = {*dy, 0, 0};
            bp_serie_sumar(s, &s->mano[0], &nada, 1, true);
        } else if (m > 1) {
            bp_serie_sumar(s, &s->mano[0], todos, 1, true);
            i = 1;
        }
    }
    s->trozos = todos + i;
    s->n = m - 1 - i;
    s->tareas = s->n < s->manos ? s->n : s->manos;
    if (s->n > 0) bp_p_repartir(bp_serie_tarea, s, s->tareas, s->tareas);
    bp_serie_sumar(s, &s->mano[0], todos + m - 1, 1, false);
    s->trozos = todos;
    *dy = todos[m - 1].dy;
}

static void bp_serie_soltar(bp_serie *s) {
    for (int i = 0; i < s->manos; i++) {
        free(s->mano[i].suma.sumas);
        if (i > 0) free(s->mano[i].celdas);
    }
    free(s->filas);
    free(s->trozos);
}

enum { BP_SERIE_MAX = 32 << 20 }; /* bytes de las manos de más */

/* La prepara para vueltas de hasta `filas` filas y hasta nt hilos. Sin manos, si no se puede sumar así o falta memoria. */
static void bp_serie_iniciar(bp_serie *s, int64_t filas, int nt, uint64_t *celdas) {
    s->filas = (const uint8_t **)malloc((size_t)filas * sizeof(*s->filas));
    s->trozos = (bp_serie_trozo *)malloc((size_t)filas * 2u * sizeof(*s->trozos));
    const size_t una = (size_t)s->info->img_w * 3u * (sizeof(uint32_t) + sizeof(uint16_t) + 1u) + (size_t)s->dst_w * 4u * sizeof(uint64_t);
    const size_t caben = 1u + BP_SERIE_MAX / una;
    while (s->filas && s->trozos && s->manos < 16 && (size_t)s->manos < caben && s->manos < nt) {
        bp_serie_mano *m = &s->mano[s->manos];
        m->celdas = s->manos ? (uint64_t *)malloc((size_t)s->dst_w * 4u * sizeof(uint64_t)) : celdas;
        if (m->celdas) bp_suma_iniciar(&m->suma, s->reparto, s->info, s->dst_w);
        m->cmyk.perfil = s->info->cal.tintas;
        if (m->suma.sumas) {
            s->manos++;
            continue;
        }
        if (s->manos) free(m->celdas);
        break;
    }
}

/* Lo mismo con una ampliada: las filas de cada vuelta, seguidas, entre las manos. Son sumas de enteros y cada fila de salida se pinta
 * una vez, así que sale lo mismo con una mano que con varias. */
typedef struct bp_amp_serie {
    bp_ampliada *amp;
    uint64_t *tmp; /* 4 enteros por cada uno de amp->largo y mano */
    bp_amp_mano mano[16];
    int manos, tareas;
    const uint8_t **filas; /* las del anillo; la primera es la r0 de la imagen */
    int64_t r0, n;
} bp_amp_serie;

static inline uint64_t *bp_amp_serie_tmp(const bp_amp_serie *s, int k) {
    return s->tmp + (size_t)k * (size_t)s->amp->largo * 4u;
}

static void bp_amp_serie_tarea(void *arg, int k) {
    bp_amp_serie *s = (bp_amp_serie *)arg;
    const int64_t b = s->n * (k + 1) / s->tareas;
    for (int64_t i = s->n * k / s->tareas; i < b; i++) bp_ampliada_fila(s->amp, s->r0 + i, s->filas[i], bp_amp_serie_tmp(s, k), &s->mano[k]);
}

/* La prepara para vueltas de hasta `filas` filas. false sin memoria. */
static bool bp_amp_serie_iniciar(bp_amp_serie *s, bp_ampliada *amp, int64_t filas, int nt) {
    s->amp = amp;
    s->manos = nt < 1 ? 1 : nt > 16 ? 16 : nt;
    s->filas = (const uint8_t **)malloc((size_t)filas * sizeof(*s->filas));
    s->tmp = (uint64_t *)calloc((size_t)(amp->largo > 0 ? amp->largo : 1) * (size_t)s->manos * 4u, sizeof(uint64_t));
    for (int k = 0; k < 16; k++) s->mano[k] = (bp_amp_mano)BP_AMP_MANO;
    return s->filas && s->tmp;
}

enum { BP_GIGANTE_ENTERA = 256 << 20 }; /* bytes */
/* Las filas de una imagen comprimida, infladas de una vez por el que llama, sin filtros y seguidas; en *n, sus bytes, que son menos si el
 * flujo está roto. Solo si no hay otro hilo que las infle. NULL si no cabe: más de BP_GIGANTE_ENTERA o de un cuarto de la memoria que haya. */
static uint8_t *bp_gigante_inflar(const bp_doc *doc, bp_producer_args p, const bp_image_info *info, size_t *n) {
    const size_t row_bytes = (size_t)info->img_w * (size_t)info->comps, png = info->predictor >= 10 ? 1u : 0u, ancho = row_bytes + png;
    const uint64_t hay = doc->mem_budget_bytes, bytes = (uint64_t)info->img_h * ancho;
    if (bytes > BP_GIGANTE_ENTERA || (hay > 0 && bytes > hay / 4u)) return NULL;
    uint8_t *const px = (uint8_t *)malloc((size_t)bytes + row_bytes); /* y la fila de antes */
    if (!px) return NULL;
    /* cabe en una ranura: no espera a nadie */
    bp_row_ring una = {.num_slots = 1, .chunk_rows = info->img_h, .row_bytes = ancho, .total_rows = info->img_h};
    una.slots[0].data = px;
    pthread_mutex_init(&una.mu, NULL);
    pthread_cond_init(&una.can_push, NULL);
    pthread_cond_init(&una.can_pop, NULL);
    p.ring = &una;
    p.arriba = png ? px + bytes : NULL;
    bp_stream_producer_thread(&p);
    pthread_mutex_destroy(&una.mu);
    pthread_cond_destroy(&una.can_push);
    pthread_cond_destroy(&una.can_pop);
    const size_t filas = una.head > 0 ? (size_t)una.slots[0].row_count : 0u;
    for (size_t y = 0; png && y < filas; y++) memmove(px + y * row_bytes, px + y * ancho + 1u, row_bytes);
    *n = filas * row_bytes;
    return px;
}

/* La imagen, de fila en fila con un hilo que la infla. amp, si está ampliada; si no, NULL. decode, 256 bytes por componente
 * con lo que vale cada muestra, o NULL. Si el flujo está roto, sale lo que haya antes.
 * Con enteras, de ahí salen todas las filas, ya sin filtros. Si no se puede crear el hilo, las filas las pone el que llama entre vuelta y
 * vuelta; si vienen comprimidas, las infla antes todas. */
static int bp_render_giant_serie(bp_doc *doc, size_t off, size_t src_len, const uint8_t *enteras, const bp_image_info *info,
                                 bp_mat ctm, float alpha, bp_blend_mode bm,
                                 bp_surface *surf, int dx0, int dy0, int dst_w, int dst_h, bp_ampliada *amp, bool *pintadas,
                                 const uint8_t *decode, int num_threads) {
    size_t row_bytes = (size_t)info->img_w * (size_t)info->comps;
    const size_t png = info->is_flate && info->predictor >= 10 ? 1u : 0u, ancho = row_bytes + png; /* con el byte del filtro */

    /* Geometry classification for O(1) span lookup */
    bool axis_aligned = BP_CTM_ALINEADA(ctm);
    bool transposed = !axis_aligned && BP_CTM_TRASPUESTA(ctm);

    uint64_t *accum = NULL;
    uint64_t *row_acc_buf = NULL;
    bp_reparto reparto = {0};
    const int girada_n = info->img_w < dst_h ? (int)info->img_w : dst_h;
    if (amp) { /* bp_amp_serie */
    } else if (axis_aligned) {
        /* La fila de salida en curso y, detrás, la de la imagen. */
        row_acc_buf = (uint64_t *)calloc((size_t)dst_w * 8u, sizeof(uint64_t));
        if (!row_acc_buf || !bp_reparto_iniciar(&reparto, info, ctm, dx0, dy0, dst_w) ||
            !bp_reparto_estrechar(&reparto, info->img_w, dst_w)) {
            bp_reparto_soltar(&reparto);
            free(row_acc_buf);
            return -1;
        }
    } else {
        size_t accum_pixels = (size_t)dst_w * (size_t)dst_h;
        accum = (uint64_t *)calloc(accum_pixels * 4u, sizeof(uint64_t));
        if (accum && transposed) row_acc_buf = (uint64_t *)calloc((size_t)girada_n * 4u, sizeof(uint64_t));
        if (!accum || (transposed && !row_acc_buf)) {
            free(accum);
            return -1;
        }
    }

    /* Chunked ring sizing: ultra-tight <= 32 MiB uses <= 1 MiB; tight <= 128 MiB uses <= 2 MiB; normal <= 8 MiB */
    bool ultra_tight = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 32u * 1024u * 1024u);
    bool tight_mem = (doc->mem_budget_bytes > 0 && doc->mem_budget_bytes <= 128u * 1024u * 1024u);
    size_t target_slot_bytes = ultra_tight ? (256u * 1024u) : (tight_mem ? (512u * 1024u) : (1024u * 1024u));
    size_t max_ring_bytes = ultra_tight ? (1u * 1024u * 1024u) : (tight_mem ? (2u * 1024u * 1024u) : (8u * 1024u * 1024u));
    int64_t chunk_rows = (int64_t)(target_slot_bytes / ancho);
    if (chunk_rows < 1) chunk_rows = 1;
    if (chunk_rows > 512) chunk_rows = 512;
    if (chunk_rows > info->img_h) chunk_rows = info->img_h;
    size_t slot_bytes = (size_t)chunk_rows * ancho;

    int num_slots = ultra_tight ? 2 : (tight_mem ? 3 : BP_MAX_RING_SLOTS);
    while (num_slots > 2 && (size_t)num_slots * slot_bytes > max_ring_bytes) {
        num_slots--;
    }

    bp_row_ring ring;
    memset(&ring, 0, sizeof(ring));
    ring.num_slots = num_slots;
    ring.chunk_rows = chunk_rows;
    ring.row_bytes = ancho;
    ring.total_rows = info->img_h;
    pthread_mutex_init(&ring.mu, NULL);
    pthread_cond_init(&ring.can_push, NULL);
    pthread_cond_init(&ring.can_pop, NULL);

    uint8_t *ring_mem = (uint8_t *)malloc((size_t)num_slots * slot_bytes + row_bytes); /* y la fila de antes */
    if (!ring_mem) {
        free(accum); free(row_acc_buf); bp_reparto_soltar(&reparto);
        pthread_mutex_destroy(&ring.mu);
        pthread_cond_destroy(&ring.can_push);
        pthread_cond_destroy(&ring.can_pop);
        return -1;
    }
    for (int i = 0; i < num_slots; i++) {
        ring.slots[i].data = ring_mem + (size_t)i * slot_bytes;
    }

    int *span_s = NULL, *span_e = NULL;
    if (transposed && !amp) {
        span_s = (int *)malloc((size_t)dst_h * sizeof(int));
        span_e = (int *)malloc((size_t)dst_h * sizeof(int));
        if (!span_s || !span_e) {
            free(span_s); free(span_e); free(ring_mem); free(accum); free(row_acc_buf); bp_reparto_soltar(&reparto);
            pthread_mutex_destroy(&ring.mu);
            pthread_cond_destroy(&ring.can_push);
            pthread_cond_destroy(&ring.can_pop);
            return -1;
        }
        bp_compute_axis_spans(info->img_w, ctm.b, ctm.f, dy0, dst_h, span_s, span_e);
    }

    bool use_pread = !enteras && doc->owns_mmap && doc->fd >= 0;
    /* Sin comprimir y con los ejes de la página, las filas de antes y de después de las que se ven no hacen falta. */
    int64_t r = 0;
    if (!info->is_flate && axis_aligned && !amp && src_len / row_bytes >= (size_t)info->img_h) {
        int dy[2];
        uint32_t peso[2];
        int64_t fin = info->img_h;
        while (r < fin && bp_reparto_filas(&reparto, r, dst_h, dy, peso) == 0) r++;
        while (fin > r && bp_reparto_filas(&reparto, fin - 1, dst_h, dy, peso) == 0) fin--;
        if (r == fin) r = 0, fin = 1; /* ninguna: con una basta para acabar como siempre */
        ring.total_rows = fin - r;
        off += (size_t)r * row_bytes;
        src_len = (size_t)(fin - r) * row_bytes;
        if (enteras) enteras += (size_t)r * row_bytes;
    }
#ifdef POSIX_FADV_SEQUENTIAL
    if (use_pread && src_len > 1024u * 1024u) {
        (void)posix_fadvise(doc->fd, (off_t)off, (off_t)src_len, POSIX_FADV_SEQUENTIAL);
    }
#endif

    bp_producer_args pargs = {
        .ring = &ring,
        .src = use_pread ? NULL : enteras ? enteras : (doc->data + off),
        .fd = doc->fd,
        .file_off = off,
        .src_len = src_len,
        .use_pread = use_pread,
        .is_flate = info->is_flate,
        .predictor = info->predictor,
        .comps = info->comps
    };

    const bool apply_decode = !info->is_default_decode && (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY);
    bp_serie serie = {.info = info, .reparto = &reparto, .surf = surf, .pintadas = pintadas, .alpha = alpha, .bm = bm,
                      .apply_decode = apply_decode, .dx0 = dx0, .dy0 = dy0, .dst_w = dst_w, .dst_h = dst_h};
    if (axis_aligned && !amp) bp_serie_iniciar(&serie, num_slots * chunk_rows, tight_mem ? 1 : num_threads, row_acc_buf);
    bp_amp_serie varias = {0};
    if (amp && !bp_amp_serie_iniciar(&varias, amp, num_slots * chunk_rows, tight_mem ? 1 : num_threads)) {
        free(varias.filas); free(varias.tmp); free(ring_mem);
        pthread_mutex_destroy(&ring.mu);
        pthread_cond_destroy(&ring.can_push);
        pthread_cond_destroy(&ring.can_pop);
        return -1;
    }
    /* Si pintan varios, el que infla no hace más; si no, deshace también el filtro. */
    uint8_t *const arriba = ring_mem + (size_t)num_slots * slot_bytes;
    const bool filtro_aqui = png && (serie.manos > 1 || varias.manos > 1);
    if (png && !filtro_aqui) pargs.arriba = arriba;

    pthread_t prod_tid;
    const bool sin_hilo = bp_hilo_crear(&prod_tid, NULL, bp_stream_producer_thread, &pargs) != 0;
    if (sin_hilo && info->is_flate) {
        bp_serie_soltar(&serie);
        free(varias.filas); free(varias.tmp);
        free(span_s); free(span_e); free(ring_mem); free(accum); free(row_acc_buf); bp_reparto_soltar(&reparto);
        pthread_mutex_destroy(&ring.mu);
        pthread_cond_destroy(&ring.can_push);
        pthread_cond_destroy(&ring.can_pop);
        size_t n = 0;
        uint8_t *const px = bp_gigante_inflar(doc, pargs, info, &n);
        if (!px) {
            bp_reserva_falto(); /* se queda sin pintar */
            return -1;
        }
        bp_image_info cruda = *info;
        cruda.is_flate = false;
        cruda.predictor = 1;
        const int rc = bp_render_giant_serie(doc, off, n, px, &cruda, ctm, alpha, bm, surf, dx0, dy0, dst_w, dst_h, amp, pintadas, decode,
                                             num_threads);
        free(px);
        return rc;
    }

    int cur_dy = -1;
    const bp_girada girada = {info, span_s, span_e, dst_w, dst_h, girada_n, accum, NULL};

    /* Consumer loop on calling thread */
    for (;;) {
        if (sin_hilo && !ring.producer_done) bp_filas_crudas(&pargs, false);
        pthread_mutex_lock(&ring.mu);
        while (ring.tail == ring.head && !ring.producer_done) {
            pthread_cond_wait(&ring.can_pop, &ring.mu);
        }
        int64_t avail_tail = ring.tail;
        int64_t avail_head = ring.head;
        bool done = ring.producer_done;
        pthread_mutex_unlock(&ring.mu);

        if (avail_tail == avail_head) {
            if (done) break;
            continue;
        }

        serie.r0 = r;
        for (int64_t c = avail_tail; c < avail_head; c++) {
            const bp_chunk_slot *slot = &ring.slots[c % num_slots];
            int64_t slot_rows = slot->row_count;
            if (filtro_aqui && slot_rows > 0) { /* la última se guarda: aquí va a cambiar con decode y luego se llena otra vez */
                memcpy(arriba, bp_filas_sin_png(slot->data, slot_rows, ancho, (size_t)info->comps, r > 0 ? arriba : NULL), row_bytes);
            }

            for (int64_t sr_idx = 0; sr_idx < slot_rows; sr_idx++, r++) {
                uint8_t *row_ptr = slot->data + (size_t)sr_idx * ancho + png;
                for (size_t i = 0; decode && i < row_bytes; i++) /* la ranura es suya: quien la llena no vuelve a leerla */
                    row_ptr[i] = decode[i % (size_t)info->comps * 256u + row_ptr[i]];
                if (amp) {
                    varias.filas[r - serie.r0] = row_ptr;
                    continue;
                }
                if (serie.manos) {
                    serie.filas[r - serie.r0] = row_ptr;
                    continue;
                }
                double v = 1.0 - ((double)r + 0.5) / (double)info->img_h;
                kripta_cmyk8 cmyk = {.perfil = info->cal.tintas};

                if (axis_aligned) {
                    const size_t n_u64 = (size_t)reparto.sumas * 4u;
                    int dy[2];
                    uint32_t peso[2];
                    const int n = bp_reparto_filas(&reparto, r, dst_h, dy, peso);
                    if (n == 0) continue;
                    memset(row_acc_buf + n_u64, 0, n_u64 * sizeof(uint64_t));
                    bp_reparto_sumar(&reparto, row_ptr, dst_w, info, row_acc_buf + n_u64);
                    for (int k = 0; k < n; k++) {
                        if (dy[k] != cur_dy) {
                            if (cur_dy >= 0) {
                                if (bp_fila_sin_pintar(pintadas, cur_dy))
                                    bp_composite_accum_row(surf, dy0 + cur_dy, dx0, dst_w,
                                                           bp_reparto_celdas(&reparto, row_acc_buf, dst_w), info, alpha, bm,
                                                           apply_decode, reparto.cob);
                                memset(row_acc_buf, 0, n_u64 * sizeof(uint64_t));
                            }
                            cur_dy = dy[k];
                        }
                        bp_reparto_acumular(row_acc_buf, row_acc_buf + n_u64, n_u64, peso[k]);
                    }
                } else if (transposed) {
                    bp_girada_fila(&girada, floor(ctm.c * v + ctm.e) - (double)dx0, row_ptr, &cur_dy, row_acc_buf);
                } else {
                    /* General affine CTM */
                    double px = ctm.c * v + ctm.e;
                    double py = ctm.d * v + ctm.f;
                    double dpx = ctm.a / (double)info->img_w;
                    double dpy = ctm.b / (double)info->img_w;
                    px += 0.5 * dpx;
                    py += 0.5 * dpy;
                    int64_t w = info->img_w;
                    for (int64_t col = 0; col < w; col++) {
                        int dx = (int)floor(px) - dx0;
                        int dy = (int)floor(py) - dy0;
                        if ((unsigned)dx < (unsigned)dst_w && (unsigned)dy < (unsigned)dst_h) {
                            uint64_t *cell = accum + ((size_t)dy * (size_t)dst_w + (size_t)dx) * 4u;
                            if (info->cs_type == BP_CS_RGB) {
                                const uint8_t *p = row_ptr + (size_t)col * 3u;
                                cell[0] += p[0]; cell[1] += p[1]; cell[2] += p[2]; cell[3] += 1;
                            } else if (info->cs_type == BP_CS_GRAY) {
                                uint64_t g = row_ptr[col];
                                cell[0] += g; cell[1] += g; cell[2] += g; cell[3] += 1;
                            } else if (info->cs_type == BP_CS_CMYK) {
                                const uint32_t rgb = kripta_cmyk8_rgb(&cmyk, row_ptr + (size_t)col * 4u);
                                cell[0] += rgb & 255u; cell[1] += rgb >> 8 & 255u; cell[2] += rgb >> 16 & 255u; cell[3] += 1;
                            } else if (info->cs_type == BP_CS_INDEXED) {
                                const uint8_t *rgb = info->palette + (size_t)row_ptr[col] * 3u;
                                cell[0] += rgb[0]; cell[1] += rgb[1]; cell[2] += rgb[2]; cell[3] += 1;
                            }
                        }
                        px += dpx;
                        py += dpy;
                    }
                }
            }
        }

        if (serie.manos) bp_serie_filas(&serie, r - serie.r0, &cur_dy);
        varias.r0 = serie.r0;
        varias.n = r - serie.r0;
        varias.tareas = varias.n < varias.manos ? (int)varias.n : varias.manos;
        if (amp && varias.n > 0) bp_p_repartir(bp_amp_serie_tarea, &varias, varias.tareas, varias.tareas);

        pthread_mutex_lock(&ring.mu);
        bool was_full = (ring.head - ring.tail) >= num_slots;
        ring.tail = avail_head;
        if (was_full) pthread_cond_signal(&ring.can_push);
        pthread_mutex_unlock(&ring.mu);
    }

    if (!sin_hilo) pthread_join(prod_tid, NULL);
    int prod_err = ring.error;

    if (transposed && !amp && cur_dy >= 0) bp_girada_volcar(&girada, cur_dy, row_acc_buf);
    for (int k = 0; amp && k < varias.manos; k++) bp_amp_entregar(amp, bp_amp_serie_tmp(&varias, k), &varias.mano[k]);
    free(varias.filas);
    free(varias.tmp);
    free(span_s);
    free(span_e);
    free(ring_mem);
    pthread_mutex_destroy(&ring.mu);
    pthread_cond_destroy(&ring.can_push);
    pthread_cond_destroy(&ring.can_pop);

    if (serie.manos && cur_dy >= 0) bp_suma_volcar(&serie.mano[0].suma, &reparto, dst_w, row_acc_buf);
    bp_serie_soltar(&serie);

    if (prod_err != 0 && r == 0) {
        free(accum);
        free(row_acc_buf);
        bp_reparto_soltar(&reparto);
        return -1;
    }

    if (amp) return bp_ampliada_acabar(amp) ? 0 : -1;
    if (axis_aligned) {
        if (cur_dy >= 0 && bp_fila_sin_pintar(pintadas, cur_dy)) {
            bp_composite_accum_row(surf, dy0 + cur_dy, dx0, dst_w, bp_reparto_celdas(&reparto, row_acc_buf, dst_w),
                                   info, alpha, bm, apply_decode, reparto.cob);
        }
        free(row_acc_buf);
        bp_reparto_soltar(&reparto);
    } else {
        for (int dy = 0; dy < dst_h; dy++) {
            bp_composite_accum_row(surf, dy0 + dy, dx0, dst_w,
                                   accum + (size_t)dy * (size_t)dst_w * 4u,
                                   info, alpha, bm, apply_decode, 0.0);
        }
        free(row_acc_buf);
        free(accum);
    }
    return 0;
}

/* El /Decode de una imagen que se lee por filas. En gris y RGB, si no se sale de [0, 1], conmuta con la media y va al
 * componer; en una indexada se cambia de sitio la paleta, con el redondeo de bp_pixel_con_tintas. En lo demás, tabla lleva lo
 * que vale cada muestra: true, y entonces info ya no tiene /Decode. */
static bool bp_decode_por_filas(bp_image_info *info, uint8_t *tabla) {
    if (info->is_default_decode) return false;
    if (info->cs_type == BP_CS_INDEXED) {
        uint8_t paleta[sizeof(info->palette)];
        memcpy(paleta, info->palette, sizeof(paleta));
        for (int s = 0; s < 256; s++) {
            int i = (int)floor(bp_clampd(info->dmin[0] + s / 255.0 * (info->dmax[0] - info->dmin[0]), 0.0, 255.0) + 0.5);
            if (i > info->hival) i = info->hival;
            memcpy(info->palette + 3 * s, paleta + 3 * (i < 0 ? 0 : i), 3);
        }
        return false;
    }
    bool dentro = info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY;
    for (int c = 0; c < info->comps; c++)
        dentro = dentro && info->dmin[c] >= 0.0 && info->dmin[c] <= 1.0 && info->dmax[c] >= 0.0 && info->dmax[c] <= 1.0;
    if (dentro) return false;
    for (int c = 0; c < info->comps; c++)
        for (int s = 0; s < 256; s++)
            tabla[c * 256 + s] = (uint8_t)(bp_clampd(info->dmin[c] + s / 255.0 * (info->dmax[c] - info->dmin[c]), 0.0, 1.0) * 255.0 + 0.5);
    info->is_default_decode = true;
    return true;
}

/* Pinta de fila en fila una imagen de más de 16 MiB, sin guardarla entera. 0, pintada; -1, no se puede leer. Cambia info. */
static int bp_render_giant_streaming(bp_doc *doc, const bp_val *img_stm, const uint8_t *enteras, bp_image_info *info,
                                     bp_mat ctm, float alpha, bp_blend_mode bm,
                                     bp_surface *surf, int dx0, int dy0, int dx1, int dy1,
                                     int num_threads) {
    size_t off = img_stm->u.stream.data_off;
    size_t src_len = img_stm->u.stream.data_len;
    if (off > doc->data_len || src_len > doc->data_len - off) return -1;
    if (enteras) src_len = (size_t)info->img_w * (size_t)info->img_h * (size_t)info->comps;
    /* Deflate no da más de 1032 bytes por byte: si de src_len no puede salir ni una fila entera, no hay nada que
     * pintar, y no se reservan las tablas por columna y por fila (W y H de hasta 2^24) ni el anillo de filas. */
    if ((uint64_t)src_len * (info->is_flate ? 1032u : 1u) < (uint64_t)info->img_w * (uint64_t)info->comps) return 0;

    uint8_t tabla[4 * 256];
    if (info->comps > 4) return -1;
    const uint8_t *decode = bp_decode_por_filas(info, tabla) ? tabla : NULL; /* con ella, en serie */
    bool *pintadas = (bool *)calloc((size_t)(dy1 - dy0), sizeof(bool));
    if (!pintadas) return -1;
    int rc = 1;
    /* Con predictor (los píxeles ya son más de 16 MiB) compensa desde mucho menos: en serie, además, se deshace. */
    if (info->is_flate && src_len >= (info->predictor <= 1 ? 16u : 1u) * 1024u * 1024u && num_threads >= 2 && !decode) {
        rc = bp_render_giant_par_flate(doc, off, src_len, info, ctm, alpha, bm,
                                       surf, dx0, dy0, dx1, dy1, num_threads, pintadas);
        if (rc < 0 && info->predictor > 1) rc = 1;
        /* rc == 1: el flujo no se puede partir, o está roto; sigue un solo hilo */
    }
    if (rc == 1) {
        bp_ampliada amp;
        const int hay = bp_ampliada_iniciar(&amp, info, ctm, alpha, bm, surf, dx0, dy0, dx1 - dx0, dy1 - dy0, pintadas);
        rc = hay < 0 ? -1 : bp_render_giant_serie(doc, off, src_len, enteras, info, ctm, alpha, bm, surf, dx0, dy0, dx1 - dx0,
                                                  dy1 - dy0, hay > 0 ? &amp : NULL, pintadas, decode, num_threads);
        bp_ampliada_soltar(&amp);
    }
    free(pintadas);
    return rc;
}

/* Normal-Sized Image Sampling & Rendering */

/* La muestra i de una fila de n bytes, sin decodificar; 0 si no llega. */
static inline double bp_muestra_cruda(const uint8_t *fila, size_t n, int bpc, size_t i) {
    if (bpc == 8) return i < n ? fila[i] : 0.0;
    if (bpc == 16) return 2 * i + 1 < n ? (double)((fila[2 * i] << 8) | fila[2 * i + 1]) : 0.0;
    const size_t bit = i * (size_t)bpc;
    return bit / 8 < n ? (double)((fila[bit / 8] >> (8 - bpc - (int)(bit % 8))) & ((1 << bpc) - 1)) : 0.0;
}

/* Las concentraciones de un píxel de DeviceN con más de cuatro tintas, por su función, en el espacio alternativo. */
static void bp_pixel_muchas_tintas(const uint8_t *fila, size_t n, const bp_image_info *info, int64_t ix, const bp_ps_func *tinta,
                                   double alt[4]) {
    double v[BP_CS_ESPECIAL_MAX];
    const double tope = (double)((1u << info->bpc) - 1u);
    for (int c = 0; c < info->comps; c++) {
        const double m = bp_muestra_cruda(fila, n, info->bpc, (size_t)ix * (size_t)info->comps + (size_t)c);
        v[c] = info->dmin[c] + m / tope * (info->dmax[c] - info->dmin[c]);
    }
    bp_func_eval(tinta, v, info->comps, alt, info->n_alt);
}

/* El RGB de una muestra de CMYK con las curvas de la tabla. Una sola copia, para todos los que la suman o la mezclan: metida en otro
 * bucle, el compilador agrupa la cuenta de otra forma y no redondea igual. */
static __attribute__((noinline)) void bp_cmyk_color(const bp_image_info *info, const float lugar[4], float rgb[3]) {
    if (info->cal.tintas) kripta_cmyk_perfil_nodos_rgb(info->cal.tintas, lugar, rgb);
    else kripta_cmyk_nodos_rgb(lugar, rgb);
}

static inline void bp_pixel_con_tintas(const uint8_t *raw, size_t raw_len, size_t row_bytes,
                                       const bp_image_info *info, int64_t ix, int64_t iy,
                                       float *out_r, float *out_g, float *out_b, float *out_a,
                                       const bp_ps_func *tinta) {
    if (ix < 0) ix = 0;
    if (ix >= info->img_w) ix = info->img_w - 1;
    if (iy < 0) iy = 0;
    if (iy >= info->img_h) iy = info->img_h - 1;

    size_t row_off = (size_t)iy * row_bytes;
    if (row_off >= raw_len) {
        *out_r = *out_g = *out_b = *out_a = 0.0f;
        return;
    }
    const uint8_t *row = raw + row_off;
    size_t row_avail = raw_len - row_off;

    int comps = info->comps;
    int bpc = info->bpc;
    if (info->lut_tipo && tinta == info->lut_tinta) { /* los mismos floats, de la tabla (bp_lut_muestras) */
        if (info->lut_tipo == 1) {
            unsigned s = 0;
            if (bpc == 8) {
                if ((size_t)ix < row_avail) s = row[ix];
            } else {
                const int ppb = 8 / bpc;
                const size_t bi = (size_t)ix / (size_t)ppb;
                if (bi < row_avail) s = (row[bi] >> ((ppb - 1 - (int)((size_t)ix % (size_t)ppb)) * bpc)) & ((1u << bpc) - 1u);
            }
            const float *l = info->lut + 4u * s;
            *out_r = l[0];
            *out_g = l[1];
            *out_b = l[2];
            *out_a = l[3];
        } else if (info->lut_tipo >= 4) {
            const int n = info->lut_tipo == 4 ? 4 : 3;
            const size_t p = (size_t)ix * (size_t)n;
            float v[4], rgb[3];
            for (int c = 0; c < n; c++) v[c] = info->lut[256 * c + (p + (size_t)c < row_avail ? row[p + (size_t)c] : 0)];
            if (n == 4) bp_cmyk_color(info, v, rgb);
            else kripta_cal_tabla_de_lineal(info->cal_tabla, v, rgb);
            *out_r = rgb[0];
            *out_g = rgb[1];
            *out_b = rgb[2];
            *out_a = 1.0f;
        } else {
            const size_t p = (size_t)ix * 3u;
            *out_r = info->lut[p < row_avail ? row[p] : 0];
            *out_g = info->lut[256 + (p + 1 < row_avail ? row[p + 1] : 0)];
            *out_b = info->lut[512 + (p + 2 < row_avail ? row[p + 2] : 0)];
            *out_a = 1.0f;
        }
        return;
    }

    double vals[4] = {0.0, 0.0, 0.0, 0.0};
    double max_sample = (double)((1u << bpc) - 1u);

    if (bpc == 8) {
        size_t p = (size_t)ix * (size_t)comps;
        for (int c = 0; c < comps && c < 4; c++) {
            double s = (p + (size_t)c < row_avail) ? (double)row[p + (size_t)c] : 0.0;
            vals[c] = info->dmin[c] + (s / 255.0) * (info->dmax[c] - info->dmin[c]);
        }
    } else if (bpc == 16) {
        size_t p = (size_t)ix * (size_t)comps * 2u;
        for (int c = 0; c < comps && c < 4; c++) {
            double s = 0.0;
            if (p + (size_t)c * 2u + 1u < row_avail) {
                uint16_t v = ((uint16_t)row[p + (size_t)c * 2u] << 8) | row[p + (size_t)c * 2u + 1u];
                s = (double)v;
            }
            vals[c] = info->dmin[c] + (s / 65535.0) * (info->dmax[c] - info->dmin[c]);
        }
    } else {
        int ppb = 8 / bpc;
        uint8_t mask = (uint8_t)((1u << bpc) - 1u);
        size_t base_s = (size_t)ix * (size_t)comps;
        for (int c = 0; c < comps && c < 4; c++) {
            size_t si = base_s + (size_t)c;
            size_t bi = si / (size_t)ppb;
            double s = 0.0;
            if (bi < row_avail) {
                int shift = (ppb - 1 - (int)(si % (size_t)ppb)) * bpc;
                s = (double)((row[bi] >> shift) & mask);
            }
            vals[c] = info->dmin[c] + (s / max_sample) * (info->dmax[c] - info->dmin[c]);
        }
    }

    if (info->is_mask) {
        *out_r = info->mask_rgb[0];
        *out_g = info->mask_rgb[1];
        *out_b = info->mask_rgb[2];
        *out_a = 1.0f - bp_clampf((float)vals[0], 0.0f, 1.0f);
        return;
    }

    *out_a = 1.0f;
    if (tinta) {
        double alt[4] = {0};
        if (comps > 4) bp_pixel_muchas_tintas(row, row_avail, info, ix, tinta, alt);
        else bp_func_eval(tinta, vals, comps, alt, info->n_alt);
        memcpy(vals, alt, sizeof(vals));
    }
    switch (info->cs_type) {
        case BP_CS_GRAY:
            *out_r = *out_g = *out_b = bp_clampf((float)vals[0], 0.0f, 1.0f);
            break;
        case BP_CS_RGB:
            *out_r = bp_clampf((float)vals[0], 0.0f, 1.0f);
            *out_g = bp_clampf((float)vals[1], 0.0f, 1.0f);
            *out_b = bp_clampf((float)vals[2], 0.0f, 1.0f);
            break;
        case BP_CS_CMYK:
            bp_cmyk_to_rgb(info->cal.tintas, bp_clampf((float)vals[0], 0.0f, 1.0f),
                           bp_clampf((float)vals[1], 0.0f, 1.0f),
                           bp_clampf((float)vals[2], 0.0f, 1.0f),
                           bp_clampf((float)vals[3], 0.0f, 1.0f),
                           out_r, out_g, out_b);
            break;
        case BP_CS_LAB:
            bp_lab_to_rgb((float)vals[0], (float)vals[1], (float)vals[2], out_r, out_g, out_b);
            break;
        case BP_CS_INDEXED: {
            int idx = (int)floor(bp_clampd(vals[0], 0.0, 255.0) + 0.5);
            if (idx < 0) idx = 0;
            if (idx > info->hival) idx = info->hival;
            const uint8_t *rgb = info->palette + (size_t)idx * 3u;
            *out_r = rgb[0] / 255.0f;
            *out_g = rgb[1] / 255.0f;
            *out_b = rgb[2] / 255.0f;
            break;
        }
    }
    if (info->cal.hay) bp_imagen_cal(info, out_r, out_g, out_b);
}

static inline void bp_sample_decoded_pixel(const uint8_t *raw, size_t raw_len, size_t row_bytes,
                                           const bp_image_info *info, int64_t ix, int64_t iy,
                                           float *out_r, float *out_g, float *out_b, float *out_a) {
    bp_pixel_con_tintas(raw, raw_len, row_bytes, info, ix, iy, out_r, out_g, out_b, out_a, NULL);
}

/* La muestra s, de 8 bits, de la componente c, pasada por la curva de su canal en CMYK o con Cal. Sin integrar: en un bucle,
 * -ffast-math ordenaría de otra forma la cuenta de /Decode. */
static __attribute__((noinline)) float bp_lut_curva(const bp_image_info *info, int c, double s) {
    const double d = info->dmin[c] + (s / 255.0) * (info->dmax[c] - info->dmin[c]);
    const float v = bp_clampf((float)d, 0.0f, 1.0f);
    if (info->cal.tintas) return kripta_cmyk_perfil_lugar(info->cal.tintas, c, v);
    return info->comps == 4 ? kripta_cmyk_lugar(c, v) : kripta_cal_tabla_lineal(info->cal_tabla, c, v);
}

/* Si cada componente va de 0 a 1 o de 1 a 0. Con otro /Decode una muestra puede caer justo entre dos float; ahí se ve el orden
 * de las cuentas, que cada compilador elige en cada sitio, así que esas imágenes van sin tabla. Y de 1 a 0, la última muestra es 0
 * o casi, según ese orden, y una gamma menor que 1 lo aumenta: tampoco. */
static bool bp_decode_corriente(const bp_image_info *info) {
    for (int c = 0; c < info->comps; c++) {
        const double a = info->dmin[c], b = info->dmax[c];
        const bool empinada = info->cal.hay && !info->cal.curva[c] && info->cal.gamma[c] < 1.0f;
        if (!((a == 0.0 && b == 1.0) || (a == 1.0 && b == 0.0 && !empinada))) return false;
    }
    return true;
}

/* Llena la tabla de info para muestras leídas con tinta: con 1, 2, 4 u 8 bits y una componente, el píxel es función
 * de esa muestra (2^bpc valores); en RGB de 8 bits sin tinta ni Cal, cada canal lo es de la suya, y en CMYK o con Cal lo es la
 * curva de cada canal, que es casi toda la cuenta. Cada entrada sale
 * de bp_pixel_con_tintas con una fila de una muestra, así que la tabla da los mismos floats que la cuenta. Sin al menos
 * cuatro lecturas por valor no se llena: en una imagen diminuta costaría más que pintarla. */
static void bp_lut_muestras(bp_image_info *info, const bp_ps_func *tinta, double lecturas) {
    info->lut_tipo = 0;
    const int bpc = info->bpc;
    if (bpc > 8 || lecturas < 4.0 * (double)(1u << bpc)) return;
    float r, g, b, a;
    if (info->comps == 1 && (bpc == 1 || bpc == 2 || bpc == 4 || bpc == 8)) {
        for (unsigned s = 0; s < (1u << bpc); s++) {
            const uint8_t fila[1] = {(uint8_t)(bpc == 8 ? s : s << (8 - bpc))};
            bp_pixel_con_tintas(fila, 1, 1, info, 0, 0, &r, &g, &b, &a, tinta);
            info->lut[4 * s] = r;
            info->lut[4 * s + 1] = g;
            info->lut[4 * s + 2] = b;
            info->lut[4 * s + 3] = a;
        }
        info->lut_tipo = 1;
    } else if (info->comps == 3 && bpc == 8 && info->cs_type == BP_CS_RGB && !tinta && !info->cal.hay && !info->is_mask) {
        for (unsigned s = 0; s < 256; s++) {
            const uint8_t fila[3] = {(uint8_t)s, (uint8_t)s, (uint8_t)s};
            bp_pixel_con_tintas(fila, 3, 3, info, 0, 0, &r, &g, &b, &a, NULL);
            info->lut[s] = r;
            info->lut[256 + s] = g;
            info->lut[512 + s] = b;
        }
        info->lut_tipo = 3;
    } else if (bpc == 8 && !tinta && !info->is_mask && bp_decode_corriente(info) &&
               ((info->comps == 4 && info->cs_type == BP_CS_CMYK && !info->cal.hay) ||
                (info->comps == 3 && info->cs_type == BP_CS_RGB && info->cal.hay && !info->cal.gris &&
                 !info->cal.tablas && info->cal_tabla))) { /* un perfil de tablas no tiene curva por canal */
        for (int c = 0; c < info->comps; c++) {
            for (int m = 0; m < 256; m++) info->lut[256 * c + m] = bp_lut_curva(info, c, (double)m);
        }
        info->lut_tipo = info->comps == 4 ? 4 : 5;
    }
    info->lut_tinta = tinta;
}

/* n muestras seguidas de una imagen con las curvas de sus canales en la tabla (lut_tipo 4 y 5), a RGBA opaco. */
static void bp_fila_curvas(const bp_image_info *info, const uint8_t *p, size_t n, float *restrict o) {
    if (info->lut_tipo == 5) {
        BP_CAL_FILA(info->lut, info->cal.m, kripta_cal_tabla_srgb(info->cal_tabla), p, n, o);
        return;
    }
    for (size_t i = 0; i < n; i++, p += 4, o += 4) {
        if (i > 0 && memcmp(p, p - 4, 4) == 0) {
            memcpy(o, o - 4, 4u * sizeof(float));
            continue;
        }
        float v[4];
        for (int c = 0; c < 4; c++) v[c] = info->lut[256 * c + p[c]];
        if (info->cal.tintas) kripta_cmyk_perfil_nodos_rgb(info->cal.tintas, v, o);
        else kripta_cmyk_nodos_rgb(v, o);
        o[3] = 1.0f;
    }
}

/* bp_pixel_con_tintas de las muestras [xa, xb) de la fila iy, que están en la imagen. La que es igual que la anterior, como en
 * los fondos y los dibujos, no se vuelve a calcular. */
static void bp_fila_color(const uint8_t *raw, size_t raw_len, size_t row_bytes, const bp_image_info *info, const bp_ps_func *tinta,
                          int64_t iy, int64_t xa, int64_t xb, float *restrict o) {
    const size_t off = (size_t)iy * row_bytes, hay = off < raw_len ? raw_len - off : 0, n = (size_t)info->comps;
    const uint8_t *p = raw + (hay ? off : 0);
    const bool de_tabla = info->lut_tipo && tinta == info->lut_tinta, lut = de_tabla && info->bpc == 8;
    if (de_tabla && info->lut_tipo == 1 && info->bpc < 8 && ((size_t)xb * (size_t)info->bpc + 7u) / 8u <= hay) {
        const unsigned bpc = (unsigned)info->bpc, tope = (1u << bpc) - 1u;
        for (size_t x = (size_t)xa, bit = x * bpc; x < (size_t)xb; x++, bit += bpc, o += 4)
            memcpy(o, info->lut + 4u * ((unsigned)p[bit >> 3] >> (8u - bpc - (bit & 7u)) & tope), 4u * sizeof(float));
    } else if (lut && info->lut_tipo == 1 && (size_t)xb <= hay) {
        for (int64_t x = xa; x < xb; x++) memcpy(o + 4 * (x - xa), info->lut + 4u * p[x], 4u * sizeof(float));
    } else if (lut && info->lut_tipo == 3 && (size_t)xb * 3u <= hay) {
        for (int64_t x = xa; x < xb; x++) {
            float *d = o + 4 * (x - xa);
            d[0] = info->lut[p[3 * x]];
            d[1] = info->lut[256 + p[3 * x + 1]];
            d[2] = info->lut[512 + p[3 * x + 2]];
            d[3] = 1.0f;
        }
    } else if (BP_CURVAS_FILA && lut && info->lut_tipo >= 4 && (size_t)xb * n <= hay) {
        bp_fila_curvas(info, p + (size_t)xa * n, (size_t)(xb - xa), o);
    } else {
        const bool mirar = info->bpc == 8 && (size_t)xb * n <= hay;
        for (int64_t x = xa; x < xb; x++) {
            float *d = o + 4 * (x - xa);
            bool igual = mirar && x > xa;
            for (size_t k = (size_t)x * n; igual && k < ((size_t)x + 1) * n; k++) igual = p[k] == p[k - n];
            if (igual) memcpy(d, d - 4, 4u * sizeof(float));
            else bp_pixel_con_tintas(raw, raw_len, row_bytes, info, x, iy, &d[0], &d[1], &d[2], &d[3], tinta);
        }
    }
}

/* Muestras que lee bp_caja_de en un eje con ese paso: todas hasta 15, y desde 16, saltando, de 8 a 9. */
static double bp_caja_lecturas(double paso) {
    if (!(paso < 64.0)) return 8.0;
    const int n = (int)paso + 1, salto = n > 8 ? n / 8 : 1;
    return (double)((n + salto - 1) / salto);
}

/* ¿Se promedia la caja de muestras de cada píxel? Desde 1,5 por píxel, con margen: 300 puntos por pulgada vistos a 200 son justo esas,
 * con matrices de pocos decimales, y por el último bit un trozo de la página iría por un camino y la página entera por otro. Los que no son números, también. */
static inline bool bp_reducida(double step_x, double step_y) { return !(step_x <= 1.5001 && step_y <= 1.5001); }

/* Muestras que se leen, más o menos, para pintar mw x mh píxeles de una imagen con pasos (step_x, step_y). */
static double bp_imagen_lecturas(int mw, int mh, double step_x, double step_y) {
    const double por_px = bp_reducida(step_x, step_y) ? bp_caja_lecturas(step_x) * bp_caja_lecturas(step_y) : 1.0;
    return (double)mw * (double)mh * por_px;
}

/* Muestras que se convierten: con tabla de muestras (bp_tabla_bytes), cada una una vez, se lea las que se lea. */
static size_t bp_tabla_bytes(const bp_doc *doc, int64_t img_w, int64_t img_h, double step_x, double step_y, uint64_t dst_px);
static double bp_imagen_conversiones(const bp_doc *doc, const bp_image_info *info, int mw, int mh, double step_x,
                                     double step_y, double lecturas) {
    const bool tabla = bp_tabla_bytes(doc, info->img_w, info->img_h, step_x, step_y, (uint64_t)mw * (uint64_t)mh) > 0;
    return tabla ? (double)info->img_w * (double)info->img_h : lecturas;
}

/* Hilos para pintar mh filas que leen ese número de muestras, que es lo que se reparte. */
static int bp_imagen_hilos(int num_threads, int mh, double lecturas) {
    int mt = num_threads > 0 ? num_threads : 1;
    if (mt > mh) mt = mh;
    if (lecturas < 65536.0) mt = 1;
    if (mt > 32) mt = 32;
    return mt < 1 ? 1 : mt;
}

/* Pasar una muestra CMYK por las tablas de la imprenta (kripta_cmyk_nodos_rgb) cuesta como leer siete más, y con pocas lecturas ya
 * compensa repartir la imagen. Pero arrancar los hilos gasta procesador: solo las primeras de cada página, y entre pocos. */
#define BP_COLOR_LECTURAS 7.0
#define BP_COLOR_IMAGENES 24u
#define BP_COLOR_HILOS 4

/* Hilos para una imagen de tantas filas que por sus lecturas no se reparte, si con su color llega a desde. Cuenta las que sí. */
static int bp_imagen_hilos_color(const bp_image_info *info, int num_threads, int filas, double lecturas, double conversiones,
                                 double desde) {
    if (info->cs_type != BP_CS_CMYK || lecturas + BP_COLOR_LECTURAS * conversiones < desde) return 1;
    const int n = num_threads < BP_COLOR_HILOS ? num_threads : BP_COLOR_HILOS, hilos = n < filas ? n : filas;
    bp_cuenta *const c = bp_cuenta_hilo;
    if (hilos < 2 || !c || __atomic_load_n(&c->color_hilos, __ATOMIC_RELAXED) >= BP_COLOR_IMAGENES) return 1;
    return __atomic_fetch_add(&c->color_hilos, 1u, __ATOMIC_RELAXED) < BP_COLOR_IMAGENES ? hilos : 1;
}

typedef struct bp_norm_worker_args {
    const uint8_t *raw;
    size_t raw_len;
    size_t row_bytes;
    const bp_image_info *info;
    float *tabla; /* bp_sample_decoded_pixel de cada muestra de la imagen (RGBA, por filas), o NULL */
    bp_mat inv_ctm;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
    int dx0, dx1;
    int y_start, y_end;
    double step_x, step_y;
    const uint8_t *dentro; /* w x h de surf: los píxeles que se pintan; NULL, los de centro en la imagen */
    const struct bp_bits *bits; /* los colores de una imagen de 1 bit reducida (kripta_imagen_bits.inc), o NULL */
} bp_norm_worker_args;

/* bp_sample_decoded_pixel, leído de la tabla si la hay: la misma sujeción de (ix, iy) y los mismos valores. */
static inline void bp_norm_sample(const bp_norm_worker_args *w, int64_t ix, int64_t iy,
                                  float *out_r, float *out_g, float *out_b, float *out_a) {
    const bp_image_info *info = w->info;
    if (!w->tabla) {
        bp_sample_decoded_pixel(w->raw, w->raw_len, w->row_bytes, info, ix, iy, out_r, out_g, out_b, out_a);
        return;
    }
    if (ix < 0) ix = 0;
    if (ix >= info->img_w) ix = info->img_w - 1;
    if (iy < 0) iy = 0;
    if (iy >= info->img_h) iy = info->img_h - 1;
    const float *t = w->tabla + ((size_t)iy * (size_t)info->img_w + (size_t)ix) * 4u;
    *out_r = t[0];
    *out_g = t[1];
    *out_b = t[2];
    *out_a = t[3];
}

/* Las filas [y_start, y_end) de la tabla de muestras de w->tabla. */
static void *bp_norm_tabla_worker(void *arg) {
    bp_norm_worker_args *w = (bp_norm_worker_args *)arg;
    const bp_image_info *info = w->info;
    float *t = w->tabla + (size_t)w->y_start * (size_t)info->img_w * 4u;
    for (int64_t iy = w->y_start; iy < w->y_end; iy++, t += 4 * info->img_w)
        bp_fila_color(w->raw, w->raw_len, w->row_bytes, info, NULL, iy, 0, info->img_w, t);
    return NULL;
}

/* WebAssembly no funde sumas y productos: para dar los bits de clang en arm64, allí se escriben a las claras donde llegan al píxel. En
 * las demás plataformas, la expresión de siempre, que cada compilador funde a su manera. */
#define BP_WEB_SUMAF(s, a, b) (KRIPTA_WEB ? bp_fmaf(a, b, s) : (s) + (a) * (b))
#define BP_WEB_SP4F(a0, b0, a1, b1, a2, b2, a3, b3) \
    (KRIPTA_WEB ? bp_fmaf(a3, b3, bp_fmaf(a2, b2, bp_fmaf(a1, b1, (a0) * (b0)))) : (a0) * (b0) + (a1) * (b1) + (a2) * (b2) + (a3) * (b3))
#define BP_WEB_INVERSOF(d) (KRIPTA_WEB ? bp_fijo_f(1.0f / (d)) : 1.0f)
#define BP_WEB_ENTREF(n, d, inv) (KRIPTA_WEB ? (n) * (inv) : (n) / (d))
#define BP_WEB_MAS(a, b, c, si_no) (KRIPTA_WEB ? bp_fma(a, b, c) : (si_no))
/* bp_mat_apply de un píxel a la imagen: en un empate, el último bit decide qué muestra se lee. */
static inline void bp_a_imagen(bp_mat inv, double px, double py, double *u, double *v) {
    if (KRIPTA_WEB) {
        *u = bp_fma(inv.c, py, bp_fma(inv.a, px, inv.e));
        *v = bp_fma(inv.d, py, bp_fma(inv.b, px, inv.f));
    } else {
        bp_mat_apply(inv, px, py, u, v);
    }
}

/* Media de cnt muestras sumadas ya por su alfa; sin tinta, (r, g, b, a) se queda como estaba. */
static inline void bp_media(int cnt, float sr, float sg, float sb, float sa, float *r, float *g, float *b, float *a) {
    if (cnt > 0 && sa > 0.0f) {
        float inv_c = 1.0f / (float)cnt;
        *a = sa * inv_c;
        const float inv = BP_WEB_INVERSOF(sa); /* clang en arm64 hace una división, y no tres */
        *r = BP_WEB_ENTREF(sr, sa, inv);
        *g = BP_WEB_ENTREF(sg, sa, inv);
        *b = BP_WEB_ENTREF(sb, sa, inv);
    }
}

/* Muestras que promedia un píxel de una imagen reducida: [x0, x1) x [y0, y1), a saltos que dejan 15 por eje como
 * mucho. */
typedef struct bp_caja_muestras {
    int64_t x0, x1, y0, y1, paso_x, paso_y;
} bp_caja_muestras;

/* Con saltos, lo que se corre la muestra k-ésima en un eje. Siempre las mismas columnas y filas confundirían una trama (rayas
 * o puntos de 2 o 4 muestras) con un color liso; así, ocho k seguidas pasan por todos los restos del salto. Quien llama forma
 * k con la fila y la columna, distinta en cada eje: ni la novena fila ni un ajedrez repiten el corrimiento de otra. */
static inline int64_t bp_corrimiento(int k, int64_t paso) { return (int64_t)((unsigned)k * 5u & 7u) * paso >> 3; }

/* Una muestra que el píxel solo roza no cuenta: con el borde justo entre dos, contarla o no dependería del último bit, que en una
 * ventana de la página puede ser otro. */
#define BP_CAJA_ROCE 1e-6

static inline bp_caja_muestras bp_caja_de(double sx, double sy, double step_x, double step_y, int64_t w, int64_t h) {
    /* Una matriz casi degenerada da cajas que no caben en int64_t: se acotan un poco más allá de la imagen. */
    const double tw = (double)w + 1.0, th = (double)h + 1.0;
    int64_t ix0 = (int64_t)floor(bp_clampd(sx - 0.5 * step_x, -1.0, tw) + BP_CAJA_ROCE);
    int64_t ix1 = (int64_t)ceil(bp_clampd(sx + 0.5 * step_x, -1.0, tw) - BP_CAJA_ROCE);
    int64_t iy0 = (int64_t)floor(bp_clampd(sy - 0.5 * step_y, -1.0, th) + BP_CAJA_ROCE);
    int64_t iy1 = (int64_t)ceil(bp_clampd(sy + 0.5 * step_y, -1.0, th) - BP_CAJA_ROCE);
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > w) ix1 = w;
    if (iy1 > h) iy1 = h;
    if (ix0 >= ix1) ix1 = ix0 + 1 <= w ? ix0 + 1 : ix0;
    if (iy0 >= iy1) iy1 = iy0 + 1 <= h ? iy0 + 1 : iy0;
    return (bp_caja_muestras){ix0, ix1, iy0, iy1, (ix1 - ix0 > 8) ? (ix1 - ix0) / 8 : 1,
                              (iy1 - iy0 > 8) ? (iy1 - iy0) / 8 : 1};
}

/* ISO 32000-1, 8.9.5.3: con /Interpolate, el color de una muestra va pasando al de sus vecinas. Sin él, las plantillas y las
 * de paleta llevan el de la muestra en la que caen; las demás se reparten siempre. */
static inline bool bp_ampliada_nitida(const bp_image_info *info) {
    return !info->suave && (info->is_mask || info->cs_type == BP_CS_INDEXED);
}

/* Cada muestra es un rectángulo de su color (8.9.5.3), y cada píxel lleva la media de las que pisa, cada una por la parte que
 * pisa. Con la muestra en la que cae su centro, reducidas se perderían filas y columnas enteras, y con ellas las rayas finas de una
 * tabla o de un plano; y ampliadas, unas rayas saldrían más gordas que otras. A su tamaño da igual, y se copian. Más reducidas (de
 * 1,5 muestras por píxel) las promedia la caja. */
static inline bool bp_nitida_por_area(const bp_image_info *info, double step_x, double step_y) {
    return bp_ampliada_nitida(info) && (fabs(step_x - 1.0) > 0.001 || fabs(step_y - 1.0) > 0.001);
}

/* Una coordenada, a una millonésima de muestra: un trozo de la página la saca de otra matriz, y sin esto, con el último bit distinto,
 * un color a medio camino entre dos niveles caería en uno o en otro. */
static inline double bp_area_redonda(double x) { return floor(x * 1048576.0 + 0.5) / 1048576.0; }

/* Las muestras que pisa en un eje el píxel de centro s, de `paso` muestras (1,5 como mucho): desde *i0, y cuántas; en p, lo que
 * pesa cada una. */
static inline int bp_area_eje(double s, double paso, int64_t n, int64_t *i0, float p[3]) {
    s = bp_area_redonda(s);
    paso = bp_area_redonda(paso);
    const double a = bp_clampd(s - 0.5 * paso, 0.0, (double)n), b = bp_clampd(s + 0.5 * paso, 0.0, (double)n);
    if (!(b > a)) {
        const int64_t i = (int64_t)floor(bp_clampd(s, 0.0, (double)n));
        *i0 = i < n ? i : n - 1;
        p[0] = 1.0f;
        return 1;
    }
    int k = 0;
    *i0 = (int64_t)floor(a);
    for (int64_t i = *i0; (double)i < b && k < 3; i++, k++)
        p[k] = (float)((fmin(b, (double)(i + 1)) - fmax(a, (double)i)) / (b - a));
    return k;
}

/* La caja c a saltos: las muestras que lee, y su suma. Aparte, para que el bucle sin saltos siga siendo el corto. */
static __attribute__((noinline)) int bp_norm_saltos(const bp_norm_worker_args *w, const bp_caja_muestras *c,
                                                   float *psr, float *psg, float *psb, float *psa) {
    float sr = 0, sg = 0, sb = 0, sa = 0;
    int cnt = 0, fila = 0;
    for (int64_t y = c->y0; y < c->y1; y += c->paso_y, fila++) {
        int col = 0;
        for (int64_t x = c->x0; x < c->x1; x += c->paso_x, col++) {
            const int64_t ix = x + bp_corrimiento(fila + 2 * col, c->paso_x);
            const int64_t iy = y + bp_corrimiento(fila + 3 * col, c->paso_y);
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
            bp_norm_sample(w, ix, iy, &pr, &pg, &pb, &pa);
            sr = BP_WEB_SUMAF(sr, pr, pa);
            sg = BP_WEB_SUMAF(sg, pg, pa);
            sb = BP_WEB_SUMAF(sb, pb, pa);
            sa += pa;
            cnt++;
        }
    }
    *psr = sr;
    *psg = sg;
    *psb = sb;
    *psa = sa;
    return cnt;
}

/* La suma de una caja sin saltos leyendo la tabla de muestras (kripta_imagen_filas.inc), si bp_muestras_en_tabla. */
typedef struct bp_image_mask bp_image_mask;
static inline bool bp_muestras_en_tabla(const bp_image_info *info, const bp_ps_func *tinta, size_t raw_len, size_t row_bytes);
static int bp_caja_tabla(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, const bp_image_mask *mascara,
                         const bp_caja_muestras *c, float suma[4]);
/* La suma de una caja, con saltos o sin ellos, si bp_muestras_con_perfil. */
static inline bool bp_muestras_con_perfil(const bp_image_info *info, const bp_ps_func *tinta, size_t raw_len, size_t row_bytes);
static int bp_caja_perfil(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, const bp_image_mask *mascara,
                          const bp_caja_muestras *c, float suma[4]);

/* Lo que pisa un píxel en un eje de una imagen de 1 bit reducida (kripta_imagen_bits.inc): n muestras desde i0, y lo que no pisa de
 * la primera y de la última. */
typedef struct bp_bits_eje {
    int64_t i0;
    int32_t n, falta0, falta1;
} bp_bits_eje;
/* El píxel de centro (sx, sy). Se guarda de uno a otro, como bp_area_caja; uno: lo que vale una fila entera. */
typedef struct bp_bits_caja {
    double sx, sy;
    bp_bits_eje x, y;
    int uno;
    int64_t largo_x, largo_y;
} bp_bits_caja;
typedef struct bp_bits bp_bits;
static void bp_bits_giradas(const bp_norm_worker_args *w);
/* Los unos de una caja sin saltos, para las máscaras. */
static int bp_bits_unos(const uint8_t *raw, size_t row_bytes, const bp_caja_muestras *c, int *unos);

/* Las muestras que pisa un píxel de bp_nitida_por_area y lo que pesa cada una. Se guarda de un píxel a otro: en una imagen
 * derecha, o girada un cuarto de vuelta, uno de los dos ejes no cambia en toda la fila. */
typedef struct bp_area_caja {
    double sx, sy;
    int64_t x0, y0;
    int nx, ny;
    float qx[3], qy[3];
} bp_area_caja;

static inline void bp_area_poner(bp_area_caja *c, double sx, double sy, double paso_x, double paso_y, int64_t w, int64_t h) {
    sx = bp_area_redonda(sx);
    sy = bp_area_redonda(sy);
    if (c->nx == 0 || sx != c->sx) c->nx = bp_area_eje(sx, paso_x, w, &c->x0, c->qx);
    if (c->ny == 0 || sy != c->sy) c->ny = bp_area_eje(sy, paso_y, h, &c->y0, c->qy);
    c->sx = sx;
    c->sy = sy;
}

/* En una imagen de 1 u 8 bits por muestra, la muestra que son todas las que pisa el píxel de centro (sx, sy), y las que roza; -1 si no
 * son la misma. Es lo corriente en una página escaneada o en un mapa, y ahorra las cuentas de la caja. */
static inline int bp_area_igual(const uint8_t *raw, size_t row_bytes, int bpc, double sx, double sy, double paso_x, double paso_y, int64_t w,
                                int64_t h) {
    const double rx = 0.5 * paso_x + 1e-5, ry = 0.5 * paso_y + 1e-5; /* bp_area_redonda mueve una coordenada mucho menos */
    int64_t xa = (int64_t)(sx - rx + 8.0) - 8, xb = (int64_t)(sx + rx), ya = (int64_t)(sy - ry + 8.0) - 8, yb = (int64_t)(sy + ry);
    if (xa < 0) xa = 0;
    if (ya < 0) ya = 0;
    if (xb >= w) xb = w - 1;
    if (yb >= h) yb = h - 1;
    if (xa > xb || ya > yb || xb - xa > 7) return -1;
    const uint8_t *q = raw + (size_t)ya * row_bytes, *const fin = raw + (size_t)yb * row_bytes;
    if (bpc == 8) {
        const uint8_t una = q[xa];
        for (; q <= fin; q += row_bytes)
            for (int64_t x = xa; x <= xb; x++)
                if (q[x] != una) return -1;
        return una;
    }
    const unsigned todas = (1u << (xb - xa + 1)) - 1u;
    const int baja = 7 - (int)(xb & 7);
    unsigned y_todas = todas, alguna = 0;
    for (; q <= fin; q += row_bytes) {
        const unsigned v = ((unsigned)q[xa >> 3] << 8 | q[xb >> 3]) >> baja & todas;
        alguna |= v;
        y_todas &= v;
    }
    return !alguna ? 0 : y_todas == todas ? 1 : -1;
}

/* En una imagen de 1 bit, cuántos píxeles seguidos, desde el de centro (sx, sy) y a (dx, dy) muestras uno de otro, dx más de un veinteavo, pisan
 * solo muestras iguales, que son *una: los que caben en 57 columnas, mirando en todas las filas que tocan entre el primero y el último.
 * 0 si no se sabe. */
static inline int bp_area_tramo(const uint8_t *raw, size_t row_bytes, double sx, double sy, double dx, double dy, double paso_x, double paso_y,
                                int64_t w, int64_t h, int *una) {
    const double rx = 0.5 * paso_x + 2e-5, ry = 0.5 * paso_y + 2e-5, fin_y = sy + dy * (57.0 / dx);
    const double y0 = (sy < fin_y ? sy : fin_y) - ry, y1 = (sy < fin_y ? fin_y : sy) + ry;
    if (!(sx - rx >= 0.0 && y0 >= 0.0 && y1 < (double)h)) return 0;
    const int64_t xa = (int64_t)(sx - rx);
    const size_t en = (size_t)(xa >> 3);
    if (en + 8 > row_bytes) return 0;
    const uint8_t *q = raw + (size_t)(int64_t)y0 * row_bytes + en, *const ultima = raw + (size_t)(int64_t)y1 * row_bytes + en;
    *una = q[0] >> (7 - (xa & 7)) & 1;
    uint64_t otras = 0;
    for (; q <= ultima; q += row_bytes) {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v = v << 8 | q[i];
        otras |= *una ? ~v : v;
    }
    otras <<= xa & 7;
    int64_t iguales = otras ? __builtin_clzll(otras) : 64;
    if (iguales > 57) iguales = 57;
    if (iguales > w - xa) iguales = w - xa;
    const double caben = (double)(xa + iguales) - rx - sx;
    return caben < 0.0 ? 0 : (int)(caben / dx) + 1;
}

/* La media de esa caja leyendo la tabla de info (kripta_imagen_filas.inc), si bp_indices_en_tabla. */
static bool bp_indices_en_tabla(const bp_image_info *info, const bp_ps_func *tinta, size_t raw_len, size_t row_bytes);
static inline void bp_area_tabla(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, const bp_area_caja *c,
                                 float *r, float *g, float *b, float *a);

/* Los últimos colores de CMYK, cada uno en el sitio que le toca. Con alfa 0, el sitio está vacío. */
typedef struct bp_cmyk_visto {
    float rgba[4];
    uint32_t de;
} bp_cmyk_visto;
enum { BP_CMYK_VISTOS = 256 };

static int bp_caja_cmyk(const uint8_t *raw, size_t row_bytes, const bp_image_info *info, bp_cmyk_visto *vistos, const bp_caja_muestras *c, float suma[4]);

/* Las filas de un obrero de una imagen reducida y girada un cuarto de vuelta (kripta_imagen_filas.inc). false sin pintar nada si no se puede. */
static bool bp_cuarto_filas(const bp_norm_worker_args *n, bp_cmyk_visto *vistos, bool perfil);

static void *bp_render_normal_worker(void *arg) {
    bp_norm_worker_args *w = (bp_norm_worker_args *)arg;
    if (w->bits) {
        bp_bits_giradas(w);
        return NULL;
    }
    const bp_image_info *info = w->info;
    const bool perfil = !w->tabla && bp_muestras_con_perfil(info, NULL, w->raw_len, w->row_bytes);
    const bool en_tabla = perfil || (!w->tabla && bp_muestras_en_tabla(info, NULL, w->raw_len, w->row_bytes));
    bp_mat inv = w->inv_ctm;
    bool use_nearest = bp_ampliada_nitida(info);
    bool downsample = bp_reducida(w->step_x, w->step_y);
    const bool cmyk = downsample && !w->tabla && info->lut_tipo == 4 && !info->lut_tinta && info->img_w > 0 &&
                      w->row_bytes >= (size_t)info->img_w * 4u && (uint64_t)info->img_h <= w->raw_len / w->row_bytes;
    bp_cmyk_visto vistos[BP_CMYK_VISTOS];
    if (cmyk) memset(vistos, 0, sizeof(vistos));
    if (downsample && (cmyk || en_tabla) && bp_cuarto_filas(w, cmyk ? vistos : NULL, perfil)) return NULL;
    const bool por_area = bp_nitida_por_area(info, w->step_x, w->step_y);
    const bool indices = por_area && bp_indices_en_tabla(info, NULL, w->raw_len, w->row_bytes);
    const double dsx = inv.a * (double)info->img_w, dsy = -inv.b * (double)info->img_h;
    const bool tramos = !downsample && indices && info->bpc == 1 && dsx > 0.05 && fabs(dsy) < fmin(0.05, 0.1 * dsx);
    bp_area_caja caja = {0};
    const int en_x = info->en_x, en_y = info->en_y;
    bp_pincel pincel;
    bp_pincel_iniciar(&pincel, w->surf, info);

    for (int dy = w->y_start; dy < w->y_end; dy++) {
        double py = (double)(dy + en_y) + 0.5;
        for (int dx = w->dx0; dx < w->dx1; dx++) {
            double px = (double)(dx + en_x) + 0.5;
            double u, v;
            bp_a_imagen(inv, px, py, &u, &v);
            if (w->dentro) {
                if (!w->dentro[(size_t)dy * (size_t)w->surf->w + (size_t)dx]) continue;
                u = bp_clampd(u, 0.0, 1.0);
                v = bp_clampd(v, 0.0, 1.0);
            } else if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
                continue;
            }

            double sx = u * (double)info->img_w;
            double sy = (1.0 - v) * (double)info->img_h;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;

            int una = 0;
            const int seguidos = tramos ? bp_area_tramo(w->raw, w->row_bytes, sx, sy, dsx, dsy, w->step_x, w->step_y, info->img_w, info->img_h, &una) : 0;
            if (seguidos > 1) { /* cada uno, lo que daría bp_area_igual */
                const float *l = info->lut + 4 * una, sa = fminf(l[3], 1.0f) * w->alpha;
                const int hasta = seguidos < w->dx1 - dx ? dx + seguidos : w->dx1;
                const size_t fila = (size_t)dy * (size_t)w->surf->w;
                for (int x = dx; sa > 0.0f && x < hasta; x++)
                    if (!w->dentro || w->dentro[fila + (size_t)x]) bp_pincel_pixel(&pincel, (int)fila + x, l[0], l[1], l[2], sa, w->bm);
                dx = hasta - 1;
                continue;
            }

            if (downsample) {
                bp_caja_muestras c = bp_caja_de(sx, sy, w->step_x, w->step_y, info->img_w, info->img_h);
                float sr = 0, sg = 0, sb = 0, sa = 0;
                int cnt = 0;
                const bool salta = c.paso_x > 1 || c.paso_y > 1;
                if (salta && !perfil) {
                    cnt = bp_norm_saltos(w, &c, &sr, &sg, &sb, &sa);
                } else if (cmyk || en_tabla) {
                    float s[4];
                    cnt = cmyk ? bp_caja_cmyk(w->raw, w->row_bytes, info, vistos, &c, s)
                          : perfil ? bp_caja_perfil(w->raw, w->row_bytes, info, NULL, &c, s)
                                  : bp_caja_tabla(w->raw, w->row_bytes, info, NULL, &c, s);
                    sr = s[0], sg = s[1], sb = s[2], sa = s[3];
                }
                for (int64_t iy = c.y0; !salta && !cmyk && !en_tabla && iy < c.y1; iy++) {
                    for (int64_t ix = c.x0; ix < c.x1; ix++) {
                        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
                        bp_norm_sample(w, ix, iy, &pr, &pg, &pb, &pa);
                        sr = BP_WEB_SUMAF(sr, pr, pa);
                        sg = BP_WEB_SUMAF(sg, pg, pa);
                        sb = BP_WEB_SUMAF(sb, pb, pa);
                        sa += pa;
                        cnt++;
                    }
                }
                bp_media(cnt, sr, sg, sb, sa, &r, &g, &b, &a);
            } else if (por_area) {
                const int igual = indices && (info->bpc == 1 || info->bpc == 8)
                    ? bp_area_igual(w->raw, w->row_bytes, info->bpc, sx, sy, w->step_x, w->step_y, info->img_w, info->img_h) : -1;
                if (igual < 0) bp_area_poner(&caja, sx, sy, w->step_x, w->step_y, info->img_w, info->img_h);
                if (igual >= 0) { /* lo que daría bp_area_tabla */
                    const float *l = info->lut + 4 * igual;
                    r = l[0], g = l[1], b = l[2], a = l[3];
                } else if (indices) {
                    bp_area_tabla(w->raw, w->row_bytes, info, &caja, &r, &g, &b, &a);
                } else {
                    float sr = 0, sg = 0, sb = 0, sa = 0;
                    bool distintas = false; /* si son todas la misma, es su color, como en bp_area_tabla */
                    for (int i = 0; i < caja.nx * caja.ny; i++) {
                        const int kx = i % caja.nx, ky = i / caja.nx;
                        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
                        bp_norm_sample(w, caja.x0 + kx, caja.y0 + ky, &pr, &pg, &pb, &pa);
                        if (i == 0) r = pr, g = pg, b = pb, a = pa;
                        distintas |= pr != r || pg != g || pb != b || pa != a;
                        pa *= caja.qx[kx] * caja.qy[ky];
                        sr = BP_WEB_SUMAF(sr, pr, pa);
                        sg = BP_WEB_SUMAF(sg, pg, pa);
                        sb = BP_WEB_SUMAF(sb, pb, pa);
                        sa += pa;
                    }
                    if (distintas) {
                        a = 0.0f;
                        bp_media(1, sr, sg, sb, sa, &r, &g, &b, &a);
                    }
                }
                a = fminf(a, 1.0f);
            } else if (use_nearest) {
                int64_t ix = (int64_t)floor(sx);
                int64_t iy = (int64_t)floor(sy);
                bp_norm_sample(w, ix, iy, &r, &g, &b, &a);
            } else {
                double fx = BP_WEB_MAS(u, (double)info->img_w, -0.5, sx - 0.5);
                double fy = BP_WEB_MAS(1.0 - v, (double)info->img_h, -0.5, sy - 0.5);
                int64_t x0 = (int64_t)floor(fx);
                int64_t y0 = (int64_t)floor(fy);
                float tx = (float)(fx - (double)x0);
                float ty = (float)(fy - (double)y0);

                float r00, g00, b00, a00, r10, g10, b10, a10;
                float r01, g01, b01, a01, r11, g11, b11, a11;
                bp_norm_sample(w, x0,     y0,     &r00, &g00, &b00, &a00);
                bp_norm_sample(w, x0 + 1, y0,     &r10, &g10, &b10, &a10);
                bp_norm_sample(w, x0,     y0 + 1, &r01, &g01, &b01, &a01);
                bp_norm_sample(w, x0 + 1, y0 + 1, &r11, &g11, &b11, &a11);

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;
                r = BP_WEB_SP4F(r00, w00, r10, w10, r01, w01, r11, w11);
                g = BP_WEB_SP4F(g00, w00, g10, w10, g01, w01, g11, w11);
                b = BP_WEB_SP4F(b00, w00, b10, w10, b01, w01, b11, w11);
                a = BP_WEB_SP4F(a00, w00, a10, w10, a01, w01, a11, w11);
            }

            float sa = a * w->alpha;
            if (sa > 0.0f) {
                bp_pincel_pixel(&pincel, dy * w->surf->w + dx, r, g, b, sa, w->bm);
            }
        }
    }
    bp_pincel_vaciar(&pincel);
    return NULL;
}

/* Máscaras de imagen: /SMask, /Mask plantilla y /Mask clave de color
 * Procedencia: kret-pdf-engine, etiqueta arena-5f0974a (no0bie, AGPL-3.0), src/flujos/bp_stream.c: bp_image_mask,
 * bp_free_image_mask, bp_load_image_mask, bp_smask_alpha, bp_colorkey_masked y el bucle de
 * bp_render_normal_worker con máscara (aquí bp_render_masked_worker). Adaptación de Kripta Studios
 * (2026-12-20): sin ICC ni rejilla reducida (la rejilla de muestras es la decodificada); la máscara
 * suave sin /ColorSpace se lee como DeviceGray de una componente; las imágenes sin máscara van por
 * bp_render_normal_worker. */

#include "imagen/kripta_imagen_guardada.inc"

struct bp_image_mask {
    uint8_t *raw;
    size_t raw_len;
    size_t row_bytes;
    bp_image_info info;
    struct bp_img_guardada *de; /* de quién es raw, si no es suya */
    bool stencil;      /* true for an /ImageMask stencil: alpha = 1 - sample */
    bool dos; /* de 1 bit, entera, y sus dos valores son 0 y 1: el alfa de una caja es contar bits */
};

static void bp_free_image_mask(bp_image_mask *mask) {
    if (!mask || !mask->raw) return;
    if (mask->de) bp_img_dejar(mask->de);
    else free(mask->raw);
    mask->raw = NULL;
}

/* Decode and normalize an image mask stream. Returns false (leaving the mask empty) if the stream is missing,
 * malformed or undecodable, in which case the image is rendered unmasked. Only the samples in caja are needed. */
static bool bp_load_image_mask(bp_doc *doc, bp_arena *arena, const bp_val *mask_stm,
                               bool stencil, const double caja[4], int hilos, bp_image_mask *mask) {
    memset(mask, 0, sizeof(*mask));
    if (!mask_stm || mask_stm->type != BP_VAL_STREAM) return false;
    bp_image_info mi;
    if (!bp_parse_image_info(doc, arena, mask_stm, &mi)) return false;
    mi.cal.hay = false; /* una máscara no lleva color */
    bool use_stencil = stencil && mi.is_mask;
    bp_muestras m;
    if (!bp_muestras_de(doc, arena, mask_stm, &mi, true, false, hilos, 0, &m)) return false;
    if (mi.is_dct) {
        mi.img_w = m.w;
        mi.img_h = m.h;
        mi.bpc = 8;
    } else if (mi.is_jpx) {
        mi.sin_cs = false; /* una componente, diga lo que diga */
        mi.comps = 1;
        mi.cs_type = BP_CS_GRAY;
        if (!bp_muestras_jpx(doc, arena, mask_stm, &mi, UINT32_MAX, UINT32_MAX, caja, hilos, NULL, &m)) return false;
    }
    if (!use_stencil) { /* soft masks are single-component DeviceGray images */
        mi.is_mask = false;
        mi.cs_type = BP_CS_GRAY;
        mi.comps = 1;
        mi.dmin[0] = 0.0;
        mi.dmax[0] = 1.0;
        bp_val *dv = bp_dict_get_resolved(doc, arena, mask_stm->u.stream.dict, "Decode");
        if (dv && dv->type == BP_VAL_ARRAY && dv->u.arr.len >= 2) {
            mi.dmin[0] = bp_val_num(bp_resolve(doc, arena, dv->u.arr.items[0]), 0.0);
            mi.dmax[0] = bp_val_num(bp_resolve(doc, arena, dv->u.arr.items[1]), 1.0);
        }
    }
    mask->raw = m.px;
    mask->raw_len = m.n;
    mask->de = m.de;
    mask->row_bytes = ((size_t)mi.img_w * (size_t)mi.comps * (size_t)mi.bpc + 7u) / 8u;
    bp_lut_muestras(&mi, NULL, (double)mi.img_w * (double)mi.img_h); /* bp_smask_alpha la lee sin tinta */
    mask->info = mi;
    mask->stencil = use_stencil;
    const float *l = mi.lut + (use_stencil ? 3 : 0);
    mask->dos = mi.bpc == 1 && mi.comps == 1 && mi.lut_tipo == 1 && mi.img_h > 0 && mask->row_bytes > 0 &&
                (uint64_t)mi.img_h <= mask->raw_len / mask->row_bytes && ((l[0] <= 0.0f && l[4] >= 1.0f) || (l[0] >= 1.0f && l[4] <= 0.0f));
    return true;
}

static inline float bp_smask_alpha(const bp_image_mask *mask,
                                   int64_t main_w, int64_t main_h,
                                   int64_t ix, int64_t iy) {
    if (!mask || !mask->raw || !mask->info.img_w || !mask->info.img_h) return 1.0f;
    if (main_w <= 0 || main_h <= 0) return 1.0f;
    if (ix < 0) ix = 0;
    else if (ix >= main_w) ix = main_w - 1;
    if (iy < 0) iy = 0;
    else if (iy >= main_h) iy = main_h - 1;
    int64_t mx = ix, my = iy;
    if (mask->info.img_w != main_w) {
        mx = (int64_t)floor(((double)ix + 0.5) * (double)mask->info.img_w / (double)main_w);
    }
    if (mask->info.img_h != main_h) {
        my = (int64_t)floor(((double)iy + 0.5) * (double)mask->info.img_h / (double)main_h);
    }
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
    bp_sample_decoded_pixel(mask->raw, mask->raw_len, mask->row_bytes, &mask->info,
                            mx, my, &r, &g, &b, &a);
    return bp_clampf(mask->stencil ? a : r, 0.0f, 1.0f);
}

/* ¿Está el alfa de todas las muestras de la máscara en su tabla? */
static inline bool bp_mascara_en_tabla(const bp_image_mask *m) {
    const bp_image_info *i = &m->info;
    return m->raw && i->lut_tipo == 1 && !i->lut_tinta && i->bpc == 8 && i->img_w > 0 && m->row_bytes >= (size_t)i->img_w &&
           (uint64_t)i->img_h <= m->raw_len / m->row_bytes;
}

/* Las filas [y0, y1) de bp_quitar_matte. */
typedef struct bp_matte_tarea {
    uint8_t *px;
    size_t hay; /* píxeles que trae la imagen */
    const bp_image_mask *mask;
    const double *mezcla;
    int64_t w, h, y0, y1;
    int comps;
} bp_matte_tarea;

static void *bp_matte_obrero(void *arg) {
    const bp_matte_tarea *t = (const bp_matte_tarea *)arg;
    const bp_image_mask *mask = t->mask;
    const double *mezcla = t->mezcla;
    const int comps = t->comps;
    const bool tabla = bp_mascara_en_tabla(mask);
    float alfa[256];
    for (int s = 0; tabla && s < 256; s++) alfa[s] = bp_clampf(mask->info.lut[4 * s + (mask->stencil ? 3 : 0)], 0.0f, 1.0f);
    /* lo corriente es que casi todo sea opaco o no se vea, y ahí no hay nada que quitar: se pasa de ocho en ocho */
    const bool nada0 = tabla && (alfa[0] <= 0.0f || alfa[0] >= 1.0f), nada255 = tabla && (alfa[255] <= 0.0f || alfa[255] >= 1.0f);
    for (int64_t y = t->y0; y < t->y1; y++) {
        const size_t antes = (size_t)y * (size_t)t->w;
        if (antes >= t->hay) break;
        const int64_t n = t->hay - antes < (size_t)t->w ? (int64_t)(t->hay - antes) : t->w;
        const uint8_t *q = tabla ? mask->raw + (size_t)y * mask->row_bytes : NULL;
        for (int64_t x = 0; x < n; x++) {
            if (q) {
                uint64_t ocho;
                while (x + 8 <= n && (memcpy(&ocho, q + x, sizeof(ocho)), (ocho == 0 && nada0) || (ocho == UINT64_MAX && nada255))) x += 8;
                if (x >= n) break;
            }
            const float a = q ? alfa[q[x]] : bp_smask_alpha(mask, t->w, t->h, x, y);
            if (a <= 0.0f || a >= 1.0f) continue;
            uint8_t *p = t->px + (antes + (size_t)x) * (size_t)comps;
            for (int c = 0; c < comps; c++)
                p[c] = (uint8_t)(bp_clampd(mezcla[c] + (p[c] - mezcla[c]) / a, 0.0, 255.0) + 0.5);
        }
    }
    return NULL;
}

/* Una imagen cuya /SMask trae /Matte viene ya mezclada con ese color: c' = m + alfa * (c - m). Deja en sus muestras el color
 * sin mezclar (ISO 32000-1, 11.6.5.3), en 8 bits; *pixels cambia de memoria si venía en otros. m son las n componentes de
 * /Matte. La norma pide que imagen y máscara midan lo mismo: si no, no se toca, ni tampoco en Indexed, donde no se puede. */
static void bp_quitar_matte(bp_image_info *info, uint8_t **pixels, size_t *len, const bp_image_mask *mask, const double *m, int n,
                            int num_threads) {
    const int64_t w = info->img_w, h = info->img_h;
    const int comps = info->comps;
    if (mask->info.img_w != w || mask->info.img_h != h || info->cs_type == BP_CS_INDEXED || (n != comps && n != 1)) return;
    if (info->bpc != 8) {
        const size_t fila = ((size_t)w * (size_t)comps * (size_t)info->bpc + 7u) / 8u, nueva = (size_t)w * (size_t)comps;
        uint8_t *q = (uint8_t *)calloc((size_t)h, nueva);
        if (!q) return;
        const double tope = (double)((1u << info->bpc) - 1u);
        for (size_t y = 0; y < (size_t)h && y * fila < *len; y++) {
            for (size_t i = 0; i < nueva; i++)
                q[y * nueva + i] = (uint8_t)(bp_muestra_cruda(*pixels + y * fila, *len - y * fila, info->bpc, i) / tope * 255.0 + 0.5);
        }
        free(*pixels);
        *pixels = q;
        *len = (size_t)h * nueva;
        info->bpc = 8;
    }
    double mezcla[BP_CS_ESPECIAL_MAX]; /* /Matte, en la escala de las muestras */
    for (int c = 0; c < comps; c++) {
        const double ancho = info->dmax[c] - info->dmin[c];
        if (ancho == 0.0) return;
        mezcla[c] = (m[n == 1 ? 0 : c] - info->dmin[c]) / ancho * 255.0;
    }
    bp_matte_tarea ta[32];
    const int nt = bp_imagen_hilos(num_threads, h < 32 ? (int)h : 32, (double)w * (double)h);
    for (int t = 0; t < nt; t++)
        ta[t] = (bp_matte_tarea){*pixels, *len / (size_t)comps, mask, mezcla, w, h, h * t / nt, h * (t + 1) / nt, comps};
    bp_lanzar(bp_matte_obrero, ta, sizeof(ta[0]), nt);
}

/* True when the source sample at (ix, iy) matches a colour-key /Mask array. Ranges are compared with raw
 * component sample values (before /Decode and colour conversion), as PDF colour key masking requires. */
static inline bool bp_colorkey_masked(const uint8_t *raw, size_t raw_len, size_t row_bytes,
                                      const bp_image_info *info, const double *ranges,
                                      int64_t ix, int64_t iy) {
    if (!ranges || !raw || info->comps <= 0 || info->comps > BP_CS_ESPECIAL_MAX) return false;
    if (ix < 0) ix = 0;
    else if (ix >= info->img_w) ix = info->img_w - 1;
    if (iy < 0) iy = 0;
    else if (iy >= info->img_h) iy = info->img_h - 1;
    size_t row_off = (size_t)iy * row_bytes;
    if (row_off >= raw_len) return false;
    const uint8_t *row = raw + row_off;
    size_t row_avail = raw_len - row_off;
    int comps = info->comps;
    int bpc = info->bpc;
    if (bpc == 8) {
        size_t p = (size_t)ix * (size_t)comps;
        for (int c = 0; c < comps; c++) {
            double v = (p + (size_t)c < row_avail) ? (double)row[p + (size_t)c] : 0.0;
            if (v < ranges[c * 2] || v > ranges[c * 2 + 1]) return false;
        }
        return true;
    }
    if (bpc == 16) {
        size_t p = (size_t)ix * (size_t)comps * 2u;
        for (int c = 0; c < comps; c++) {
            double v = 0.0;
            if (p + (size_t)c * 2u + 1u < row_avail) {
                v = (double)(((uint16_t)row[p + (size_t)c * 2u] << 8) |
                             row[p + (size_t)c * 2u + 1u]);
            }
            if (v < ranges[c * 2] || v > ranges[c * 2 + 1]) return false;
        }
        return true;
    }
    int ppb = 8 / bpc;
    uint8_t mask = (uint8_t)((1u << bpc) - 1u);
    size_t base_s = (size_t)ix * (size_t)comps;
    for (int c = 0; c < comps; c++) {
        size_t si = base_s + (size_t)c;
        size_t bi = si / (size_t)ppb;
        double v = 0.0;
        if (bi < row_avail) {
            int shift = (ppb - 1 - (int)(si % (size_t)ppb)) * bpc;
            v = (double)((row[bi] >> shift) & mask);
        }
        if (v < ranges[c * 2] || v > ranges[c * 2 + 1]) return false;
    }
    return true;
}

typedef struct bp_mask_worker_args {
    const uint8_t *raw;
    size_t raw_len;
    size_t row_bytes;
    const bp_image_info *info;
    int64_t native_w, native_h;
    const bp_image_mask *smask;
    const bp_image_mask *fina; /* en vez de smask, si no mide lo mismo que la imagen (bp_mask_fina) */
    const double *colorkey;
    float *tabla; /* bp_mask_muestra de cada muestra de la imagen (RGBA, por filas), o NULL */
    bp_mat inv_ctm;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
    int dx0, dx1;
    int y_start, y_end;
    double step_x, step_y;
    const uint8_t *dentro; /* w x h de surf: los píxeles que se pintan; NULL, los de centro en la imagen */
} bp_mask_worker_args;

static inline void bp_mask_sample(const bp_mask_worker_args *w, int64_t ix, int64_t iy,
                                  float *r, float *g, float *b, float *a) {
    bp_pixel_con_tintas(w->raw, w->raw_len, w->row_bytes, w->info, ix, iy, r, g, b, a, w->info->tinta);
}

/* Una muestra con su máscara, como la usa el bilineal de bp_render_masked_worker: el alfa por el de /SMask o
 * /Mask plantilla, y a cero si la clave de color la enmascara. */
static inline void bp_mask_muestra(const bp_mask_worker_args *w, int64_t ix, int64_t iy,
                                   float *r, float *g, float *b, float *a) {
    bp_mask_sample(w, ix, iy, r, g, b, a);
    if (w->smask && w->smask->raw) *a *= bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
    if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, w->info, w->colorkey, ix, iy))
        *a = 0.0f;
}

/* bp_mask_muestra leída de la tabla, con la misma sujeción de (ix, iy) a la imagen. */
static inline void bp_mask_tabla_leer(const bp_mask_worker_args *w, int64_t ix, int64_t iy,
                                      float *r, float *g, float *b, float *a) {
    if (ix < 0) ix = 0;
    if (ix >= w->native_w) ix = w->native_w - 1;
    if (iy < 0) iy = 0;
    if (iy >= w->native_h) iy = w->native_h - 1;
    const float *t = w->tabla + ((size_t)iy * (size_t)w->native_w + (size_t)ix) * 4u;
    *r = t[0];
    *g = t[1];
    *b = t[2];
    *a = t[3];
}

/* ¿Es cada píxel una entrada de la tabla de info, sin máscara de ninguna clase? */
static bool bp_mask_indices(const bp_mask_worker_args *w) {
    return !w->smask && !w->colorkey && !w->fina && w->native_w == w->info->img_w && w->native_h == w->info->img_h &&
           bp_indices_en_tabla(w->info, w->info->tinta, w->raw_len, w->row_bytes);
}

/* Las filas [y_start, y_end) de la tabla de w->tabla. */
static void *bp_mask_tabla_worker(void *arg) {
    bp_mask_worker_args *w = (bp_mask_worker_args *)arg;
    float *t = w->tabla + (size_t)w->y_start * (size_t)w->native_w * 4u;
    for (int64_t iy = w->y_start; iy < w->y_end; iy++) {
        for (int64_t ix = 0; ix < w->native_w; ix++, t += 4) bp_mask_muestra(w, ix, iy, &t[0], &t[1], &t[2], &t[3]);
    }
    return NULL;
}

/* La máscara de otras medidas, sin reducir, ¿da en cada píxel la muestra en la que cae? Una más basta que la imagen va a escalones, como
 * cuando se leía por las muestras de la imagen. */
static inline bool bp_fina_escalones(const bp_mask_worker_args *w) {
    const bp_image_info *i = &w->fina->info;
    return (i->img_w <= w->native_w && i->img_h <= w->native_h && !i->suave) || bp_ampliada_nitida(i);
}

static inline int64_t bp_sujetar(int64_t i, int64_t n) { return i < 0 ? 0 : i >= n ? n - 1 : i; }

/* Las muestras [xa, xb] de la fila y de una máscara de 1 bit (m->dos), ocho como mucho: un uno por cada una que se pinta, la última
 * en el bit 0. */
static inline unsigned bp_fina_bits(const bp_image_mask *m, int64_t xa, int64_t xb, int64_t y) {
    const uint8_t *q = m->raw + (size_t)y * m->row_bytes;
    const unsigned v = ((unsigned)q[xa >> 3] << 8 | q[xb >> 3]) >> (7 - (int)(xb & 7));
    return (m->info.lut[m->stencil ? 3 : 0] > 0.0f ? ~v : v) & ((1u << (xb - xa + 1)) - 1u);
}

static inline float bp_fina_area(const float *qx, int nx, const float *qy, int ny, const float *const fila[3]);

/* El alfa en (u, v) de una máscara con otras medidas que la imagen, leída en su propia rejilla (8.9.6.3 y 11.6.5.3: las dos
 * llenan el mismo cuadrado unidad). Por las muestras de la imagen se perdería el detalle de una más fina, y los bordes de
 * una más basta caerían donde no son. */
static float bp_mask_fina(const bp_mask_worker_args *w, double u, double v) {
    const bp_image_mask *m = w->fina;
    const int64_t mw = m->info.img_w, mh = m->info.img_h;
    const double sx = u * (double)mw, sy = (1.0 - v) * (double)mh;
    const double paso_x = w->step_x * (double)mw / (double)w->native_w;
    const double paso_y = w->step_y * (double)mh / (double)w->native_h;
    if (bp_reducida(paso_x, paso_y)) {
        const bp_caja_muestras c = bp_caja_de(sx, sy, paso_x, paso_y, mw, mh);
        float suma = 0.0f;
        const bool salta = c.paso_x > 1 || c.paso_y > 1;
        int cnt = 0, fila = 0;
        if (!salta && m->dos) { /* la suma de unos y ceros es exacta */
            int unos;
            cnt = bp_bits_unos(m->raw, m->row_bytes, &c, &unos);
            if (m->info.lut[m->stencil ? 3 : 0] > 0.0f) unos = cnt - unos;
            return cnt ? (float)unos / (float)cnt : 0.0f;
        }
        if (!salta && bp_mascara_en_tabla(m)) { /* las mismas sumas y en su orden, sin mirar en cada muestra lo que vale para todas */
            const float *alfa = m->info.lut + (m->stencil ? 3 : 0);
            for (int64_t iy = c.y0; iy < c.y1; iy++) {
                const uint8_t *q = m->raw + (size_t)iy * m->row_bytes;
                for (int64_t ix = c.x0; ix < c.x1; ix++, cnt++) {
                    suma += bp_clampf(alfa[4u * q[ix]], 0.0f, 1.0f);
                    BP_FILAS_FIJAR(suma);
                }
            }
            return cnt ? suma / (float)cnt : 0.0f;
        }
        for (int64_t iy = c.y0; iy < c.y1; iy += c.paso_y, fila++) {
            int col = 0;
            for (int64_t ix = c.x0; ix < c.x1; ix += c.paso_x, cnt++, col++)
                suma += !salta ? bp_smask_alpha(m, mw, mh, ix, iy)
                               : bp_smask_alpha(m, mw, mh, ix + bp_corrimiento(fila + 2 * col, c.paso_x),
                                                iy + bp_corrimiento(fila + 3 * col, c.paso_y));
        }
        return cnt ? suma / (float)cnt : 0.0f;
    }
    if (bp_nitida_por_area(&m->info, paso_x, paso_y)) {
        float qx[3], qy[3], suma = 0.0f;
        int64_t x0, y0;
        if (m->dos) { /* si no se pinta ninguna de las que pisa, ni de las que roza, no hay nada que repartir */
            const double rx = 0.5 * paso_x + 1e-5, ry = 0.5 * paso_y + 1e-5;
            const int64_t xa = bp_sujetar((int64_t)floor(sx - rx), mw), xb = bp_sujetar((int64_t)floor(sx + rx), mw);
            const int64_t yb = bp_sujetar((int64_t)floor(sy + ry), mh);
            unsigned hay = 0;
            for (int64_t y = bp_sujetar((int64_t)floor(sy - ry), mh); y <= yb; y++) hay |= bp_fina_bits(m, xa, xb, y);
            if (!hay) return 0.0f;
        }
        const int nx = bp_area_eje(sx, paso_x, mw, &x0, qx), ny = bp_area_eje(sy, paso_y, mh, &y0, qy);
        if (m->dos && BP_SUMA4_ORDEN != 0) {
            float f[3][3];
            for (int j = 0; j < ny; j++) {
                const unsigned b = bp_fina_bits(m, x0, x0 + nx - 1, y0 + j);
                for (int i = 0; i < nx; i++) f[j][i] = (float)(b >> (nx - 1 - i) & 1u);
            }
            return bp_fina_area(qx, nx, qy, ny, (const float *const[3]){f[0], f[1], f[2]});
        }
        for (int i = 0; i < nx * ny; i++) suma += qx[i % nx] * qy[i / nx] * bp_smask_alpha(m, mw, mh, x0 + i % nx, y0 + i / nx);
        return fminf(suma, 1.0f);
    }
    if (bp_fina_escalones(w)) return bp_smask_alpha(m, mw, mh, (int64_t)floor(sx), (int64_t)floor(sy));
    const double fx = BP_WEB_MAS(u, (double)mw, -0.5, sx - 0.5), fy = BP_WEB_MAS(1.0 - v, (double)mh, -0.5, sy - 0.5);
    const int64_t x0 = (int64_t)floor(fx), y0 = (int64_t)floor(fy);
    const float tx = (float)(fx - (double)x0), ty = (float)(fy - (double)y0);
    const float a00 = bp_smask_alpha(m, mw, mh, x0, y0), a10 = bp_smask_alpha(m, mw, mh, x0 + 1, y0);
    const float a01 = bp_smask_alpha(m, mw, mh, x0, y0 + 1), a11 = bp_smask_alpha(m, mw, mh, x0 + 1, y0 + 1);
    return (1.0f - ty) * ((1.0f - tx) * a00 + tx * a10) + ty * ((1.0f - tx) * a01 + tx * a11);
}

/* El bilineal entre muestras que se pintan y muestras que no (ISO 32000-1, 8.9.6.4: con clave de color, la muestra cuyo
 * color cae en los rangos no se pinta). m[i] es una muestra con su peso por su alfa en m[i][3]. Lo que se reparte entre
 * unas y otras es cuánto se pinta, el alfa; el color es el de las que se pintan, cada una con su peso: una muestra
 * enmascarada no tiene color que dar a sus vecinas. */
static inline void bp_bilineal_pintadas(const float m[4][4], float *r, float *g, float *b, float *a) {
    const float s = m[0][3] + m[1][3] + m[2][3] + m[3][3];
    *a = s;
    if (!(s > 0.0f)) return;
    *r = (m[0][0] * m[0][3] + m[1][0] * m[1][3] + m[2][0] * m[2][3] + m[3][0] * m[3][3]) / s;
    *g = (m[0][1] * m[0][3] + m[1][1] * m[1][3] + m[2][1] * m[2][3] + m[3][1] * m[3][3]) / s;
    *b = (m[0][2] * m[0][3] + m[1][2] * m[1][3] + m[2][2] * m[2][3] + m[3][2] * m[3][3]) / s;
}

/* Como bp_norm_saltos, con su máscara. */
static __attribute__((noinline)) int bp_mask_saltos(const bp_mask_worker_args *w, const bp_caja_muestras *c,
                                                   float *psr, float *psg, float *psb, float *psa) {
    const bp_image_info *info = w->info;
    float sr = 0, sg = 0, sb = 0, sa = 0;
    int cnt = 0, fila = 0;
    for (int64_t y = c->y0; y < c->y1; y += c->paso_y, fila++) {
        int col = 0;
        for (int64_t x = c->x0; x < c->x1; x += c->paso_x, col++) {
            const int64_t ix = x + bp_corrimiento(fila + 2 * col, c->paso_x);
            const int64_t iy = y + bp_corrimiento(fila + 3 * col, c->paso_y);
            float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
            bp_mask_sample(w, ix, iy, &pr, &pg, &pb, &pa);
            float ma = bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
            if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info,
                                                  w->colorkey, ix, iy)) ma = 0.0f;
            sr = BP_WEB_SUMAF(sr, pr * pa, ma);
            sg = BP_WEB_SUMAF(sg, pg * pa, ma);
            sb = BP_WEB_SUMAF(sb, pb * pa, ma);
            sa = BP_WEB_SUMAF(sa, pa, ma);
            cnt++;
        }
    }
    *psr = sr;
    *psg = sg;
    *psb = sb;
    *psa = sa;
    return cnt;
}

/* Imágenes con /SMask, plantilla o clave de color; nunca una ImageMask, a la que quien llama no se las lee. */
static void *bp_render_masked_worker(void *arg) {
    bp_mask_worker_args *w = (bp_mask_worker_args *)arg;
    const bp_image_info *info = w->info;
    const bp_image_mask *mascara = w->smask && w->smask->raw ? w->smask : NULL;
    /* Con las curvas de CMYK y Cal, no: aquí el compilador junta el alfa con la cuenta del color, y no saldría lo mismo. */
    const bool con_perfil = bp_muestras_con_perfil(info, info->tinta, w->raw_len, w->row_bytes);
    const bool en_tabla = !w->colorkey &&
                          (con_perfil || (info->lut_tipo <= 3 && bp_muestras_en_tabla(info, info->tinta, w->raw_len, w->row_bytes))) &&
                          (!mascara || (mascara->info.img_w == w->native_w && mascara->info.img_h == w->native_h &&
                                        bp_mascara_en_tabla(mascara)));
    const bool perfil = con_perfil && en_tabla;
    bp_mat inv = w->inv_ctm;
    bool use_nearest = bp_ampliada_nitida(info);
    bool downsample = bp_reducida(w->step_x, w->step_y);
    const bool por_area = bp_nitida_por_area(info, w->step_x, w->step_y);
    const bool indices = por_area && bp_mask_indices(w);
    /* ¿Están la muestra de la imagen y la de su máscara, si es de su medida, en sus tablas? */
    const bool una = por_area && !w->colorkey && (info->bpc == 1 || info->bpc == 8) && w->native_w == info->img_w && w->native_h == info->img_h &&
                     bp_indices_en_tabla(info, info->tinta, w->raw_len, w->row_bytes) &&
                     (!mascara || (mascara->info.img_w == w->native_w && mascara->info.img_h == w->native_h && bp_mascara_en_tabla(mascara)));
    bp_area_caja caja = {0};
    const int en_x = info->en_x, en_y = info->en_y;
    bp_pincel pincel;
    bp_pincel_iniciar(&pincel, w->surf, info);

    for (int dy = w->y_start; dy < w->y_end; dy++) {
        double py = (double)(dy + en_y) + 0.5;
        /* Lo que no depende de la columna, ya redondeado: un borde que cae justo en el centro de una fila la pinta aquí
         * si la pintan bp_imagen_filas y bp_paleta_reducida, que la calculan así. */
        double ku = BP_WEB_MAS(inv.c, py, inv.e, inv.c * py + inv.e), kv = BP_WEB_MAS(inv.d, py, inv.f, inv.d * py + inv.f);
        BP_FILAS_FIJAR(ku);
        BP_FILAS_FIJAR(kv);
        for (int dx = w->dx0; dx < w->dx1; dx++) {
            double px = (double)(dx + en_x) + 0.5;
            double u = BP_WEB_MAS(inv.a, px, ku, inv.a * px + ku), v = BP_WEB_MAS(inv.b, px, kv, inv.b * px + kv);
            if (w->dentro) {
                if (!w->dentro[(size_t)dy * (size_t)w->surf->w + (size_t)dx]) continue;
                u = bp_clampd(u, 0.0, 1.0);
                v = bp_clampd(v, 0.0, 1.0);
            } else if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) {
                continue;
            }

            double sx = u * (double)w->native_w;
            double sy = (1.0 - v) * (double)w->native_h;
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;

            if (downsample) {
                bp_caja_muestras c = bp_caja_de(sx, sy, w->step_x, w->step_y, w->native_w, w->native_h);
                float sr = 0, sg = 0, sb = 0, sa = 0;
                int cnt = 0;
                const bool salta = c.paso_x > 1 || c.paso_y > 1;
                if (salta && !perfil) {
                    cnt = bp_mask_saltos(w, &c, &sr, &sg, &sb, &sa);
                } else if (en_tabla) {
                    float s[4];
                    cnt = (perfil ? bp_caja_perfil : bp_caja_tabla)(w->raw, w->row_bytes, info, mascara, &c, s);
                    sr = s[0], sg = s[1], sb = s[2], sa = s[3];
                }
                for (int64_t iy = c.y0; !salta && !en_tabla && iy < c.y1; iy++) {
                    for (int64_t ix = c.x0; ix < c.x1; ix++) {
                        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
                        bp_mask_sample(w, ix, iy, &pr, &pg, &pb, &pa);
                        float ma = bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
                        if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info,
                                                              w->colorkey, ix, iy)) ma = 0.0f;
                        sr = BP_WEB_SUMAF(sr, pr * pa, ma);
                        sg = BP_WEB_SUMAF(sg, pg * pa, ma);
                        sb = BP_WEB_SUMAF(sb, pb * pa, ma);
                        sa = BP_WEB_SUMAF(sa, pa, ma);
                        cnt++;
                    }
                }
                bp_media(cnt, sr, sg, sb, sa, &r, &g, &b, &a);
            } else if (por_area) {
                if (una) { /* lo que saldría abajo: nada si no se pinta ninguna, y si son todas la misma, su color */
                    float alfa = 1.0f;
                    int q = 0;
                    if (mascara) {
                        q = bp_area_igual(mascara->raw, mascara->row_bytes, 8, sx, sy, w->step_x, w->step_y, w->native_w, w->native_h);
                        if (q >= 0) alfa = bp_clampf(mascara->info.lut[4 * q + (mascara->stencil ? 3 : 0)], 0.0f, 1.0f);
                        if (!(alfa > 0.0f)) continue;
                    }
                    const int igual = q < 0 ? -1 : bp_area_igual(w->raw, w->row_bytes, info->bpc, sx, sy, w->step_x, w->step_y, w->native_w, w->native_h);
                    if (igual >= 0) {
                        const float *l = info->lut + 4 * igual;
                        r = l[0], g = l[1], b = l[2], a = l[3];
                        a *= alfa;
                        goto hecho;
                    }
                }
                bp_area_poner(&caja, sx, sy, w->step_x, w->step_y, w->native_w, w->native_h);
                if (indices) {
                    bp_area_tabla(w->raw, w->row_bytes, info, &caja, &r, &g, &b, &a);
                } else {
                    float sr = 0, sg = 0, sb = 0, sa = 0;
                    bool distintas = false; /* si son todas la misma, es su color, como en bp_area_tabla */
                    for (int i = 0; i < caja.nx * caja.ny; i++) {
                        const int kx = i % caja.nx, ky = i / caja.nx;
                        float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;
                        if (w->tabla) bp_mask_tabla_leer(w, caja.x0 + kx, caja.y0 + ky, &pr, &pg, &pb, &pa);
                        else bp_mask_muestra(w, caja.x0 + kx, caja.y0 + ky, &pr, &pg, &pb, &pa);
                        if (i == 0) r = pr, g = pg, b = pb, a = pa;
                        distintas |= pr != r || pg != g || pb != b || pa != a;
                        pa *= caja.qx[kx] * caja.qy[ky];
                        sr = BP_WEB_SUMAF(sr, pr, pa);
                        sg = BP_WEB_SUMAF(sg, pg, pa);
                        sb = BP_WEB_SUMAF(sb, pb, pa);
                        sa += pa;
                    }
                    if (distintas) {
                        a = 0.0f;
                        bp_media(1, sr, sg, sb, sa, &r, &g, &b, &a);
                    }
                }
            hecho:
                a = fminf(a, 1.0f);
            } else if (use_nearest) {
                int64_t ix = (int64_t)floor(sx);
                int64_t iy = (int64_t)floor(sy);
                if (w->tabla) {
                    bp_mask_tabla_leer(w, ix, iy, &r, &g, &b, &a);
                } else {
                    bp_mask_sample(w, ix, iy, &r, &g, &b, &a);
                    a *= bp_smask_alpha(w->smask, w->native_w, w->native_h, ix, iy);
                    if (w->colorkey && bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info,
                                                          w->colorkey, ix, iy)) a = 0.0f;
                }
            } else if (w->tabla) {
                double fx = BP_WEB_MAS(u, (double)w->native_w, -0.5, sx - 0.5);
                double fy = BP_WEB_MAS(1.0 - v, (double)w->native_h, -0.5, sy - 0.5);
                int64_t x0 = (int64_t)floor(fx);
                int64_t y0 = (int64_t)floor(fy);
                float tx = (float)(fx - (double)x0);
                float ty = (float)(fy - (double)y0);

                float r00, g00, b00, a00, r10, g10, b10, a10;
                float r01, g01, b01, a01, r11, g11, b11, a11;
                bp_mask_tabla_leer(w, x0,     y0,     &r00, &g00, &b00, &a00);
                bp_mask_tabla_leer(w, x0 + 1, y0,     &r10, &g10, &b10, &a10);
                bp_mask_tabla_leer(w, x0,     y0 + 1, &r01, &g01, &b01, &a01);
                bp_mask_tabla_leer(w, x0 + 1, y0 + 1, &r11, &g11, &b11, &a11);

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;
                if (w->colorkey && (a00 == 0.0f || a10 == 0.0f || a01 == 0.0f || a11 == 0.0f)) {
                    const float m[4][4] = {{r00, g00, b00, a00 * w00}, {r10, g10, b10, a10 * w10},
                                           {r01, g01, b01, a01 * w01}, {r11, g11, b11, a11 * w11}};
                    bp_bilineal_pintadas(m, &r, &g, &b, &a);
                } else {
                    r = BP_WEB_SP4F(r00, w00, r10, w10, r01, w01, r11, w11);
                    g = BP_WEB_SP4F(g00, w00, g10, w10, g01, w01, g11, w11);
                    b = BP_WEB_SP4F(b00, w00, b10, w10, b01, w01, b11, w11);
                    a = BP_WEB_SP4F(a00, w00, a10, w10, a01, w01, a11, w11);
                }
            } else {
                double fx = BP_WEB_MAS(u, (double)w->native_w, -0.5, sx - 0.5);
                double fy = BP_WEB_MAS(1.0 - v, (double)w->native_h, -0.5, sy - 0.5);
                int64_t x0 = (int64_t)floor(fx);
                int64_t y0 = (int64_t)floor(fy);
                float tx = (float)(fx - (double)x0);
                float ty = (float)(fy - (double)y0);

                float r00, g00, b00, a00, r10, g10, b10, a10;
                float r01, g01, b01, a01, r11, g11, b11, a11;
                bp_mask_sample(w, x0,     y0,     &r00, &g00, &b00, &a00);
                bp_mask_sample(w, x0 + 1, y0,     &r10, &g10, &b10, &a10);
                bp_mask_sample(w, x0,     y0 + 1, &r01, &g01, &b01, &a01);
                bp_mask_sample(w, x0 + 1, y0 + 1, &r11, &g11, &b11, &a11);
                if (w->smask && w->smask->raw) {
                    a00 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0,     y0);
                    a10 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0 + 1, y0);
                    a01 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0,     y0 + 1);
                    a11 *= bp_smask_alpha(w->smask, w->native_w, w->native_h, x0 + 1, y0 + 1);
                }
                if (w->colorkey) {
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0,     y0))     a00 = 0.0f;
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0 + 1, y0))     a10 = 0.0f;
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0,     y0 + 1)) a01 = 0.0f;
                    if (bp_colorkey_masked(w->raw, w->raw_len, w->row_bytes, info, w->colorkey, x0 + 1, y0 + 1)) a11 = 0.0f;
                }

                float w00 = (1.0f - tx) * (1.0f - ty);
                float w10 = tx * (1.0f - ty);
                float w01 = (1.0f - tx) * ty;
                float w11 = tx * ty;
                if (w->colorkey && (a00 == 0.0f || a10 == 0.0f || a01 == 0.0f || a11 == 0.0f)) {
                    const float m[4][4] = {{r00, g00, b00, a00 * w00}, {r10, g10, b10, a10 * w10},
                                           {r01, g01, b01, a01 * w01}, {r11, g11, b11, a11 * w11}};
                    bp_bilineal_pintadas(m, &r, &g, &b, &a);
                } else {
                    r = BP_WEB_SP4F(r00, w00, r10, w10, r01, w01, r11, w11);
                    g = BP_WEB_SP4F(g00, w00, g10, w10, g01, w01, g11, w11);
                    b = BP_WEB_SP4F(b00, w00, b10, w10, b01, w01, b11, w11);
                    a = BP_WEB_SP4F(a00, w00, a10, w10, a01, w01, a11, w11);
                }
            }

            if (w->fina && a > 0.0f) a *= bp_mask_fina(w, u, v);
            float sa = a * w->alpha;
            if (sa > 0.0f) {
                bp_pincel_pixel(&pincel, dy * w->surf->w + dx, r, g, b, sa, w->bm);
            }
        }
    }
    bp_pincel_vaciar(&pincel);
    return NULL;
}

/* Public Image XObject Entry Point */

/* Tope de las tablas de muestras de los trabajadores de imagen: 4 Mpx de imagen (64 MiB). */
#define BP_TABLA_MAX_PX ((uint64_t)1 << 22)

/* Bytes de la tabla de muestras (RGBA float por muestra) de una imagen de img_w x img_h muestras que se pinta
 * en dst_px píxeles, o 0 si no compensa: con reducción (paso de más de 1,5 muestras; los trabajadores promedian
 * solo algunas), si la imagen tiene más de cuatro veces las muestras de los píxeles que se pintan, o si pasa del
 * tope o de un octavo del presupuesto de memoria del documento. */
static size_t bp_tabla_bytes(const bp_doc *doc, int64_t img_w, int64_t img_h, double step_x, double step_y,
                             uint64_t dst_px) {
    if (bp_reducida(step_x, step_y) || img_w <= 0 || img_h <= 0) return 0;
    uint64_t src_px = (uint64_t)img_w * (uint64_t)img_h;
    if (src_px > BP_TABLA_MAX_PX || src_px > 4u * dst_px) return 0;
    size_t bytes = (size_t)src_px * 4u * sizeof(float);
    if (doc->mem_budget_bytes > 0 && bytes > doc->mem_budget_bytes / 8u) return 0;
    return bytes;
}

/* Tareas de una tabla de img_h filas (a lo sumo nt, y una sola si la imagen es pequeña): reparte las filas en
 * [y0[t], y1[t]) y devuelve cuántas. */
static int bp_tabla_tareas(int img_h, int64_t src_px, int nt, int y0[32], int y1[32]) {
    if (nt > img_h) nt = img_h;
    if (nt > 32) nt = 32;
    if (src_px < 65536 || nt < 1) nt = 1;
    for (int t = 0; t < nt; t++) {
        y0[t] = (int)(((int64_t)img_h * t) / nt);
        y1[t] = (int)(((int64_t)img_h * (t + 1)) / nt);
    }
    return nt;
}

/* n sumas seguidas de cada d a su v, redondeadas de una en una: con -ffast-math, en un bucle suelto el compilador las agrupa. */
void bp_sumar_veces(double v[3], const double d[3], int n) {
    double a = v[0], b = v[1], c = v[2];
    for (int i = 0; i < n; i++) {
        a += d[0], b += d[1], c += d[2];
        BP_FILAS_FIJAR(a);
        BP_FILAS_FIJAR(b);
        BP_FILAS_FIJAR(c);
    }
    v[0] = a, v[1] = b, v[2] = c;
}

#include "imagen/kripta_imagen_filas.inc"
#include "imagen/kripta_imagen_bits.inc"

/* La caja exacta de una imagen ya decodificada, alineada con los ejes y reducida en los dos: lo que hace
 * bp_render_giant_streaming con bp_reparto (cada muestra, con pesos enteros, a las celdas que pisa, y el color de la
 * media una vez por celda), pero con las filas en memoria y repartiendo entre hilos las de salida [y0, y1). Los bordes,
 * como en bp_render_normal_worker: la celda es de la imagen si lo es su centro, y entonces va entera; con la cobertura
 * de cada borde, dos imágenes que se tocan dejarían entre ellas una costura clara. */
/* Desde cuántas muestras compensa repartirlas en hilos: aquí cada una son unas sumas de enteros, y arrancarlos cuesta como leer
 * decenas de miles. */
#define BP_CAJA_MIN_HILOS 65536.0

typedef struct bp_caja_tarea {
    const uint8_t *pixels;
    size_t row_bytes;
    const bp_image_info *info;
    const bp_reparto *rp;
    bp_surface *surf;
    float alpha;
    bp_blend_mode bm;
    bool apply_decode;
    int dx0, dy0, dst_w, dst_h, y0, y1;
    int64_t r0, r1;    /* las filas de la imagen que caen en [y0, y1) */
    bp_mat inv;        /* la inversa del ctm: el píxel es de la imagen si su centro cae en ella, como en bp_render_normal_worker */
    const int *dy;     /* de cada fila de la imagen, sus celdas (bp_reparto_filas): n, dy[0], dy[1] */
    const uint32_t *peso;
    int xa, xb;        /* las columnas de la imagen que usan las celdas */
    const uint8_t *vale; /* de cada columna de salida, si su centro cae en la imagen; NULL: se mira píxel a píxel */
    uint8_t *sitio;    /* bp_caja_sitio bytes, alineados a 16 */
    int *tira;         /* la siguiente sin coger, de BP_CAJA_TIRA filas de salida; NULL: la tarea es [y0, y1) */
    const int32_t *filas; /* con tiras: las filas de la imagen que tocan cada una de salida, de filas[2 * y] a filas[2 * y + 1] */
    struct bp_celdas *celdas; /* aquí, en vez de pintar (bp_caja_plan_sumar) */
} bp_caja_tarea;

static inline int bp_caja_canales(const bp_image_info *info) { return info->cs_type == BP_CS_GRAY ? 1 : 3; }

/* Las sumas de una imagen reducida, para pintarla más tarde sin sus muestras. Son de enteros y no llegan a 2^47 (bp_caja_obrero): van
 * en 6 bytes, y lo que se pinta es lo mismo. Lo que pesa una celda es lo de su columna (bp_reparto_col) por lo de su fila. */
typedef struct bp_celdas {
    int w, y0;      /* celdas por fila, y la fila de salida de la primera */
    uint32_t *peso; /* de cada fila; 0, no se pinta */
    uint8_t *suma;  /* de cada celda, sus canales; con BP_CELDA_FUERA, no se pinta */
} bp_celdas;
#define BP_CELDA_BYTES 6u
#define BP_CELDA_FUERA (((uint64_t)1 << 48) - 1u)

static inline size_t bp_celdas_bytes(int canales, int w, int h) {
    return ((size_t)w * BP_CELDA_BYTES * (size_t)canales + sizeof(uint32_t)) * (size_t)h + sizeof(bp_celdas);
}

static void bp_celdas_poner(bp_celdas *c, int canales, int dy, uint32_t peso, const uint64_t *acc) {
    uint8_t *d = c->suma + (size_t)(dy - c->y0) * (size_t)c->w * (size_t)canales * BP_CELDA_BYTES;
    c->peso[dy - c->y0] = peso;
    for (int dx = 0; dx < c->w; dx++, acc += 4) {
        for (int k = 0; k < canales; k++, d += BP_CELDA_BYTES) {
            const uint64_t v = acc[3] ? acc[k] : BP_CELDA_FUERA;
            const uint32_t bajo = (uint32_t)v;
            const uint16_t alto = (uint16_t)(v >> 32);
            memcpy(d, &bajo, 4);
            memcpy(d + 4, &alto, 2);
        }
    }
}

/* La fila de salida dy, de columnas cols, como la dejó bp_caja_volcar. false si no se pinta. */
static bool bp_celdas_leer(const bp_celdas *c, int canales, int bits, const bp_reparto_col *cols, int dy, uint64_t *acc) {
    const uint32_t peso = c->peso[dy - c->y0];
    const uint8_t *d = c->suma + (size_t)(dy - c->y0) * (size_t)c->w * (size_t)canales * BP_CELDA_BYTES;
    if (peso == 0) return false;
    for (int dx = 0; dx < c->w; dx++, cols++, acc += 4) {
        for (int k = 0; k < canales; k++, d += BP_CELDA_BYTES) {
            uint32_t bajo;
            uint16_t alto;
            memcpy(&bajo, d, 4);
            memcpy(&alto, d + 4, 2);
            acc[k] = (uint64_t)alto << 32 | bajo;
        }
        uint64_t ancho = cols->e > cols->s ? (uint64_t)(cols->e - cols->s) << bits : 0u;
        if (cols->izq >= 0) ancho += cols->peso_izq;
        if (cols->der >= 0) ancho += cols->peso_der;
        acc[3] = acc[0] == BP_CELDA_FUERA ? 0u : ancho * peso;
        if (canales == 1) acc[1] = acc[2] = acc[0];
    }
    return true;
}

/* Pinta la fila de salida dy, que pesa peso, con la cobertura entera, solo en las celdas cuyo centro cae en la imagen. */
static void bp_caja_pintar(const bp_caja_tarea *t, int dy, uint32_t peso, uint64_t *acc) {
    const double py = (double)(t->dy0 + t->info->en_y + dy) + 0.5;
    const int en_x = t->dx0 + t->info->en_x;
    for (int dx = 0; dx < t->dst_w; dx++) {
        double u, v;
        if (t->vale && dx > 0) { /* con los ejes de la página, v es la de la primera */
            if (!t->vale[dx]) acc[(size_t)dx * 4u + 3u] = 0;
            continue;
        }
        bp_a_imagen(t->inv, (double)(en_x + dx) + 0.5, py, &u, &v);
        if (t->vale && (v < 0.0 || v > 1.0)) return;
        if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) acc[(size_t)dx * 4u + 3u] = 0;
    }
    if (t->celdas) bp_celdas_poner(t->celdas, bp_caja_canales(t->info), dy, peso, acc);
    else bp_composite_accum_row(t->surf, t->dy0 + dy, t->dx0, t->dst_w, acc, t->info, t->alpha, t->bm, t->apply_decode, 0.0);
}

/* Una imagen de bp_imagen_caja lista para pintarla más tarde por filas (bp_imagen_plan). Es suyo todo lo que lleva. */
struct bp_caja_plan {
    bp_caja_tarea t; /* sin superficie ni memoria de trabajo */
    bp_reparto rp;
    bp_reparto_col *cols;
    int *dy;
    uint32_t *peso;
    uint8_t *vale;
    int32_t *filas; /* las de la imagen que tocan cada una de salida: de filas[2 * y] a filas[2 * y + 1] */
};

typedef uint32_t bp_v4u __attribute__((vector_size(16)));

/* Lo que usa cada tarea: una fila de celdas, las sumas de las filas enteras de la imagen (enteras, en 16 bits) y de las partidas (por
 * su peso), y la fila en RGB si no lo está. Con lo que sobra al final para leer de cuatro en cuatro. */
/* Las filas de un JPEG que se lee por filas (info->jpeg) se convierten de BP_CAJA_LOTE en BP_CAJA_LOTE, en el sitio de la tarea. */
#define BP_CAJA_LOTE 16
static size_t bp_caja_sitio_jpeg(const bp_image_info *info) {
    if (!info->jpeg) return 0;
    return (size_t)BP_CAJA_LOTE * (size_t)info->img_w * (size_t)info->comps + 8u + stbi_kripta_sitio((const stbi_kripta_planos *)info->jpeg);
}

static size_t bp_caja_sitio(const bp_image_info *info, int m, int dst_w) {
    const size_t n = ((size_t)m * (size_t)bp_caja_canales(info) + 19u) & ~(size_t)15u;
    return (size_t)dst_w * 4u * sizeof(uint64_t) + n * (sizeof(uint32_t) + sizeof(uint16_t) + 1u) + bp_caja_sitio_jpeg(info);
}

/* La media de cada celda es una suma de enteros: da lo mismo sumar antes las filas, que va de muchas en muchas muestras, y repartir
 * por columnas una sola vez por fila de salida. Con BP_CAJA_MAX_PASO, todo cabe: 18 filas y 18 columnas de 255 por 1 << 15 no llegan
 * a 2^32, y 18 filas de 255, a 2^16. */
_Static_assert(BP_REPARTO_BITS <= 15 && 18.0 * 18.0 * 255.0 * (1 << BP_REPARTO_BITS) < 4294967296.0, "sumas de bp_caja_obrero");

static void bp_caja_volcar(const bp_caja_tarea *t, int dy, const uint16_t *enteras, uint32_t *sumas, uint32_t peso, uint64_t *acc) {
    const int bits = t->rp->bits, canales = bp_caja_canales(t->info);
    const size_t n = (size_t)(t->xb - t->xa) * (size_t)canales;
    for (size_t i = 0; i < n; i++) sumas[i] += (uint32_t)enteras[i] << bits;
    for (int dx = 0; dx < t->dst_w; dx++) {
        const bp_reparto_col *c = &t->rp->cols[dx];
        uint64_t *d = acc + (size_t)dx * 4u;
        uint64_t cols = c->e > c->s ? (uint64_t)(c->e - c->s) << bits : 0u;
        if (canales == 1) {
            uint32_t v = 0;
            for (int x = c->s; x < c->e; x++) v += sumas[x - t->xa];
            uint64_t g = (uint64_t)v << bits;
            if (c->izq >= 0) g += (uint64_t)sumas[c->izq - t->xa] * c->peso_izq;
            if (c->der >= 0) g += (uint64_t)sumas[c->der - t->xa] * c->peso_der;
            d[0] = d[1] = d[2] = g;
        } else {
            bp_v4u v = {0, 0, 0, 0}, w;
            for (int x = c->s; x < c->e; x++) {
                memcpy(&w, sumas + (size_t)(x - t->xa) * 3u, sizeof(w));
                v += w;
            }
            for (int k = 0; k < 3; k++) d[k] = (uint64_t)v[k] << bits;
            if (c->izq >= 0) for (int k = 0; k < 3; k++) d[k] += (uint64_t)sumas[(size_t)(c->izq - t->xa) * 3u + (size_t)k] * c->peso_izq;
            if (c->der >= 0) for (int k = 0; k < 3; k++) d[k] += (uint64_t)sumas[(size_t)(c->der - t->xa) * 3u + (size_t)k] * c->peso_der;
        }
        if (c->izq >= 0) cols += c->peso_izq;
        if (c->der >= 0) cols += c->peso_der;
        d[3] = cols * peso;
    }
    bp_caja_pintar(t, dy, peso, acc);
}

/* Los colores CMYK de imágenes ya convertidos, para todos los hilos y todas las imágenes: la conversión solo depende de las cuatro
 * muestras. Una foto tiene pocas decenas de miles de colores, pero revueltos: con los 1 << CMYK_BITS_IMAGEN sitios de cada hilo falla una
 * muestra de cada cuatro, sin orden, y cuestan más esos saltos mal predichos que la cuenta. Aquí falla una de cada setenta. Cada sitio
 * lleva la muestra y su color en los mismos 8 bytes, que se leen y se escriben de una vez: dos hilos no pueden dejarlo a medias, y lo
 * que se lee vale siempre. El color lleva el bit 24, y un sitio sin usar, no. */
#define BP_TINTAS_BITS 16
static uint64_t bp_tintas_vistas[1 << BP_TINTAS_BITS];
static inline uint32_t bp_tinta(const uint8_t *p) {
    uint32_t de, v;
    memcpy(&de, p, 4);
    /* los que solo cambian en los tres bits bajos de una tinta, en la misma línea de la caché */
    uint64_t *sitio = &bp_tintas_vistas[((de & ~7u) * 2654435769u >> (32 - BP_TINTAS_BITS + 3)) << 3 | (de & 7u)];
    const uint64_t e = __atomic_load_n(sitio, __ATOMIC_RELAXED);
    v = (uint32_t)(e >> 32);
    if (__builtin_expect((uint32_t)e != de || !v, 0)) {
        v = kripta_cmyk8_convertir(p);
        __atomic_store_n(sitio, (uint64_t)v << 32 | de, __ATOMIC_RELAXED);
    }
    return v;
}
static void bp_tintas_fila(const uint8_t *p, int n, uint8_t *rgb) {
    for (; n > 0; n--, p += 4, rgb += 3) {
        const uint32_t v = bp_tinta(p);
        const uint8_t color[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
        if (n > 1) memcpy(rgb, color, 4); /* de una vez: el cuarto byte lo pisa la siguiente */
        else memcpy(rgb, color, 3);
    }
}

/* Las columnas [xa, xb) de la fila en gris o RGB: tal cual, o pasadas a RGB en rgb. */
static const uint8_t *bp_caja_fila_rgb(const bp_caja_tarea *t, const uint8_t *fila, uint8_t *rgb, kripta_cmyk8_visto *cmyk) {
    const int m = t->xb - t->xa;
    if (t->info->cs_type == BP_CS_RGB) return fila + (size_t)t->xa * 3u;
    if (t->info->cs_type == BP_CS_GRAY) return fila + t->xa;
    if (t->info->cs_type == BP_CS_CMYK) {
        if (!t->info->cal.tintas) {
            bp_tintas_fila(fila + (size_t)t->xa * 4u, m, rgb);
            return rgb;
        }
        for (int x = 0; x < m; x++) {
            const uint32_t v = kripta_cmyk8_en(t->info->cal.tintas, cmyk, CMYK_BITS_IMAGEN, fila + (size_t)(t->xa + x) * 4u);
            rgb[3 * x] = (uint8_t)v;
            rgb[3 * x + 1] = (uint8_t)(v >> 8);
            rgb[3 * x + 2] = (uint8_t)(v >> 16);
        }
        return rgb;
    }
    for (int x = 0; x < m; x++) memcpy(rgb + 3 * x, t->info->palette + (size_t)fila[t->xa + x] * 3u, 3);
    return rgb;
}

static void bp_caja_sumar(const bp_caja_tarea *t, kripta_cmyk8_visto *cmyk) {
    const size_t m = (size_t)(t->xb - t->xa) * (size_t)bp_caja_canales(t->info), n = (m + 19u) & ~(size_t)15u;
    uint64_t *acc = (uint64_t *)(void *)t->sitio;
    uint32_t *sumas = (uint32_t *)(void *)(acc + (size_t)t->dst_w * 4u);
    uint16_t *enteras = (uint16_t *)(void *)(sumas + n);
    uint8_t *rgb = (uint8_t *)(void *)(enteras + n);
    const uint32_t uno = 1u << t->rp->bits;
    memset(sumas, 0, n * (sizeof(uint32_t) + sizeof(uint16_t)));
    int cur = -1;
    uint32_t peso = 0; /* de lo sumado en cur */
    /* Del JPEG que se lee por filas no hay más que los planos: las filas [ja, jb) se convierten aquí según se van sumando. Son los
     * bytes que tendría la imagen entera, y la suma es de enteros: sale lo mismo. */
    const stbi_kripta_planos *jpeg = (const stbi_kripta_planos *)t->info->jpeg;
    uint8_t *lote = rgb + n, *jsitio = lote + (size_t)BP_CAJA_LOTE * t->row_bytes + 8u;
    int64_t ja = 0, jb = 0;
    for (int64_t r = t->r0; r < t->r1; r++) {
        const int nd = t->dy[3 * r], *dy = t->dy + 3 * r + 1;
        const uint8_t *fila = NULL;
        for (int k = 0; k < nd; k++) {
            if (dy[k] < t->y0 || dy[k] >= t->y1) continue;
            if (dy[k] != cur) {
                if (cur >= 0) {
                    bp_caja_volcar(t, cur, enteras, sumas, peso, acc);
                    memset(sumas, 0, n * (sizeof(uint32_t) + sizeof(uint16_t)));
                }
                cur = dy[k];
                peso = 0;
            }
            if (!fila && jpeg) {
                if (r >= jb) {
                    ja = r;
                    jb = r + BP_CAJA_LOTE < t->r1 ? r + BP_CAJA_LOTE : t->r1;
                    stbi_kripta_filas(jpeg, (int)ja, (int)jb, lote, jsitio);
                }
                fila = bp_caja_fila_rgb(t, lote + (size_t)(r - ja) * t->row_bytes, rgb, cmyk);
            }
            if (!fila) fila = bp_caja_fila_rgb(t, t->pixels + (size_t)r * t->row_bytes, rgb, cmyk);
            const uint32_t p = t->peso[2 * r + k];
            peso += p;
            if (p == uno) for (size_t i = 0; i < m; i++) enteras[i] = (uint16_t)(enteras[i] + fila[i]);
            else for (size_t i = 0; i < m; i++) sumas[i] += (uint32_t)fila[i] * p;
        }
    }
    if (cur >= 0) bp_caja_volcar(t, cur, enteras, sumas, peso, acc);
}

/* Los hilos cogen tiras de estas filas de salida: con una parte fija para cada uno se espera al que va en un núcleo lento. */
#define BP_CAJA_TIRA 8

/* Las filas de la imagen que tocan las de salida [y0, y1). */
static void bp_caja_de_filas(bp_caja_tarea *t, const int32_t *filas) {
    t->r0 = t->info->img_h;
    t->r1 = 0;
    for (int y = t->y0; y < t->y1; y++) {
        const int32_t *f = filas + 2 * y;
        if (f[1] > 0 && f[0] < t->r0) t->r0 = f[0];
        if (f[1] > t->r1) t->r1 = f[1];
    }
}

static void *bp_caja_obrero(void *arg) {
    bp_caja_tarea t = *(const bp_caja_tarea *)arg;
    kripta_cmyk8_visto cmyk[1 << CMYK_BITS_IMAGEN]; /* para todas las filas del hilo, y por eso con más sitio */
    if (t.info->cs_type == BP_CS_CMYK) memset(cmyk, 0, sizeof(cmyk));
    if (!t.tira) {
        bp_caja_sumar(&t, cmyk);
        return NULL;
    }
    for (;;) {
        t.y0 = __atomic_fetch_add(t.tira, 1, __ATOMIC_RELAXED) * BP_CAJA_TIRA;
        if (t.y0 >= t.dst_h) return NULL;
        t.y1 = t.y0 + BP_CAJA_TIRA < t.dst_h ? t.y0 + BP_CAJA_TIRA : t.dst_h;
        bp_caja_de_filas(&t, t.filas);
        bp_caja_sumar(&t, cmyk);
    }
}

/* De cada fila de salida, las de la imagen que la tocan, en filas, que viene a cero. */
static void bp_caja_filas_de(const int *dy, int64_t h, int32_t *filas) {
    for (int64_t r = 0; r < h; r++) {
        for (int k = 0; k < dy[3 * r]; k++) {
            int32_t *f = filas + 2 * dy[3 * r + 1 + k];
            if (f[1] == 0) f[0] = (int32_t)r;
            f[1] = (int32_t)r + 1;
        }
    }
}

static void bp_caja_plan_liberar(struct bp_caja_plan *c) {
    if (!c) return;
    free(c->t.celdas);
    free(c->cols);
    free(c->dy);
    free(c->peso);
    free(c->vale);
    free(c->filas);
    free(c);
}

/* La tarea t, que son todas las filas, pasa a la captura con dy, peso y las columnas de su reparto. sitio: bytes de trabajo. false, sin
 * quedarse nada, si no hay memoria. */
static bool bp_caja_guardar(const bp_caja_tarea *t, size_t sitio, int *dy, uint32_t *peso) {
    bp_imagen_plan *p = bp_plan_nuevo(t->info, NULL, NULL, 0);
    struct bp_caja_plan *c = (struct bp_caja_plan *)calloc(1, sizeof(*c));
    int32_t *filas = (int32_t *)calloc((size_t)t->dst_h, 2u * sizeof(int32_t));
    uint8_t *vale = (uint8_t *)malloc((size_t)t->dst_w);
    if (!p || !c || !filas || !vale) {
        free(p);
        free(c);
        free(filas);
        free(vale);
        return false;
    }
    *c = (struct bp_caja_plan){*t, *t->rp, t->rp->cols, dy, peso, vale, filas};
    c->t.info = p->info;
    c->t.rp = &c->rp;
    c->t.surf = NULL;
    c->t.sitio = NULL;
    if (t->vale) c->t.vale = (const uint8_t *)memcpy(vale, t->vale, (size_t)t->dst_w);
    bp_caja_filas_de(dy, t->info->img_h, filas);
    p->caja = c;
    p->dy0 = t->dy0;
    p->dy1 = t->dy0 + t->dst_h;
    p->por = (sitio + 15u) / sizeof(float) + 1u;
    p->bytes += sizeof(*c) + (size_t)t->info->img_h * 20u + (size_t)t->dst_h * 8u + (size_t)t->dst_w * (sizeof(bp_reparto_col) + 1u);
    bp_img_captura->plan = p;
    return true;
}

/* La tarea de las filas [y0, y1) de la superficie, que son de la imagen. */
static bp_caja_tarea bp_caja_plan_tarea(const struct bp_caja_plan *c, void *mem, int y0, int y1) {
    bp_caja_tarea t = c->t;
    t.sitio = (uint8_t *)(((uintptr_t)mem + 15u) & ~(uintptr_t)15u);
    t.y0 = y0 - t.dy0;
    t.y1 = y1 - t.dy0;
    t.r0 = t.info->img_h;
    t.r1 = 0;
    if (c->filas) bp_caja_de_filas(&t, c->filas);
    return t;
}

/* Las filas [y0, y1) de la superficie, que son de la imagen. */
static void bp_caja_plan_filas(const struct bp_caja_plan *c, bp_surface *surf, float *mem, int y0, int y1) {
    bp_caja_tarea t = bp_caja_plan_tarea(c, mem, y0, y1);
    t.surf = surf;
    if (!t.celdas) {
        bp_caja_obrero(&t);
        return;
    }
    uint64_t *acc = (uint64_t *)(void *)t.sitio;
    for (int y = t.y0; y < t.y1; y++)
        if (bp_celdas_leer(t.celdas, bp_caja_canales(t.info), t.rp->bits, t.rp->cols, y, acc))
            bp_composite_accum_row(surf, t.dy0 + y, t.dx0, t.dst_w, acc, t.info, t.alpha, t.bm, t.apply_decode, 0.0);
}

/* Suma ya las filas [y0, y1), todas las que se pintan, y las guarda en c: sus muestras dejan de hacer falta. por: lo que trabaja cada
 * hilo. false, sin tocar nada, si no hay memoria. */
static bool bp_caja_plan_sumar(struct bp_caja_plan *c, int y0, int y1, size_t por, int hilos) {
    const int h = y1 - y0, canales = bp_caja_canales(c->t.info);
    int nt = (double)c->t.info->img_w * (double)c->t.info->img_h < BP_CAJA_MIN_HILOS || hilos < 1 ? 1 : hilos > 32 ? 32 : hilos;
    if (nt > h) nt = h;
    por = (por + 63u) & ~(size_t)63u;
    bp_celdas *s = (bp_celdas *)malloc(bp_celdas_bytes(canales, c->t.dst_w, h));
    uint8_t *mem = (uint8_t *)malloc((size_t)nt * por);
    if (!s || !mem) {
        free(s);
        free(mem);
        return false;
    }
    *s = (bp_celdas){c->t.dst_w, y0 - c->t.dy0, (uint32_t *)(void *)(s + 1), (uint8_t *)((uint32_t *)(void *)(s + 1) + h)};
    memset(s->peso, 0, (size_t)h * sizeof(uint32_t));
    bp_caja_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        ta[t] = bp_caja_plan_tarea(c, mem + (size_t)t * por, y0 + (int)((int64_t)h * t / nt), y0 + (int)((int64_t)h * (t + 1) / nt));
        ta[t].celdas = s;
    }
    bp_lanzar(bp_caja_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    free(c->dy);
    free(c->peso);
    free(c->filas);
    c->dy = NULL;
    c->peso = NULL;
    c->filas = NULL;
    c->t.celdas = s;
    return true;
}

/* Solo las columnas [x0, x1) de la superficie. false: no queda ninguna. */
static bool bp_caja_plan_cortar(struct bp_caja_plan *c, int x0, int x1) {
    bp_caja_tarea *t = &c->t;
    const int d = x0 > t->dx0 ? x0 - t->dx0 : 0, n = x1 < t->dx0 + t->dst_w ? x1 - t->dx0 : t->dst_w;
    if (d >= n) return false;
    c->rp.cols += d;
    if (t->vale) t->vale += d;
    t->dx0 += d;
    t->dst_w = n - d;
    return true;
}

/* Pinta con la caja exacta (bp_caja_obrero) la imagen de 8 bits reducida en los dos ejes y alineada con ellos, si su
 * color sale de cada muestra por separado (gris, RGB, CMYK o indexada, sin tinta, sin Cal, y con /Decode solo en gris
 * y RGB y dentro de [0, 1], donde conmuta con la media) y están todas sus filas. Devuelve false sin pintar nada si no. */
/* La imagen vale para la caja exacta: de 8 bits, en gris, RGB, CMYK o indexada, sin tinta ni Cal, con /Decode solo en gris
 * y RGB y dentro de [0, 1] (donde conmuta con la media), con todas sus filas y con BP_CAJA_MIN_MUESTRAS al menos. */
#define BP_CAJA_MIN_MUESTRAS 16384 /* por debajo, preparar el reparto cuesta más que lo que ahorra */
/* Con más de BP_CAJA_MAX_PASO muestras por píxel en un eje, la caja exacta lee más que bp_caja_de, que se queda en 15
 * por eje: una imagen grande dibujada muchas veces en unos pocos píxeles costaría todas sus muestras cada vez. */
#define BP_CAJA_MAX_PASO 16.0
static inline bool bp_caja_paso_vale(int64_t w, int64_t h, bp_mat ctm) {
    return (double)w <= BP_CAJA_MAX_PASO * fabs(ctm.a) && (double)h <= BP_CAJA_MAX_PASO * fabs(ctm.d);
}
/* Alineada y reducida en los dos ejes. */
static inline bool bp_caja_ejes_vale(const bp_image_info *info, bp_mat ctm) {
    return BP_CTM_ALINEADA(ctm) && fabs(ctm.a) <= (double)info->img_w && fabs(ctm.d) <= (double)info->img_h;
}
static inline bool bp_caja_medida_vale(const bp_image_info *info, bp_mat ctm) {
    return bp_caja_ejes_vale(info, ctm) && bp_caja_paso_vale(info->img_w, info->img_h, ctm);
}
/* Desde cuántas muestras se lee por filas un JPEG que va a la caja: por debajo, entero son 12 MiB, y puede venir ya descodificado
 * por otro hilo (kripta_imagen_adelantada.inc) o guardado. */
#define BP_FILAS_MIN ((int64_t)4 << 20)
/* El de cuatro tintas, desde menos: entero son cuatro bytes por muestra que se escriben y se vuelven a leer una sola vez, y al que da
 * para repartirse entre hilos no lo adelanta nadie. */
#define BP_FILAS_MIN_TINTAS ((int64_t)1 << 20)
/* ¿Es un JPEG que bp_pintar_imagen lee por filas, si no lleva máscara ni clave de color? Con lejos, también los que no son de la
 * caja exacta y pinta bp_imagen_lejos: los que se reducen más y los que llevan perfil o Cal. */
static bool bp_por_filas_vale(const bp_image_info *info, bp_mat ctm, bool lejos) {
    return info->is_dct && !info->is_mask && !info->transformacion && (lejos || !info->cal.hay) && info->is_default_decode &&
           ((info->cs_type == BP_CS_RGB && info->comps == 3) || (info->cs_type == BP_CS_GRAY && info->comps == 1) ||
            (info->cs_type == BP_CS_CMYK && info->comps == 4 && !info->cal.tintas)) &&
           info->img_w * info->img_h >= (info->comps == 4 ? BP_FILAS_MIN_TINTAS : BP_FILAS_MIN) && (lejos ? bp_caja_ejes_vale(info, ctm) : bp_caja_medida_vale(info, ctm)) &&
           bp_reducida((double)info->img_w / fabs(ctm.a), (double)info->img_h / fabs(ctm.d));
}
static bool bp_imagen_caja_vale(const bp_image_info *info, size_t pixels_len, size_t row_bytes) {
    if (info->bpc != 8 || info->is_mask || info->transformacion || info->tinta || info->cal.hay) return false;
    if ((uint64_t)info->img_w * (uint64_t)info->img_h < BP_CAJA_MIN_MUESTRAS) return false;
    const int comps = info->cs_type == BP_CS_RGB ? 3 : info->cs_type == BP_CS_CMYK ? 4 : 1;
    if (!(info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY || info->cs_type == BP_CS_CMYK ||
          info->cs_type == BP_CS_INDEXED) || info->comps != comps)
        return false;
    if (!info->is_default_decode) {
        if (info->cs_type != BP_CS_RGB && info->cs_type != BP_CS_GRAY) return false;
        for (int c = 0; c < comps; c++)
            if (!(info->dmin[c] >= 0.0 && info->dmin[c] <= 1.0 && info->dmax[c] >= 0.0 && info->dmax[c] <= 1.0)) return false;
    }
    return row_bytes == (size_t)info->img_w * (size_t)comps && (uint64_t)info->img_h <= pixels_len / row_bytes;
}

/* Muestras de la imagen que caen en dst_w x dst_h píxeles. */
static double bp_caja_leidas(const bp_image_info *info, bp_mat ctm, int dst_w, int dst_h) {
    return (double)dst_w * ((double)info->img_w / fabs(ctm.a)) * (double)dst_h * ((double)info->img_h / fabs(ctm.d));
}

static bool bp_imagen_caja(const uint8_t *pixels, size_t pixels_len, size_t row_bytes, const bp_image_info *info,
                           bp_mat ctm, bp_mat inv, float alpha, bp_blend_mode bm, bp_surface *surf, int dx0, int dy0, int dx1,
                           int dy1, int hilos) {
    if (!bp_caja_medida_vale(info, ctm) || !bp_imagen_caja_vale(info, pixels_len, row_bytes)) return false;
    const int dst_w = dx1 - dx0, dst_h = dy1 - dy0;
    if (dst_w <= 0 || dst_h <= 0) return true;
    bp_reparto rp;
    if (!bp_reparto_iniciar(&rp, info, ctm, dx0, dy0, dst_w)) {
        free(rp.cols);
        return false;
    }
    if (rp.bits <= 0) {
        free(rp.cols);
        return false;
    }
    int nt = hilos < 1 ? 1 : hilos > 32 ? 32 : hilos;
    const double leidas = bp_caja_leidas(info, ctm, dst_w, dst_h);
    if (bp_img_captura) nt = 1;
    else if (leidas < BP_CAJA_MIN_HILOS) nt = bp_imagen_hilos_color(info, nt, dst_h, leidas, leidas, BP_CAJA_MIN_HILOS);
    if (nt > dst_h) nt = dst_h;
    const int64_t h = info->img_h;
    int xa = (int)info->img_w, xb = 0;
    for (int dx = 0; dx < dst_w; dx++) {
        const bp_reparto_col *c = &rp.cols[dx];
        if (c->e > c->s) xa = c->s < xa ? c->s : xa, xb = c->e > xb ? c->e : xb;
        if (c->izq >= 0) xa = c->izq < xa ? c->izq : xa, xb = c->izq >= xb ? c->izq + 1 : xb;
        if (c->der >= 0) xa = c->der < xa ? c->der : xa, xb = c->der >= xb ? c->der + 1 : xb;
    }
    if (xb < xa) xb = xa;
    const size_t sitio = (bp_caja_sitio(info, xb - xa, dst_w) + 63u) & ~(size_t)63u;
    uint8_t *mem = (uint8_t *)malloc((size_t)nt * sitio + (size_t)dst_w);
    int *dy = (int *)malloc((size_t)h * 3u * sizeof(int));
    uint32_t *peso = (uint32_t *)malloc((size_t)h * 2u * sizeof(uint32_t));
    int32_t *filas = (int32_t *)calloc((size_t)dst_h, 2u * sizeof(int32_t));
    if (!mem || !dy || !peso || !filas) {
        free(mem);
        free(dy);
        free(peso);
        free(filas);
        free(rp.cols);
        return false;
    }
    uint8_t *vale = inv.b == 0.0 && inv.c == 0.0 ? mem + (size_t)nt * sitio : NULL;
    for (int dx = 0; vale && dx < dst_w; dx++) {
        double u, v;
        bp_a_imagen(inv, (double)(dx0 + info->en_x + dx) + 0.5, 0.5, &u, &v);
        vale[dx] = !(u < 0.0 || u > 1.0);
    }
    for (int64_t r = 0; r < h; r++) dy[3 * r] = bp_reparto_filas(&rp, r, dst_h, dy + 3 * r + 1, peso + 2 * r);
    bp_caja_filas_de(dy, h, filas);
    int tira = 0;
    bp_caja_tarea ta[32];
    for (int t = 0; t < nt; t++) {
        ta[t] = (bp_caja_tarea){pixels, row_bytes, info, &rp, surf, alpha, bm,
                                !info->is_default_decode && (info->cs_type == BP_CS_RGB || info->cs_type == BP_CS_GRAY),
                                dx0, dy0, dst_w, dst_h, 0, dst_h, 0, 0, inv, dy, peso, xa, xb, vale, mem + (size_t)t * sitio,
                                nt > 1 ? &tira : NULL, filas, NULL};
        bp_caja_de_filas(&ta[t], filas);
    }
    if (bp_img_captura) {
        const bool guardada = bp_caja_guardar(ta, sitio, dy, peso);
        free(mem);
        free(filas);
        if (guardada) return true;
        free(dy);
        free(peso);
        free(rp.cols);
        return false;
    }
    bp_lanzar(bp_caja_obrero, ta, sizeof(ta[0]), nt);
    free(mem);
    free(filas);
    free(dy);
    free(peso);
    free(rp.cols);
    return true;
}

/* La caja exacta de una imagen con máscara (/SMask o /Mask plantilla) reducida y alineada, en dos pasadas por áreas como
 * bp_imagen_caja. Si la máscara mide lo que la imagen, cada muestra pesa lo que cae en la celda por su alfa, como las que
 * promedia bp_render_masked_worker: el color es el de las que se ven y el alfa, su media. Si no (fina), la imagen y la máscara
 * se promedian cada una en su rejilla y se encuentran en la celda: el color de la una y el alfa de la otra. Sumas en double.
 *
 * Los hilos cogen tiras de BP_CAJAM_TIRA filas de salida, y el que promedia una la pinta: no hace falta sitio para las celdas
 * de toda la imagen. De la imagen solo se convierten los tramos que la máscara deja ver: lo que tapa sumaría ceros. En un
 * escaneo por capas, el color de la tinta es una imagen del tamaño de la página de la que se ve una de cada veinte muestras. */
#define BP_CAJAM_TIRA 16

/* Una rejilla (la de la imagen o la de la máscara fina) repartida entre las celdas. */
typedef struct bp_cajam_rejilla {
    bp_reparto rp;
    int *dy;                /* por fila r: en cuántas filas de celdas cae y cuáles (bp_reparto_filas) */
    uint32_t *peso;         /* lo que pesa en cada una */
    int64_t *filas;         /* por fila de celdas: [desde, hasta) de la rejilla */
    int64_t xa, xb;         /* las columnas de la rejilla que usan las celdas */
    int *celda;             /* de cada una de esas columnas, la primera celda en la que cae y la última */
    double *ancho, *alto;   /* lo que pesa entera una columna de celdas, y una fila */
} bp_cajam_rejilla;

typedef struct bp_cajam_tarea {
    const uint8_t *raw;
    size_t raw_len, row_bytes;
    const bp_image_info *info;
    const bp_image_mask *mascara, *fina; /* la de la misma medida o la de otra; la que no sea, NULL */
    const bp_cajam_rejilla *im, *ma;     /* ma, la de la máscara fina */
    bp_mat inv;
    float alpha;
    bp_blend_mode bm;
    bp_surface *surf;
    int dx0, dy0, dst_w, dst_h;
    int *tira;                           /* la siguiente sin coger */
    double *celdas;                      /* de una tira: {r, g, b, alfa} */
    double *alfas, *fila;                /* con máscara fina: {alfa, peso} de la tira y de una fila suya */
    double *muestras;                    /* de una fila de la rejilla */
    float *rgba;
    int64_t *vista;                      /* por celda, la última fila que la visitó */
    int *tramos;
    float *plan; /* si es para la lista: aquí, en vez de pintar */
} bp_cajam_tarea;

static void bp_cajam_soltar(bp_cajam_rejilla *g) {
    free(g->rp.cols);
    free(g->dy);
    free(g->peso);
    free(g->filas);
    free(g->celda);
    free(g->ancho);
}

/* false sin memoria; en todo caso, luego bp_cajam_soltar. */
static bool bp_cajam_repartir(bp_cajam_rejilla *g, const bp_image_info *info, bp_mat ctm, int dx0, int dy0, int dst_w, int dst_h) {
    memset(g, 0, sizeof(*g));
    if (!bp_reparto_iniciar(&g->rp, info, ctm, dx0, dy0, dst_w) || g->rp.bits <= 0) return false;
    const int64_t h = info->img_h;
    const double uno = (double)(1u << g->rp.bits);
    g->dy = (int *)malloc((size_t)h * 3u * sizeof(int));
    g->peso = (uint32_t *)malloc((size_t)h * 2u * sizeof(uint32_t));
    g->filas = (int64_t *)malloc((size_t)dst_h * 2u * sizeof(int64_t));
    g->ancho = (double *)calloc((size_t)dst_w + (size_t)dst_h, sizeof(double));
    if (!g->dy || !g->peso || !g->filas || !g->ancho) return false;
    g->alto = g->ancho + dst_w;
    for (int y = 0; y < dst_h; y++) {
        g->filas[2 * y] = h;
        g->filas[2 * y + 1] = 0;
    }
    for (int64_t r = 0; r < h; r++) {
        const int *dy = g->dy + 3 * r + 1, n = g->dy[3 * r] = bp_reparto_filas(&g->rp, r, dst_h, g->dy + 3 * r + 1, g->peso + 2 * r);
        for (int q = 0; q < n; q++) {
            int64_t *f = g->filas + 2 * (size_t)dy[q];
            if (r < f[0]) f[0] = r;
            f[1] = r + 1;
            g->alto[dy[q]] += (double)g->peso[2 * r + q];
        }
    }
    g->xa = info->img_w;
    for (int pasada = 0; pasada < 2; pasada++) {
        for (int dx = 0; dx < dst_w; dx++) {
            const bp_reparto_col *c = &g->rp.cols[dx];
            const int de[3] = {c->s, c->izq, c->der}, a[3] = {c->e, c->izq + 1, c->der + 1};
            for (int i = 0; i < 3; i++) {
                if (de[i] < 0 || a[i] <= de[i]) continue;
                if (pasada == 0) {
                    if (de[i] < g->xa) g->xa = de[i];
                    if (a[i] > g->xb) g->xb = a[i];
                    g->ancho[dx] += i == 0 ? uno * (double)(a[i] - de[i]) : (double)(i == 1 ? c->peso_izq : c->peso_der);
                    continue;
                }
                for (int64_t x = de[i] - g->xa; x < a[i] - g->xa; x++) {
                    if (dx < g->celda[2 * x]) g->celda[2 * x] = dx;
                    if (dx > g->celda[2 * x + 1]) g->celda[2 * x + 1] = dx;
                }
            }
        }
        if (pasada == 1) break;
        if (g->xb < g->xa) g->xb = g->xa;
        const size_t m = (size_t)(g->xb - g->xa);
        g->celda = (int *)malloc((m + 1u) * 2u * sizeof(int));
        if (!g->celda) return false;
        for (size_t x = 0; x < m; x++) {
            g->celda[2 * x] = dst_w;
            g->celda[2 * x + 1] = -1;
        }
    }
    return true;
}

/* Los tramos [desde, hasta) de la fila r de la imagen fuera de los cuales la máscara lo tapa todo, en t->tramos; cuántos. Van
 * por bytes de la máscara, y dos con poco en medio son uno. */
static int bp_cajam_tramos(const bp_cajam_tarea *t, int64_t r) {
    const int xa = (int)t->im->xa, xb = (int)t->im->xb;
    const bp_image_mask *m = t->mascara;
    int *o = t->tramos, n = 0;
    if (xb <= xa) return 0;
    if (m && (m->dos || bp_mascara_en_tabla(m))) {
        const float *alfa = m->info.lut + (m->stencil ? 3 : 0);
        const int por = m->dos ? 8 : 1, hueco = 16 / por; /* muestras por byte; bytes tapados que separan dos tramos */
        const int ultimo = m->dos ? 1 : 255;
        const bool cero = alfa[0] <= 0.0f;
        if (cero || alfa[4 * ultimo] <= 0.0f) {
            const uint8_t *q = m->raw + (size_t)r * m->row_bytes, nada = cero ? 0 : 255;
            const uint64_t nadas = cero ? 0 : UINT64_MAX, unos = UINT64_MAX / 255u;
            const int fin = (xb - 1) / por + 1;
            int i = xa / por, hasta = -1;
            while (i < fin) {
                uint64_t ocho;
                if (i + 8 <= fin && (memcpy(&ocho, q + i, sizeof(ocho)), ocho == nadas)) {
                    i += 8;
                    continue;
                }
                if (q[i] == nada) {
                    i++;
                    continue;
                }
                if (n > 0 && i - hasta < hueco) n--;
                else o[2 * n] = i;
                i++;
                /* hasta el primero tapado; de ocho en ocho mientras ninguno lo esté */
                while (i + 8 <= fin && (memcpy(&ocho, q + i, sizeof(ocho)), ocho ^= nadas, !((ocho - unos) & ~ocho & (unos << 7)))) i += 8;
                while (i < fin && q[i] != nada) i++;
                o[2 * n++ + 1] = hasta = i;
            }
            for (int k = 0; k < 2 * n; k++) o[k] *= por;
            if (n > 0 && o[0] < xa) o[0] = xa;
            if (n > 0 && o[2 * n - 1] > xb) o[2 * n - 1] = xb;
            return n;
        }
    }
    o[0] = xa;
    o[1] = xb;
    return 1;
}

/* Las muestras [xa, xb) de la fila r de la imagen, en t->muestras: {r, g, b, 1} por su alfa. */
static void bp_cajam_muestras(const bp_cajam_tarea *t, int64_t r, int xa, int xb) {
    const bp_mask_worker_args w = {.raw = t->raw, .raw_len = t->raw_len, .row_bytes = t->row_bytes, .info = t->info,
                                   .native_w = t->info->img_w, .native_h = t->info->img_h, .smask = t->mascara};
    bp_fila_rgba(&w, r, xa, xb, t->rgba);
    double *o = t->muestras + 4 * (xa - t->im->xa);
    for (int64_t i = 0; i < xb - xa; i++) {
        const float *s = t->rgba + 4 * i;
        double *d = o + 4 * i;
        const double a = (double)s[3];
        d[0] = a * (double)s[0];
        d[1] = a * (double)s[1];
        d[2] = a * (double)s[2];
        d[3] = a;
    }
}

/* Suma a la celda d las n muestras desde p, de peso w cada una. */
static inline void bp_cajam_sumar(const double *p, int n, double w, double *d) {
    bp_v2d a, b, u, v;
    memcpy(&a, d, sizeof(a));
    memcpy(&b, d + 2, sizeof(b));
    for (int i = 0; i < n; i++, p += 4) {
        memcpy(&u, p, sizeof(u));
        memcpy(&v, p + 2, sizeof(v));
        a += u * w;
        b += v * w;
        BP_FILAS_FIJAR(a);
        BP_FILAS_FIJAR(b);
    }
    memcpy(d, &a, sizeof(a));
    memcpy(d + 2, &b, sizeof(b));
}

/* La fila r de la imagen, en las filas de celdas [y0, y1). vuelta: distinta en cada llamada. */
static void bp_cajam_fila(const bp_cajam_tarea *t, int64_t r, int y0, int y1, int64_t vuelta) {
    const bp_cajam_rejilla *g = t->im;
    const int nt = bp_cajam_tramos(t, r), *tr = t->tramos, xa = (int)g->xa;
    const double uno = (double)(1u << g->rp.bits), *mu = t->muestras;
    for (int k = 0; k < nt; k++) bp_cajam_muestras(t, r, tr[2 * k], tr[2 * k + 1]);
    for (int k = 0; k < nt; k++) {
        const int *p = g->celda + 2 * (tr[2 * k] - xa), *u = g->celda + 2 * (tr[2 * k + 1] - 1 - xa);
        const int de = p[0] < u[0] ? p[0] : u[0], a = p[1] > u[1] ? p[1] : u[1];
        for (int dx = de; dx <= a; dx++) {
            if (t->vista[dx] == vuelta) continue; /* ya, con un tramo anterior */
            t->vista[dx] = vuelta;
            const bp_reparto_col *c = &g->rp.cols[dx];
            double d[4] = {0.0, 0.0, 0.0, 0.0};
            for (int j = k; j < nt && tr[2 * j] < c->e; j++) {
                const int s = tr[2 * j] > c->s ? tr[2 * j] : c->s, e = tr[2 * j + 1] < c->e ? tr[2 * j + 1] : c->e;
                if (e > s) bp_cajam_sumar(mu + (size_t)(s - xa) * 4u, e - s, uno, d);
            }
            const int suelta[2] = {c->izq, c->der};
            for (int i = 0; i < 2; i++) {
                int j = k;
                while (j < nt && tr[2 * j + 1] <= suelta[i]) j++;
                if (suelta[i] < 0 || j >= nt || tr[2 * j] > suelta[i]) continue;
                bp_cajam_sumar(mu + (size_t)(suelta[i] - xa) * 4u, 1, (double)(i == 0 ? c->peso_izq : c->peso_der), d);
            }
            for (int q = 0; q < g->dy[3 * r]; q++) {
                const int y = g->dy[3 * r + 1 + q];
                if (y < y0 || y >= y1) continue;
                double *o = t->celdas + ((size_t)(y - y0) * (size_t)t->dst_w + (size_t)dx) * 4u;
                const double peso = (double)g->peso[2 * r + q];
                for (int i = 0; i < 4; i++) o[i] += peso * d[i];
            }
        }
    }
}

/* Los unos de la fila q entre las muestras de 1 bit a y b, a < b. */
static inline int bp_bits_tramo(const uint8_t *q, int a, int b) {
    int i = a >> 3;
    const int fin = (b - 1) >> 3;
    const unsigned de = 0xFFu >> (a & 7), hasta = 0xFF00u >> (((b - 1) & 7) + 1) & 0xFFu;
    if (i == fin) return __builtin_popcount(q[i] & de & hasta);
    int n = __builtin_popcount(q[i] & de) + __builtin_popcount(q[fin] & hasta);
    for (i++; i + 8 <= fin; i += 8) {
        uint64_t ocho;
        memcpy(&ocho, q + i, sizeof(ocho));
        n += __builtin_popcountll(ocho);
    }
    for (; i < fin; i++) n += __builtin_popcount(q[i]);
    return n;
}

/* La fila r de la máscara fina en t->fila. */
static void bp_cajam_alfas(const bp_cajam_tarea *t, int64_t r) {
    const bp_image_mask *m = t->fina;
    const bp_cajam_rejilla *g = t->ma;
    const double uno = (double)(1u << g->rp.bits);
    if (m->dos) { /* de 1 bit y con valores 0 y 1: se cuentan. Son sumas de enteros, exactas en double */
        const uint8_t *q = m->raw + (size_t)r * m->row_bytes;
        const int cero = m->info.lut[m->stencil ? 3 : 0] > 0.0f; /* un bit a cero, ¿se ve? */
        for (int dx = 0; dx < t->dst_w; dx++) {
            const bp_reparto_col *c = &g->rp.cols[dx];
            double d = 0.0;
            if (c->e > c->s) {
                const int n = c->e - c->s, unos = bp_bits_tramo(q, c->s, c->e);
                d = uno * (double)(cero ? n - unos : unos);
            }
            if (c->izq >= 0 && (q[c->izq >> 3] >> (7 - (c->izq & 7)) & 1) != cero) d += (double)c->peso_izq;
            if (c->der >= 0 && (q[c->der >> 3] >> (7 - (c->der & 7)) & 1) != cero) d += (double)c->peso_der;
            t->fila[dx] = d;
        }
        return;
    }
    double *mu = t->muestras;
    if (bp_mascara_en_tabla(m)) {
        const uint8_t *q = m->raw + (size_t)r * m->row_bytes;
        const float *alfa = m->info.lut + (m->stencil ? 3 : 0);
        for (int64_t x = g->xa; x < g->xb; x++) mu[x - g->xa] = (double)bp_clampf(alfa[4u * q[x]], 0.0f, 1.0f);
    } else {
        for (int64_t x = g->xa; x < g->xb; x++) mu[x - g->xa] = (double)bp_smask_alpha(m, m->info.img_w, m->info.img_h, x, r);
    }
    for (int dx = 0; dx < t->dst_w; dx++) {
        const bp_reparto_col *c = &g->rp.cols[dx];
        double d = 0.0;
        for (int x = c->s; x < c->e; x++) d += uno * mu[x - g->xa];
        if (c->izq >= 0) d += (double)c->peso_izq * mu[c->izq - g->xa];
        if (c->der >= 0) d += (double)c->peso_der * mu[c->der - g->xa];
        t->fila[dx] = d;
    }
}

/* Las filas de la rejilla que caen en las de celdas [y0, y1). */
static void bp_cajam_filas_de(const bp_cajam_rejilla *g, int y0, int y1, int64_t *r0, int64_t *r1) {
    *r0 = g->filas[2 * y0];
    *r1 = g->filas[2 * y0 + 1];
    for (int y = y0 + 1; y < y1; y++) {
        if (g->filas[2 * y] < *r0) *r0 = g->filas[2 * y];
        if (g->filas[2 * y + 1] > *r1) *r1 = g->filas[2 * y + 1];
    }
}

static void bp_cajam_pintar(const bp_cajam_tarea *t, int y0, int y1) {
    bp_pincel pincel;
    bp_pincel_iniciar(&pincel, t->surf, t->info);
    for (int dy = y0; dy < y1; dy++) {
        const double py = (double)(t->dy0 + t->info->en_y + dy) + 0.5;
        for (int dx = 0; dx < t->dst_w; dx++) {
            const size_t i = (size_t)(dy - y0) * (size_t)t->dst_w + (size_t)dx;
            const double *c = t->celdas + i * 4u, peso = t->im->ancho[dx] * t->im->alto[dy];
            if (!(c[3] > 0.0) || !(peso > 0.0)) continue;
            double u, v;
            bp_a_imagen(t->inv, (double)(t->dx0 + t->info->en_x + dx) + 0.5, py, &u, &v);
            if (u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0) continue;
            float a = (float)(c[3] / peso);
            if (t->fina) {
                const double suma = t->ma->ancho[dx] * t->ma->alto[dy];
                a *= suma > 0.0 ? (float)(t->alfas[i] / suma) : 0.0f;
            }
            const float sa = a * t->alpha, rgb[3] = {(float)(c[0] / c[3]), (float)(c[1] / c[3]), (float)(c[2] / c[3])};
            if (t->plan) memcpy(t->plan + ((size_t)dy * (size_t)t->dst_w + (size_t)dx) * 4u, (const float[4]){rgb[0], rgb[1], rgb[2], sa}, 16u);
            else if (sa > 0.0f) bp_pincel_pixel(&pincel, (t->dy0 + dy) * t->surf->w + t->dx0 + dx, rgb[0], rgb[1], rgb[2], sa, t->bm);
        }
    }
    bp_pincel_vaciar(&pincel);
}

static void *bp_cajam_obrero(void *arg) {
    const bp_cajam_tarea *t = (const bp_cajam_tarea *)arg;
    const size_t n = (size_t)t->dst_w;
    int64_t vuelta = 0, r0, r1;
    memset(t->vista, 0, n * sizeof(t->vista[0]));
    for (;;) {
        const int y0 = __atomic_fetch_add(t->tira, 1, __ATOMIC_RELAXED) * BP_CAJAM_TIRA;
        if (y0 >= t->dst_h) return NULL;
        const int y1 = y0 + BP_CAJAM_TIRA < t->dst_h ? y0 + BP_CAJAM_TIRA : t->dst_h;
        memset(t->celdas, 0, (size_t)(y1 - y0) * n * 4u * sizeof(double));
        bp_cajam_filas_de(t->im, y0, y1, &r0, &r1);
        for (int64_t r = r0; r < r1; r++) bp_cajam_fila(t, r, y0, y1, ++vuelta);
        if (t->fina) {
            const bp_cajam_rejilla *g = t->ma;
            memset(t->alfas, 0, (size_t)(y1 - y0) * n * sizeof(double));
            bp_cajam_filas_de(g, y0, y1, &r0, &r1);
            for (int64_t r = r0; r < r1; r++) {
                bp_cajam_alfas(t, r);
                for (int q = 0; q < g->dy[3 * r]; q++) {
                    const int y = g->dy[3 * r + 1 + q];
                    if (y < y0 || y >= y1) continue;
                    double *o = t->alfas + (size_t)(y - y0) * n;
                    const double peso = (double)g->peso[2 * r + q];
                    for (size_t i = 0; i < n; i++) o[i] += peso * t->fila[i];
                }
            }
        }
        bp_cajam_pintar(t, y0, y1);
    }
}

/* ¿Vale para bp_imagen_caja_mascara una máscara de mw x mh? fina: no mide lo mismo que la imagen. */
static bool bp_cajam_vale(bp_mat ctm, bool fina, int64_t mw, int64_t mh) {
    return !fina || (fabs(ctm.a) <= (double)mw && fabs(ctm.d) <= (double)mh && bp_caja_paso_vale(mw, mh, ctm));
}

/* Un plan con el color y la opacidad de cada píxel de dst_w x dst_h desde (dx0, dy0), a cero; NULL sin memoria. */
static bp_imagen_plan *bp_plan_de_pixeles(int dx0, int dy0, int dst_w, int dst_h, bp_blend_mode bm) {
    const size_t bytes = (size_t)dst_w * (size_t)dst_h * 4u * sizeof(float);
    bp_imagen_plan *p = bp_plan_nuevo(NULL, NULL, NULL, 0);
    if (p) p->px = (float *)calloc(1, bytes);
    if (!p || !p->px) {
        free(p);
        return NULL;
    }
    p->t.w.dx0 = p->px_x = dx0;
    p->t.w.bm = bm;
    p->t.b = p->px_w = dst_w;
    p->dy0 = p->px_y = dy0;
    p->dy1 = dy0 + dst_h;
    p->por = 1;
    p->bytes = sizeof(*p) + bytes;
    return p;
}

/* bp_render_masked_worker con reducción, por áreas (bp_cajam_obrero), para una imagen de 8 bits alineada y reducida en
 * los dos ejes, como en bp_imagen_caja, con /SMask o /Mask plantilla (smask, y fina si no mide lo mismo que la imagen) y sin clave de
 * color ni tinta. false sin pintar nada si no se puede. */
static bool bp_imagen_caja_mascara(const uint8_t *pixels, size_t pixels_len, size_t row_bytes,
                                   const bp_image_info *info, const bp_image_mask *smask, bool fina, bp_mat ctm,
                                   bp_mat inv, float alpha, bp_blend_mode bm, bp_surface *surf, int dx0, int dy0, int dx1,
                                   int dy1, int hilos) {
    if (!smask || !smask->raw || !bp_caja_medida_vale(info, ctm) || !bp_imagen_caja_vale(info, pixels_len, row_bytes)) return false;
    const int64_t mw = smask->info.img_w, mh = smask->info.img_h;
    if (!bp_cajam_vale(ctm, fina, mw, mh)) return false;
    const int dst_w = dx1 - dx0, dst_h = dy1 - dy0;
    if (dst_w <= 0 || dst_h <= 0) return true;
    const int tiras = (dst_h - 1) / BP_CAJAM_TIRA + 1;
    int nt = hilos < 1 ? 1 : hilos > 32 ? 32 : hilos, tira = 0;
    if (bp_caja_leidas(info, ctm, dst_w, dst_h) + (fina ? bp_caja_leidas(&smask->info, ctm, dst_w, dst_h) : 0.0) < 65536.0) nt = 1;
    if (nt > tiras) nt = tiras;
    bp_cajam_rejilla im, ma = {0};
    bool ok = bp_cajam_repartir(&im, info, ctm, dx0, dy0, dst_w, dst_h);
    if (ok && fina) ok = bp_cajam_repartir(&ma, &smask->info, ctm, dx0, dy0, dst_w, dst_h);
    double *sitio = NULL;
    if (ok) {
        const size_t w = (size_t)dst_w, alto = (size_t)(dst_h < BP_CAJAM_TIRA ? dst_h : BP_CAJAM_TIRA), m = (size_t)(im.xb - im.xa);
        const size_t mf = (size_t)(ma.xb - ma.xa), mu = 4u * m > mf ? 4u * m : mf;
        /* celdas, alfas, fila, muestras, rgba (4 m floats), vista y tramos (a lo sumo m + 2 enteros) */
        const size_t por = 4u * w * alto + (fina ? w * alto + w : 0u) + mu + 2u * m + w + m / 2u + 2u;
        sitio = (double *)malloc((size_t)nt * por * sizeof(double));
        ok = sitio != NULL;
        bp_imagen_plan *plan = ok && bp_img_captura ? bp_plan_de_pixeles(dx0, dy0, dst_w, dst_h, bm) : NULL;
        if (plan) bp_img_captura->plan = plan;
        else if (bp_img_captura) ok = false;
        bp_cajam_tarea ta[32];
        for (int i = 0; ok && i < nt; i++) {
            double *p = sitio + (size_t)i * por;
            ta[i] = (bp_cajam_tarea){.raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .info = info,
                                     .mascara = fina ? NULL : smask, .fina = fina ? smask : NULL, .im = &im, .ma = &ma, .inv = inv,
                                     .alpha = alpha, .bm = bm, .surf = surf, .dx0 = dx0, .dy0 = dy0, .dst_w = dst_w, .dst_h = dst_h,
                                     .tira = &tira, .celdas = p, .plan = plan ? plan->px : NULL};
            p += 4u * w * alto;
            if (fina) {
                ta[i].alfas = p;
                ta[i].fila = p + w * alto;
                p += w * alto + w;
            }
            ta[i].muestras = p;
            ta[i].rgba = (float *)(void *)(p + mu);
            ta[i].vista = (int64_t *)(void *)(p + mu + 2u * m);
            ta[i].tramos = (int *)(void *)(p + mu + 2u * m + w);
        }
        if (ok) bp_lanzar(bp_cajam_obrero, ta, sizeof(ta[0]), nt);
    }
    free(sitio);
    bp_cajam_soltar(&im);
    bp_cajam_soltar(&ma);
    return ok;
}

int bp_render_image_xobject(bp_doc *doc, bp_arena *arena, const bp_val *img_stm,
                            bp_mat ctm, float alpha, bp_blend_mode bm,
                            bp_surface *surf, int num_threads) {
    return bp_render_image_xobject_fill(doc, arena, img_stm, ctm, alpha, bm, surf, num_threads, NULL, NULL, NULL, NULL);
}

/* El /ColorTransform del filtro DCTDecode de la imagen, el último (ISO 32000-1, tabla 13): 0, 1, o -1 si no lo da. */
static int bp_color_transform(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    const bp_val *dp = bp_dict_get_resolved(doc, arena, dict, "DecodeParms");
    if (!dp) dp = bp_dict_get_resolved(doc, arena, dict, "DP");
    const bp_val *f = bp_dict_get_resolved(doc, arena, dict, "Filter");
    if (dp && dp->type == BP_VAL_ARRAY) {
        const int i = f && f->type == BP_VAL_ARRAY ? f->u.arr.len - 1 : 0;
        dp = i >= 0 && i < dp->u.arr.len ? bp_resolve(doc, arena, dp->u.arr.items[i]) : NULL;
    }
    if (!dp || dp->type != BP_VAL_DICT) return -1;
    const int64_t v = bp_val_int(bp_dict_get_resolved(doc, arena, dp, "ColorTransform"), -1);
    return v == 0 || v == 1 ? (int)v : -1;
}

/* CRITICAL STREAMING GIANT-IMAGE FAST PATH: ¿va por bp_render_giant_streaming? */
static bool bp_se_lee_a_trozos(const bp_image_info *info, const bp_val *img_stm, bool enmascarada) {
    if (info->img_w <= 0 || info->img_h <= 0 || info->comps <= 0) return false;
    /* Overflow-safe 64-bit byte count check */
    uint64_t total = UINT64_MAX;
    if ((uint64_t)info->img_w <= UINT64_MAX / (uint64_t)info->img_h) {
        const uint64_t px = (uint64_t)info->img_w * (uint64_t)info->img_h;
        if (px <= UINT64_MAX / (uint64_t)info->comps) total = px * (uint64_t)info->comps;
    }
    const bool pred_ok = info->predictor <= 1 || ((info->predictor == 2 || info->predictor >= 10) && info->pred_cols == info->img_w &&
                                                  info->pred_colors == info->comps && info->pred_bpc == 8);
    return (info->is_flate || info->is_raw) && info->bpc == 8 && !img_stm->u.stream.en_memoria && !enmascarada && !info->is_mask &&
           !info->transformacion && info->cs_type != BP_CS_LAB && pred_ok && total > 16ULL * 1024ULL * 1024ULL;
}

bool bp_imagen_a_trozos(bp_doc *doc, bp_arena *arena, const bp_val *img_stm) {
    if (!img_stm || img_stm->type != BP_VAL_STREAM) return false;
    const bp_val *dict = img_stm->u.stream.dict;
    const double w = bp_val_num(bp_dict_get_resolved(doc, arena, dict, "Width"), 0.0);
    const double h = bp_val_num(bp_dict_get_resolved(doc, arena, dict, "Height"), 0.0);
    bp_image_info info;
    /* lo corriente es que no lo sea, y sin leer el resto se sabe; de una con máscara o clave se dice que sí, por si no valen */
    return w * h * BP_CS_ESPECIAL_MAX > 16.0 * 1024.0 * 1024.0 && bp_parse_image_info(doc, arena, img_stm, &info) &&
           bp_se_lee_a_trozos(&info, img_stm, false);
}

/* ¿Pintan del todo todas las muestras de la imagen? Las de su máscara se miran, si son pocas; con muchas, o con clave de color,
 * que no. */
static bool bp_imagen_maciza(bp_doc *doc, bp_arena *arena, const bp_val *img_stm) {
    enum { POCAS = 4096 };
    const bp_val *dict = img_stm->u.stream.dict, *im = bp_dict_get_resolved(doc, arena, dict, "ImageMask"), *m = img_stm;
    bool plantilla = im && im->type == BP_VAL_BOOL && im->u.b;
    if (!plantilla) {
        if (bp_val_int(bp_dict_get_resolved(doc, arena, dict, "SMaskInData"), 0) > 0) return false;
        m = bp_dict_get_resolved(doc, arena, dict, "SMask");
        if (!m || m->type != BP_VAL_STREAM) {
            m = bp_dict_get_resolved(doc, arena, dict, "Mask");
            if (!m || m->type != BP_VAL_STREAM) return !m || m->type != BP_VAL_ARRAY;
            plantilla = true;
        }
    }
    const double w = bp_val_num(bp_dict_get_resolved(doc, arena, m->u.stream.dict, "Width"), 0.0);
    const double h = bp_val_num(bp_dict_get_resolved(doc, arena, m->u.stream.dict, "Height"), 0.0);
    static const double entera[4] = {0.0, 0.0, 1.0, 1.0};
    bp_image_mask mascara;
    if (!(w * h <= POCAS) || !bp_load_image_mask(doc, arena, m, plantilla, entera, 1, &mascara)) return false;
    const int64_t mw = mascara.info.img_w, mh = mascara.info.img_h;
    bool maciza = mw > 0 && mh > 0 && mw <= POCAS / mh;
    for (int64_t i = 0; maciza && i < mw * mh; i++) maciza = bp_smask_alpha(&mascara, mw, mh, i % mw, i / mw) >= 1.0f;
    bp_free_image_mask(&mascara);
    return maciza;
}

/* ¿Lleva la imagen alguna máscara, aunque no tape nada? */
static bool bp_imagen_con_mascara(bp_doc *doc, bp_arena *arena, const bp_val *dict) {
    static const char *const claves[] = {"ImageMask", "SMask", "Mask", "SMaskInData"};
    for (int i = 0; i < 4; i++) {
        const bp_val *m = bp_dict_get_resolved(doc, arena, dict, claves[i]);
        if (m && (m->type == BP_VAL_BOOL ? m->u.b : m->type != BP_VAL_NULL)) return true;
    }
    return false;
}

/* true si entre a y a + escala, menos de un píxel, no hay ningún centro: la fila (o la columna) en la que está su mitad. */
static bool bp_eje_fino(double *escala, double *origen) {
    const double a = fmin(*origen, *origen + *escala), b = fmax(*origen, *origen + *escala);
    /* con margen: uno en el borde puede quedar fuera */
    if (!(b - a > 1e-6) || !(b - a < 1.0) || !(fabs(a) < 1e6) || ceil(a - 0.499) <= b - 0.501) return false;
    const double p = floor(0.5 * (a + b) + 1e-6);
    *origen = *escala > 0.0 ? p : p + 1.0;
    *escala = *escala > 0.0 ? 1.0 : -1.0;
    return true;
}

/* La tira cuya fila ya es de las anteriores: si no tiene dentro ningún centro, no pinta. Con el borde justo en uno decidiría el último
 * bit, distinto en una ventana que en la página; con su mitad en el borde de un píxel, los centros le quedan lejos. El margen es solo
 * para ese bit, y no es una medida redonda: la que pisa un centro, aunque sea por una milésima, lo tapa, que se pinta después. */
static bool bp_eje_vacio(double *escala, double *origen) {
    const double nada = 1.0703e-6, a = fmin(*origen, *origen + *escala), b = fmax(*origen, *origen + *escala);
    if (!(b - a < 1.0 - nada) || !(fabs(a) < 1e6) || ceil(a - 0.5 + nada) <= b - 0.5 - nada) return false;
    const double mitad = *origen + 0.5 * *escala;
    *origen += floor(mitad + 0.5) - mitad;
    return true;
}

static void bp_tira_caja(bp_mat m, double v[4]) {
    v[0] = m.e + fmin(m.a, 0.0) + fmin(m.c, 0.0);
    v[1] = m.f + fmin(m.b, 0.0) + fmin(m.d, 0.0);
    v[2] = m.e + fmax(m.a, 0.0) + fmax(m.c, 0.0);
    v[3] = m.f + fmax(m.b, 0.0) + fmax(m.d, 0.0);
}

/* ¿Sigue v a t en el eje i (0, x; 1, y)? Igual de largas en el otro, y tocándose o montadas, sin que una caiga dentro de la otra. */
static bool bp_tira_sigue(const double t[4], const double v[4], int i) {
    const double nada = 0.010003, algo = 1e-6; /* que no son medidas redondas: lo que coincide no depende del último bit */
    const int j = 1 - i;
    if (!(fabs(t[j] - v[j]) < nada) || !(fabs(t[j + 2] - v[j + 2]) < nada)) return false;
    if (t[i] < v[i] - algo) return t[i + 2] < v[i + 2] - algo && t[i + 2] > v[i] - nada;
    return t[i] > v[i] + algo && t[i + 2] > v[i + 2] + algo && t[i] < v[i + 2] + nada;
}

/* La figura cortada en tiras de menos de un píxel: ¿tienen ya las anteriores a v el centro de la fila (o de la columna) que le daría
 * bp_eje_fino? Entonces la fila es de ellas, y rellenándola con v se perdería lo que hay. Una raya sobre un fondo cae dentro de él, y
 * bajo una foto, no es una tira más: es mucho más fina. */
static bool bp_tira_pintada(const bp_tiras *t, const double v[4], int i) {
    const double centro = floor(0.5 * (v[i] + v[i + 2]) + 1e-6) + 0.5;
    return bp_tira_sigue(t->tramo, v, i) && t->previa[i + 2] - t->previa[i] < 4.0 * (v[i + 2] - v[i]) + 1e-6 &&
           t->tramo[i] < centro - 1e-3 && t->tramo[i + 2] > centro + 1e-3;
}

bp_mat bp_imagen_fina(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, bp_tiras *tiras) {
    if (bp_cs_sin_marca(doc, arena, bp_dict_get_resolved(doc, arena, img_stm->u.stream.dict, "ColorSpace"))) return ctm; /* no pinta: ni tapa ni corta */
    double v[4];
    bp_tira_caja(ctm, v);
    if (!tiras->hay || memcmp(&tiras->ultima, &ctm, sizeof(ctm)) != 0) { /* puede llegar dos veces: al lienzo, y a pintarse si no cabe */
        double *t = tiras->tramo, *p = tiras->previa;
        for (int k = 0; k < 4; k++) {
            if (!tiras->hay) t[k] = 0.0;
            p[k] = tiras->hay ? tiras->caja[k] : 0.0;
        }
        const bool sigue = bp_tira_sigue(t, p, 0) || bp_tira_sigue(t, p, 1);
        for (int k = 0; k < 4; k++) t[k] = !sigue ? p[k] : k < 2 ? fmin(t[k], p[k]) : fmax(t[k], p[k]);
        const bool pinta = bp_mat_de_cuartos(ctm) && fmin(v[2] - v[0], v[3] - v[1]) < 4.0 + 1e-6 &&
                           !bp_imagen_con_mascara(doc, arena, img_stm->u.stream.dict);
        for (int k = 0; k < 4; k++) tiras->caja[k] = pinta ? v[k] : 0.0;
        tiras->hay = true;
        tiras->ultima = ctm;
    }
    const bool de_x = !bp_tira_pintada(tiras, v, 0), de_y = !bp_tira_pintada(tiras, v, 1);
    const double nada = 1.0 / 1024.0; /* píxeles que se tuerce como mucho una recta */
    bp_mat m = ctm;
    bool fina = false, vacia = false;
    /* la que no llega a un píxel ni a lo largo es una pieza de un dibujo (el módulo de un código QR), no una raya, y llenando cada una un
     * píxel saldría todo negro; las hechas de tiras largas, muy juntas, sí se oscurecen, igual o menos que en MuPDF, PDFium y Poppler */
    if (fmax(fmax(fabs(m.a), fabs(m.b)), fmax(fabs(m.c), fabs(m.d))) < 1.0 - 1e-6) return ctm;
    if (fabs(m.b) <= nada && fabs(m.c) <= nada) {
        vacia = !de_x && bp_eje_vacio(&m.a, &m.e);
        vacia |= !de_y && bp_eje_vacio(&m.d, &m.f);
        fina = de_x && bp_eje_fino(&m.a, &m.e);
        fina |= de_y && bp_eje_fino(&m.d, &m.f);
        m.b = m.c = 0.0;
    } else if (fabs(m.a) <= nada && fabs(m.d) <= nada) {
        vacia = !de_x && bp_eje_vacio(&m.c, &m.e);
        vacia |= !de_y && bp_eje_vacio(&m.b, &m.f);
        fina = de_x && bp_eje_fino(&m.c, &m.e);
        fina |= de_y && bp_eje_fino(&m.b, &m.f);
        m.a = m.d = 0.0;
    }
    if (vacia) return bp_imagen_a_trozos(doc, arena, img_stm) ? ctm : m; /* las que se leen a trozos no van por centros */
    return fina && bp_imagen_maciza(doc, arena, img_stm) ? m : ctm;
}

/* Acaba bp_pintar_imagen con una captura en marcha: lo leído pasa al plan, si lo hay; si no, se suelta. */
static int bp_imagen_apartar(bool hecho, const bp_image_info *info, bp_muestras *m, size_t len, bp_image_mask *smask) {
    bp_imagen_plan *p = bp_img_captura->plan;
    if (hecho && p) {
        p->pixeles = *m;
        if (m->jpeg) len = stbi_kripta_ocupa((const stbi_kripta_planos *)m->jpeg);
        p->bytes += sizeof(*p) + len + (p->mascara ? p->mascara->raw_len : 0u) + (size_t)(p->t.w.dx1 - p->t.w.dx0) * (p->t.pesos ? 20u : 12u) + bp_func_bytes(info->tinta) +
                    (p->fina.cols ? (size_t)p->fina.n * sizeof(*p->fina.cols) : 0u);
        return 0;
    }
    if (!hecho) bp_img_captura->no = true;
    if (smask) bp_free_image_mask(smask);
    bp_func_free(info->tinta);
    bp_muestras_soltar(m);
    return 0;
}

/* bp_render_image_xobject_fill con el diccionario ya leído en info. */
static int bp_pintar_imagen(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_image_info info,
                            bp_mat ctm, float alpha, bp_blend_mode bm,
                            bp_surface *surf, int num_threads, bp_mascara_imagen *mascara, const int *caja, const uint8_t *dentro) {
    /* Máscaras de la imagen (8.9.6): /SMask (luminancia = alfa), /Mask flujo (plantilla: alfa = 1 - muestra) o
     * /Mask matriz (clave de color). La opacidad embebida de un JPX tiene prioridad sobre /Mask y /SMask
     * (ISO 32000-2, tabla 87 y 11.6.4.3). /SMaskInData 0 deja vigentes las máscaras externas. */
    const bp_val *dict = img_stm->u.stream.dict;
    const bool en_datos = info.is_jpx && !info.is_mask &&
                          bp_val_int(bp_dict_get_resolved(doc, arena, dict, "SMaskInData"), 0) > 0;
    const bool externas = !info.is_mask && !en_datos;
    bp_val *smask_val = externas ? bp_dict_get_resolved(doc, arena, dict, "SMask") : NULL;
    bool mask_is_stencil = false;
    bool has_smask = (smask_val && smask_val->type == BP_VAL_STREAM);
    double colorkey_vals[2 * BP_CS_ESPECIAL_MAX];
    int colorkey_n = 0;
    if (!has_smask && externas) {
        bp_val *mask_val = bp_dict_get_resolved(doc, arena, dict, "Mask");
        if (mask_val && mask_val->type == BP_VAL_STREAM) {
            smask_val = mask_val;
            mask_is_stencil = true;
            has_smask = true;
        } else if (mask_val && mask_val->type == BP_VAL_ARRAY) {
            int len = (int)mask_val->u.arr.len;
            bool ok = (len >= 2 && len <= 2 * BP_CS_ESPECIAL_MAX && (len & 1) == 0);
            for (int i = 0; ok && i < len; i++) {
                bp_val *v = bp_resolve(doc, arena, mask_val->u.arr.items[i]);
                if (!v || (v->type != BP_VAL_INT && v->type != BP_VAL_REAL)) ok = false;
                else colorkey_vals[i] = bp_val_num(v, 0.0);
            }
            if (ok) colorkey_n = len / 2;
        }
    }
    bool has_colorkey = (colorkey_n > 0);

    /* Compute destination bounding box on surf from unit square [0..1]^2 */
    double xs[4], ys[4];
    bp_mat_apply(ctm, 0.0, 0.0, &xs[0], &ys[0]);
    bp_mat_apply(ctm, 1.0, 0.0, &xs[1], &ys[1]);
    bp_mat_apply(ctm, 0.0, 1.0, &xs[2], &ys[2]);
    bp_mat_apply(ctm, 1.0, 1.0, &xs[3], &ys[3]);

    double minx = xs[0], maxx = xs[0], miny = ys[0], maxy = ys[0];
    for (int i = 1; i < 4; i++) {
        if (xs[i] < minx) minx = xs[i];
        if (xs[i] > maxx) maxx = xs[i];
        if (ys[i] < miny) miny = ys[i];
        if (ys[i] > maxy) maxy = ys[i];
    }

    int dx0 = dentro ? caja[0] : bp_ent(floor(minx));
    int dy0 = dentro ? caja[1] : bp_ent(floor(miny));
    int dx1 = dentro ? caja[2] : bp_ent(ceil(maxx));
    int dy1 = dentro ? caja[3] : bp_ent(ceil(maxy));
    if (dx0 < 0) dx0 = 0;
    if (dy0 < 0) dy0 = 0;
    if (dx1 > surf->w) dx1 = surf->w;
    if (dy1 > surf->h) dy1 = surf->h;
    if (caja) {
        if (dx0 < caja[0]) dx0 = caja[0];
        if (dy0 < caja[1]) dy0 = caja[1];
        if (dx1 > caja[2]) dx1 = caja[2];
        if (dy1 > caja[3]) dy1 = caja[3];
    }
    if (dx0 >= dx1 || dy0 >= dy1) return 0;

    if (bp_se_lee_a_trozos(&info, img_stm, has_smask || has_colorkey)) {
        if (bp_img_captura) {
            bp_img_captura->no = true;
            return 0;
        }
        bp_img_guardada *g = bp_img_entera(doc, arena, img_stm, &info);
        if (g) { /* como si no viniera comprimida */
            info.is_flate = false;
            info.predictor = 1;
        }
        const int r = bp_render_giant_streaming(doc, img_stm, g ? g->px : NULL, &info, ctm, alpha, bm,
                                                surf, dx0, dy0, dx1, dy1, num_threads);
        bp_img_dejar(g);
        return r;
    }

    /* Normal-sized image path requires float surface */
    if (!surf->rgba) return -2;
    bp_vt_pagina(surf, &ctm, &info.en_x, &info.en_y);
    bp_mat inv_ctm;
    if (!bp_mat_invert(ctm, &inv_ctm)) return 0;
    double vista[4]; /* de la imagen */
    bp_caja_vista(inv_ctm, dx0 + info.en_x, dy0 + info.en_y, dx1 + info.en_x, dy1 + info.en_y, vista);

    __attribute__((cleanup(bp_jbig2_dejar))) bp_jbig2_previa previa = {0};
    if (has_smask && num_threads > 1 && (info.is_jpx || info.is_dct)) bp_jbig2_adelantar(doc, arena, smask_val, &previa);
    const int hilos = previa.dict && num_threads > 2 ? num_threads - 1 : num_threads; /* para la imagen */
    /* El JPEG grande en gris o RGB, sin máscara, tinta ni Cal, reducido y con los ejes de la página es de bp_imagen_caja, que suma sus
     * filas una a una: se le dan los planos y va pidiendo las filas (bp_caja_obrero), y la imagen entera, que son tres bytes por
     * muestra, no llega a existir. Más reducido, o con perfil o Cal, que en la lista no entran, es de bp_imagen_lejos. Si al final no va por ninguna de
     * las dos, se convierte entera más abajo y sigue como siempre. */
    const size_t por_filas = has_smask || has_colorkey || !bp_por_filas_vale(&info, ctm, !bp_img_captura) ? 0 : bp_img_captura ? bp_img_captura->queda : SIZE_MAX;
    bp_muestras m;
    if (!bp_muestras_de(doc, arena, img_stm, &info, false, has_colorkey, hilos, por_filas, &m)) {
        if (m.no_cabe) bp_img_captura->no = true; /* solo se mide con una captura en marcha */
        return -1;
    }
    info.jpeg = m.jpeg;
    uint8_t *pixels = m.px;
    size_t pixels_len = m.n;

    if (info.is_dct) {
        const int jpeg_comps = info.comps; /* los del /ColorSpace del diccionario */
        const size_t npx = (size_t)m.w * (size_t)m.h;
        info.img_w = m.w;
        info.img_h = m.h;
        info.bpc = 8;
        if (m.propias || (jpeg_comps == 4 && m.ch == 4)) {
            pixels_len = npx * (size_t)jpeg_comps;
        } else {
            info.transformacion = NULL; /* es para otras componentes */
            if (jpeg_comps == 4) {
                /* El /ColorSpace dice cuatro y el JPEG trae menos: su RGB (sin el alfa de stbi). */
                if (!bp_muestras_propias(&m)) {
                    bp_muestras_soltar(&m);
                    return -1;
                }
                pixels = m.px;
                for (size_t i = 0; i < npx; i++) memmove(pixels + 3 * i, pixels + 4 * i, 3);
            }
            bool jdec = !info.is_default_decode && (jpeg_comps == 1 || jpeg_comps == 3);
            double jdmin[3], jdmax[3];
            for (int c = 0; c < 3; c++) {
                /* /Decode en DCTDecode (8.9.5.2): se aplica a las muestras del JPEG; uno gris vale para R, G y B. */
                jdmin[c] = jdec ? info.dmin[jpeg_comps == 1 ? 0 : c] : 0.0;
                jdmax[c] = jdec ? info.dmax[jpeg_comps == 1 ? 0 : c] : 1.0;
            }
            info.comps = 3;
            info.cs_type = BP_CS_RGB;
            for (int c = 0; c < 3; c++) { info.dmin[c] = jdmin[c]; info.dmax[c] = jdmax[c]; }
            info.is_default_decode = !jdec;
            pixels_len = npx * 3u;
        }
    }

    uint8_t *alfa = NULL; /* la opacidad que trae el propio JPX */
    if (info.is_jpx) {
        /* Con dos muestras por píxel basta; con máscaras, que van por muestras de la imagen, se dejan todas. */
        const double pw = 2.0 / hypot(inv_ctm.a, inv_ctm.c), ph = 2.0 / hypot(inv_ctm.b, inv_ctm.d);
        const bool entera = has_smask || has_colorkey || info.transformacion;
        const uint32_t min_w = !entera && pw < (double)BP_IMG_MAX_LADO ? (uint32_t)pw + 1u : UINT32_MAX;
        const uint32_t min_h = !entera && ph < (double)BP_IMG_MAX_LADO ? (uint32_t)ph + 1u : UINT32_MAX;
        if (!bp_muestras_jpx(doc, arena, img_stm, &info, min_w, min_h, vista, hilos, en_datos ? &alfa : NULL, &m)) return -1;
        pixels = m.px;
        pixels_len = m.n;
    }

    size_t row_bytes = ((size_t)info.img_w * (size_t)info.comps * (size_t)info.bpc + 7u) / 8u;
    double step_x = hypot(inv_ctm.a, inv_ctm.c) * (double)info.img_w;
    double step_y = hypot(inv_ctm.b, inv_ctm.d) * (double)info.img_h;

    if (info.transformacion) {
        info.tinta = bp_func_compile(doc, arena, info.transformacion);
        if (!info.tinta) {
            bp_muestras_soltar(&m);
            return -1;
        }
        bp_func_por_pixel(info.tinta);
    }

    if (has_colorkey && colorkey_n != info.comps) has_colorkey = false;
    if (has_colorkey && info.jpx_bits > 0 && info.jpx_bits != 8 && info.cs_type != BP_CS_INDEXED) {
        /* 8.9.6.4: los rangos van en las muestras del JPX, y aquí ya están a 8 bits. */
        const double tope = ldexp(1.0, info.jpx_bits) - 1.0;
        for (int i = 0; i < 2 * colorkey_n; i++) colorkey_vals[i] = floor(colorkey_vals[i] / tope * 255.0 + 0.5);
    }
    bp_image_mask smask;
    memset(&smask, 0, sizeof(smask));
    bool smask_on = has_smask && bp_load_image_mask(doc, arena, smask_val, mask_is_stencil, vista, num_threads, &smask);
    if (alfa) {
        smask = (bp_image_mask){.raw = alfa, .raw_len = (size_t)info.img_w * (size_t)info.img_h, .row_bytes = (size_t)info.img_w,
                                .info = {.img_w = info.img_w, .img_h = info.img_h, .bpc = 8, .comps = 1,
                                         .cs_type = BP_CS_GRAY, .dmax = {1.0}}};
        smask_on = true;
    }
    if (mascara) {
        if (*mascara == BP_IM_SOLO_FORMA && smask_on && (alfa || !mask_is_stencil)) {
            smask.info.dmin[0] = smask.info.dmax[0] = 1.0;
            smask.info.is_default_decode = smask.dos = false;
            bp_lut_muestras(&smask.info, NULL, (double)smask.info.img_w * (double)smask.info.img_h);
        }
        if (smask_on && (alfa || !mask_is_stencil)) *mascara = BP_IM_ALFA;
        else if (smask_on || has_colorkey) *mascara = BP_IM_FORMA;
    }
    smask.info.en_x = info.en_x;
    smask.info.en_y = info.en_y;
    const bp_val *matte = smask_on && !alfa && !mask_is_stencil
        ? bp_dict_get_resolved(doc, arena, smask_val->u.stream.dict, "Matte") : NULL;
    if (matte && matte->type == BP_VAL_ARRAY && matte->u.arr.len >= 1 && matte->u.arr.len <= BP_CS_ESPECIAL_MAX) {
        double color[BP_CS_ESPECIAL_MAX];
        for (int i = 0; i < matte->u.arr.len; i++) color[i] = bp_val_num(bp_resolve(doc, arena, matte->u.arr.items[i]), 0.0);
        if (bp_muestras_propias(&m)) {
            pixels = m.px;
            bp_quitar_matte(&info, &pixels, &pixels_len, &smask, color, matte->u.arr.len, num_threads);
            m.px = pixels;
        }
        row_bytes = ((size_t)info.img_w * (size_t)info.comps * (size_t)info.bpc + 7u) / 8u;
    }
    /* La ruta con máscara trata cada muestra en su espacio de origen antes
     * de interpolar. También sirve para las tintas sin máscara. */
    if (smask_on || has_colorkey || info.tinta) {
        /* Con máscara: bp_render_masked_worker (de kret), por filas y en hilos como abajo. */
        int mh = dy1 - dy0, mw = dx1 - dx0;
        const double lecturas = bp_imagen_lecturas(mw, mh, step_x, step_y);
        const bool fina = smask_on && (smask.info.img_w != info.img_w || smask.info.img_h != info.img_h);
        /* la máscara de otra medida se lee aparte, y en un escaneo por capas es lo que más cuesta */
        const double de_mascara = fina ? bp_imagen_lecturas(mw, mh, step_x * (double)smask.info.img_w / (double)info.img_w,
                                                            step_y * (double)smask.info.img_h / (double)info.img_h) : 0.0;
        int mt = bp_imagen_hilos(num_threads, mh, lecturas + de_mascara);
        const double conversiones = bp_imagen_conversiones(doc, &info, mw, mh, step_x, step_y, lecturas);
        bp_lut_muestras(&info, info.tinta, conversiones);
        bp_mask_worker_args margs[32];
        if (bp_reducida(step_x, step_y) && smask_on && !has_colorkey && !info.tinta &&
            bp_imagen_caja_mascara(pixels, pixels_len, row_bytes, &info, &smask, fina, ctm, inv_ctm, alpha, bm, surf,
                                   dx0, dy0, dx1, dy1, num_threads)) {
            bp_free_image_mask(&smask);
            bp_func_free(info.tinta);
            bp_muestras_soltar(&m);
            return 0;
        }
        if (mt == 1 && !bp_img_captura) mt = bp_imagen_hilos_color(&info, num_threads, mh, lecturas + de_mascara, conversiones, 65536.0);
        const bp_mask_worker_args comun = {
            .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .info = &info,
            .native_w = info.img_w, .native_h = info.img_h,
            .smask = smask_on && !fina ? &smask : NULL, .fina = fina ? &smask : NULL,
            .colorkey = has_colorkey ? colorkey_vals : NULL,
            .dentro = dentro, .inv_ctm = inv_ctm, .alpha = alpha, .bm = bm, .surf = surf, .dx0 = dx0, .dx1 = dx1,
            .step_x = step_x, .step_y = step_y
        };
        const bool con_tabla = bp_tabla_bytes(doc, info.img_w, info.img_h, step_x, step_y, (uint64_t)mw * (uint64_t)mh) > 0;
        const bp_bucle bucle = con_tabla ? BP_BUCLE_TABLA : BP_BUCLE_MASCARA;
        const bool filas = bp_imagen_filas(&comun, bucle, dy0, dy1, mt) || bp_imagen_girada(&comun, bucle, dy0, dy1, mt);
        if (bp_img_captura) return bp_imagen_apartar(filas, &info, &m, pixels_len, &smask);
        /* La tabla de muestras ya enmascaradas, como en bp_render_normal_worker. */
        const bool sobra = filas || (bp_nitida_por_area(&info, step_x, step_y) && bp_mask_indices(&comun));
        size_t tabla_bytes = sobra ? 0 : bp_tabla_bytes(doc, info.img_w, info.img_h, step_x, step_y, (uint64_t)mw * (uint64_t)mh);
        float *tabla = tabla_bytes ? (float *)malloc(tabla_bytes) : NULL;
        if (tabla_bytes && !tabla) bp_pintura_dudosa();
        if (tabla) {
            int ty0[32], ty1[32];
            int nt = bp_tabla_tareas(info.img_h, (int64_t)info.img_w * info.img_h, mt, ty0, ty1);
            for (int t = 0; t < nt; t++) {
                margs[t] = comun;
                margs[t].tabla = tabla;
                margs[t].y_start = ty0[t];
                margs[t].y_end = ty1[t];
            }
            bp_lanzar(bp_mask_tabla_worker, margs, sizeof(margs[0]), nt);
        }
        int per = mh / mt, rem2 = mh % mt, y = dy0;
        for (int t = 0; !filas && t < mt; t++) {
            int span = per + (t < rem2 ? 1 : 0);
            margs[t] = comun;
            margs[t].tabla = tabla;
            margs[t].y_start = y;
            margs[t].y_end = y + span;
            y += span;
        }
        if (!filas) bp_lanzar(bp_render_masked_worker, margs, sizeof(margs[0]), mt);
        free(tabla);
        bp_free_image_mask(&smask);
        bp_func_free(info.tinta);
        bp_muestras_soltar(&m);
        return 0;
    }

    int dst_h = dy1 - dy0;
    int dst_w = dx1 - dx0;
    const double lecturas = bp_imagen_lecturas(dst_w, dst_h, step_x, step_y);
    int nthreads = bp_imagen_hilos(num_threads, dst_h, lecturas);
    if (bp_reducida(step_x, step_y) &&
        bp_imagen_caja(pixels, pixels_len, row_bytes, &info, ctm, inv_ctm, alpha, bm, surf, dx0, dy0, dx1, dy1, num_threads)) {
        if (bp_img_captura) return bp_imagen_apartar(true, &info, &m, pixels_len, NULL);
        bp_muestras_soltar(&m);
        return 0;
    }
    const double conversiones = bp_imagen_conversiones(doc, &info, dst_w, dst_h, step_x, step_y, lecturas);
    bp_lut_muestras(&info, NULL, conversiones);
    if (m.jpeg && !bp_img_captura) {
        const bp_norm_worker_args lejos = {.raw_len = pixels_len, .row_bytes = row_bytes, .info = &info, .dentro = dentro, .inv_ctm = inv_ctm,
                                           .alpha = alpha, .bm = bm, .surf = surf, .dx0 = dx0, .dx1 = dx1, .y_start = dy0, .y_end = dy1,
                                           .step_x = step_x, .step_y = step_y};
        if (bp_imagen_lejos(&lejos, (const stbi_kripta_planos *)m.jpeg, num_threads, lecturas)) {
            bp_muestras_soltar(&m);
            return 0;
        }
    }
    if (m.jpeg) { /* no ha ido por filas: la imagen entera, como si se hubiera leído así */
        uint8_t *todo = (uint8_t *)malloc(pixels_len + 8u);
        if (!todo || !stbi_kripta_todo((const stbi_kripta_planos *)m.jpeg, todo)) {
            free(todo);
            bp_muestras_soltar(&m);
            return -1;
        }
        stbi_kripta_cerrar((stbi_kripta_planos *)m.jpeg);
        m.jpeg = NULL;
        info.jpeg = NULL;
        m.px = pixels = todo;
    }
    if (nthreads == 1 && !bp_img_captura) nthreads = bp_imagen_hilos_color(&info, num_threads, dst_h, lecturas, conversiones, 65536.0);
    if ((info.bpc == 2 || info.bpc == 4) && info.lut_tipo == 1 && !info.is_mask && bp_reducida(step_x, step_y) &&
        lecturas >= 0.5 * (double)info.img_w * (double)info.img_h) { /* si se ve menos, no compensa abrirla entera */
        bp_muestras_a_bytes(&m, &info, &row_bytes);
        pixels = m.px;
        pixels_len = m.n;
    }

    const bp_mask_worker_args filas = {.raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .info = &info,
                                       .native_w = info.img_w, .native_h = info.img_h, .dentro = dentro, .inv_ctm = inv_ctm, .alpha = alpha,
                                       .bm = bm, .surf = surf, .dx0 = dx0, .dx1 = dx1, .step_x = step_x, .step_y = step_y};
    bp_bits dos;
    const bp_bits *bits = bp_reducida(step_x, step_y) && bp_bits_iniciar(&dos, &info, pixels_len, row_bytes, step_x, step_y) ? &dos : NULL;
    const bool hecho = (bits && !dentro && bp_bits_reducida(&filas, bits, dy0, dy1, nthreads)) ||
                       bp_imagen_filas(&filas, BP_BUCLE_NORMAL, dy0, dy1, nthreads) ||
                       bp_imagen_girada(&filas, BP_BUCLE_NORMAL, dy0, dy1, nthreads) ||
                       (!bits && bp_img_captura && bp_cuarto_guardar(&filas, dy0, dy1));
    if (bp_img_captura) return bp_imagen_apartar(hecho, &info, &m, pixels_len, NULL);
    if (hecho) {
        bp_muestras_soltar(&m);
        return 0;
    }

    /* Sin la media de la reducción (pasos de hasta 1,5 muestras por píxel), cada muestra se lee para varios
     * píxeles (cuatro veces cada una en el bilineal): si la imagen no es mucho mayor que lo que se pinta, se
     * decodifica una sola vez en una tabla, repartida por filas. */
    const bool sobra = bp_nitida_por_area(&info, step_x, step_y) && bp_indices_en_tabla(&info, NULL, pixels_len, row_bytes);
    size_t tabla_bytes = bits || sobra ? 0 : bp_tabla_bytes(doc, info.img_w, info.img_h, step_x, step_y, (uint64_t)dst_w * (uint64_t)dst_h);
    float *tabla = tabla_bytes ? (float *)malloc(tabla_bytes) : NULL;
    if (tabla) {
        int ty0[32], ty1[32];
        int nt = bp_tabla_tareas(info.img_h, (int64_t)info.img_w * info.img_h, nthreads, ty0, ty1);
        bp_norm_worker_args ta[32];
        for (int t = 0; t < nt; t++) {
            ta[t] = (bp_norm_worker_args){
                .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .tabla = tabla, .info = &info,
                .y_start = ty0[t], .y_end = ty1[t]
            };
        }
        bp_lanzar(bp_norm_tabla_worker, ta, sizeof(ta[0]), nt);
    }

    if (nthreads <= 1) {
        bp_norm_worker_args args = {
            .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .tabla = tabla,
            .info = &info, .dentro = dentro, .bits = bits, .inv_ctm = inv_ctm, .alpha = alpha, .bm = bm,
            .surf = surf, .dx0 = dx0, .dx1 = dx1, .y_start = dy0, .y_end = dy1,
            .step_x = step_x, .step_y = step_y
        };
        bp_render_normal_worker(&args);
    } else {
        bp_norm_worker_args wargs[32];
        int rows_per = dst_h / nthreads;
        int rem = dst_h % nthreads;
        int cur_y = dy0;
        for (int t = 0; t < nthreads; t++) {
            int span = rows_per + (t < rem ? 1 : 0);
            wargs[t] = (bp_norm_worker_args){
                .raw = pixels, .raw_len = pixels_len, .row_bytes = row_bytes, .tabla = tabla,
                .info = &info, .dentro = dentro, .bits = bits, .inv_ctm = inv_ctm, .alpha = alpha, .bm = bm,
                .surf = surf, .dx0 = dx0, .dx1 = dx1,
                .y_start = cur_y, .y_end = cur_y + span,
                .step_x = step_x, .step_y = step_y
            };
            cur_y += span;
        }
        bp_lanzar(bp_render_normal_worker, wargs, sizeof(wargs[0]), nthreads);
    }

    free(tabla);
    bp_muestras_soltar(&m);

    return 0;
}

/* bp_imagen_en con el diccionario ya leído en info. */
static int bp_imagen_leida(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_image_info info, bp_mat ctm, float alpha,
                           bp_blend_mode bm, const bp_capa *capa, bp_surface *surf, int num_threads, const float *fill_rgb,
                           bp_mascara_imagen *mascara, const int *caja, const uint8_t *dentro) {
    if (info.sin_tinta) return 0;
    info.capa = capa;
    if (info.is_mask && fill_rgb) {
        for (int c = 0; c < 3; c++) info.mask_rgb[c] = bp_clampf(fill_rgb[c], 0.0f, 1.0f);
    }
    /* Hacer las tablas cuesta como unas tres mil muestras. */
    kripta_cal_tabla *tabla = info.cal.hay && info.img_w * info.img_h > 4096 ? kripta_cal_tabla_nueva(&info.cal) : NULL;
    info.cal_tabla = tabla;
    const int r = bp_pintar_imagen(doc, arena, img_stm, info, ctm, alpha, bm, surf, num_threads, mascara, caja, dentro);
    if (bp_img_captura && bp_img_captura->plan) {
        bp_img_captura->plan->cal = tabla;
        if (tabla) bp_img_captura->plan->bytes += kripta_cal_tabla_bytes(tabla);
    } else {
        free(tabla);
    }
    return r;
}

/* Como bp_render_image_xobject. Una ImageMask (stencil) pinta con fill_rgb (ISO 32000-1, 8.9.6.2).
 * mascara indica qué máscara de la propia imagen se aplicó, incluida la del JPX. Con caja [x0, y0, x1, y1), solo se
 * pinta dentro; NULL, en toda la superficie. Con dentro, de w x h, que pide una caja y no vale para las que se leen a trozos, se
 * pintan sus píxeles, y no los que tienen el centro en la imagen. */
static int bp_imagen_en(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, float alpha, bp_blend_mode bm,
                        const bp_capa *capa, bp_surface *surf, int num_threads, const float *fill_rgb,
                        bp_mascara_imagen *mascara, const int *caja, const uint8_t *dentro) {
    if (mascara && *mascara != BP_IM_SOLO_FORMA) *mascara = BP_IM_SIN_MASCARA;
    if (!doc || !img_stm || !surf || (!surf->rgba && !surf->rgba8_direct) || surf->w <= 0 || surf->h <= 0) return -1;
    if (alpha <= 0.0f) return 0;

    bp_image_info info;
    if (!bp_parse_image_info(doc, arena, img_stm, &info)) return -1;
    return bp_imagen_leida(doc, arena, img_stm, info, ctm, alpha, bm, capa, surf, num_threads, fill_rgb, mascara, caja, dentro);
}

int bp_render_image_xobject_fill(bp_doc *doc, bp_arena *arena, const bp_val *img_stm,
                                 bp_mat ctm, float alpha, bp_blend_mode bm,
                                 bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                 const int *caja, const uint8_t *dentro) {
    return bp_imagen_en(doc, arena, img_stm, ctm, alpha, bm, NULL, surf, num_threads, fill_rgb, mascara, caja, dentro);
}

int bp_render_image_xobject_capa(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, const bp_capa *capa,
                                 bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                 const int *caja, const uint8_t *dentro) {
    return bp_imagen_en(doc, arena, img_stm, ctm, 1.0f, BP_BM_NORMAL, capa, surf, num_threads, fill_rgb, mascara, caja, dentro);
}

/* ¿La pintará bp_imagen_caja? Con lo que dice el diccionario, antes de leerla. */
static bool bp_caja_se_espera(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, const bp_image_info *info, bp_mat ctm) {
    const bp_val *dict = img_stm->u.stream.dict, *sm = bp_dict_get_resolved(doc, arena, dict, "SMask"), *ma = bp_dict_get_resolved(doc, arena, dict, "Mask");
    if (!(sm && sm->type == BP_VAL_STREAM)) sm = ma;
    if ((sm && sm->type == BP_VAL_ARRAY) || (info->is_jpx && bp_val_int(bp_dict_get_resolved(doc, arena, dict, "SMaskInData"), 0) > 0)) return false;
    if (sm && sm->type == BP_VAL_STREAM) {
        const int64_t mw = bp_val_int(bp_dict_get_resolved(doc, arena, sm->u.stream.dict, "Width"), 0);
        const int64_t mh = bp_val_int(bp_dict_get_resolved(doc, arena, sm->u.stream.dict, "Height"), 0);
        if (!bp_cajam_vale(ctm, mw != info->img_w || mh != info->img_h, mw, mh)) return false;
    }
    const size_t fila = (size_t)info->img_w * (size_t)info->comps;
    return bp_caja_medida_vale(info, ctm) && bp_imagen_caja_vale(info, fila * (size_t)info->img_h, fila);
}

/* ¿Vale para el lienzo una reducida y girada un cuarto de vuelta? Las que lee sin más bp_render_normal_worker: ni máscara, ni tintas, ni 1 bit
 * (que lleva aparte sus sumas), ni un JPX, que puede salir de otra medida. */
static bool bp_cuarto_vale(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, const bp_image_info *info) {
    const bp_val *dict = img_stm->u.stream.dict, *sm = bp_dict_get_resolved(doc, arena, dict, "SMask"), *ma = bp_dict_get_resolved(doc, arena, dict, "Mask");
    if ((sm && sm->type == BP_VAL_STREAM) || (ma && (ma->type == BP_VAL_STREAM || ma->type == BP_VAL_ARRAY))) return false;
    return !info->is_mask && !info->is_jpx && !info->transformacion && info->bpc > 1;
}

/* ¿Y girada o inclinada, sin reducir? Las que pinta bp_imagen_girada. */
static bool bp_girada_vale(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, const bp_image_info *info, double paso_x, double paso_y) {
    const bp_val *clave = bp_dict_get_resolved(doc, arena, img_stm->u.stream.dict, "Mask");
    if (info->is_jpx || bp_nitida_por_area(info, paso_x, paso_y)) return false;
    return bp_ampliada_nitida(info) || (BP_SUMA4_ORDEN != 0 && !(clave && clave->type == BP_VAL_ARRAY));
}

/* ¿Vale para el lienzo una de 1 bit reducida y con los ejes de la página? Sin máscara ni tintas, y que no sea una plantilla. */
static bool bp_bits_se_espera(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, const bp_image_info *info) {
    const bp_val *dict = img_stm->u.stream.dict, *sm = bp_dict_get_resolved(doc, arena, dict, "SMask"), *ma = bp_dict_get_resolved(doc, arena, dict, "Mask");
    if ((sm && sm->type == BP_VAL_STREAM) || (ma && (ma->type == BP_VAL_STREAM || ma->type == BP_VAL_ARRAY))) return false;
    return info->bpc == 1 && info->comps == 1 && !info->is_mask && !info->is_jpx && !info->is_dct && !info->transformacion;
}

/* Los bytes que guardará su plan, con lo que dicen los diccionarios: las muestras de la imagen y de su máscara; o, si va reducida con
 * máscara (bp_imagen_caja_mascara), los píxeles ya hechos. De un JPX, que puede salir reducido (bp_jpx), los que tendrá al menos. */
static double bp_imagen_plan_espera(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, const bp_image_info *info, bp_mat ctm, bp_mat inv,
                                    bool reducida, const bp_surface *surf) {
    const bp_val *dict = img_stm->u.stream.dict, *sm = bp_dict_get_resolved(doc, arena, dict, "SMask");
    if (!(sm && sm->type == BP_VAL_STREAM)) sm = bp_dict_get_resolved(doc, arena, dict, "Mask");
    double w = (double)info->img_w, h = (double)info->img_h, mascara = 0.0;
    if (sm && sm->type == BP_VAL_STREAM) {
        if (reducida) return fmin(fabs(ctm.a) + 2.0, (double)surf->w) * fmin(fabs(ctm.d) + 2.0, (double)surf->h) * 16.0;
        const bp_val *d = sm->u.stream.dict;
        mascara = (double)bp_val_int(bp_dict_get_resolved(doc, arena, d, "Width"), 0) *
                  (double)bp_val_int(bp_dict_get_resolved(doc, arena, d, "Height"), 0) *
                  (double)bp_val_int(bp_dict_get_resolved(doc, arena, d, "BitsPerComponent"), 1) / 8.0;
    } else if (info->is_jpx && !info->transformacion) {
        w = fmin(w, 2.0 / fabs(inv.a));
        h = fmin(h, 2.0 / fabs(inv.d));
    }
    /* con los planos de un JPEG basta: como poco un byte por muestra, y lo que miden lo dice su cabecera (bp_muestras_leer) */
    if (!(sm && (sm->type == BP_VAL_STREAM || sm->type == BP_VAL_ARRAY)) && bp_por_filas_vale(info, ctm, false)) return w * h;
    const int comps = info->is_dct && info->cs_type == BP_CS_GRAY && !info->transformacion ? 3 : info->comps; /* sale en RGB */
    return w * h * (double)comps * (double)info->bpc / 8.0 + mascara;
}

bp_imagen_plan *bp_imagen_diferir(bp_doc *doc, bp_arena *arena, const bp_val *img_stm, bp_mat ctm, float alpha, bp_blend_mode bm,
                                  bp_surface *surf, int num_threads, const float *fill_rgb, bp_mascara_imagen *mascara,
                                  const int *caja, size_t queda, bool leida, bool *cabe) {
    *cabe = false;
    *mascara = BP_IM_SIN_MASCARA;
    if (alpha <= 0.0f) { /* ni se lee */
        *cabe = true;
        return NULL;
    }
    bp_mat inv;
    bp_image_info info;
    /* lo que se sabe sin leerla: si no va a poder ser, no se lee dos veces. El diccionario, que puede llevar una paleta, una sola: se
     * cobra lo que da */
    if (!bp_mat_invert(ctm, &inv) || !bp_parse_image_info(doc, arena, img_stm, &info) ||
        bp_se_lee_a_trozos(&info, img_stm, false)) return NULL;
    const bool cuarto = inv.a == 0.0 && inv.d == 0.0;
    const double paso_x = hypot(inv.a, inv.c) * (double)info.img_w, paso_y = hypot(inv.b, inv.d) * (double)info.img_h;
    const bool reducida = bp_reducida(paso_x, paso_y);
    if (inv.b != 0.0 || inv.c != 0.0) {
        if (reducida ? !cuarto || !bp_cuarto_vale(doc, arena, img_stm, &info) : !bp_girada_vale(doc, arena, img_stm, &info, paso_x, paso_y)) return NULL;
    } else if (reducida ? !bp_caja_se_espera(doc, arena, img_stm, &info, ctm) && !bp_bits_se_espera(doc, arena, img_stm, &info) : !bp_ampliada_nitida(&info)) {
        const bp_val *clave = bp_dict_get_resolved(doc, arena, img_stm->u.stream.dict, "Mask");
        if (reducida || BP_SUMA4_ORDEN == 0 || (clave && clave->type == BP_VAL_ARRAY)) return NULL;
    }
    /* si no va a caber, tampoco: quien la pinte la leería otra vez. Con holgura para lo que se guarda además de las muestras */
    if (bp_imagen_plan_espera(doc, arena, img_stm, &info, ctm, inv, reducida && !leida, surf) * (65.0 / 64.0) + 65536.0 > (double)queda) return NULL;
    bp_imagen_captura c = {NULL, false, queda - queda / 64u - 65536u};
    bp_img_captura = &c;
    bp_imagen_leida(doc, arena, img_stm, info, ctm, alpha, bm, NULL, surf, num_threads, fill_rgb, mascara, caja, NULL);
    bp_img_captura = NULL;
    *cabe = !c.no;
    return c.plan;
}

size_t bp_imagen_plan_bytes(const bp_imagen_plan *p) { return p->bytes; }

/* ¿Guarda las muestras de una reducida, que bp_imagen_plan_sumar puede quitar? */
bool bp_imagen_plan_se_suma(const bp_imagen_plan *p) { return p->caja && !p->caja->t.celdas; }

size_t bp_imagen_plan_memoria(const bp_imagen_plan *p) { return p->por; }

void bp_imagen_plan_caja(const bp_imagen_plan *p, int caja[4]) {
    if (p->caja) {
        const bp_caja_tarea *t = &p->caja->t;
        memcpy(caja, (const int[4]){t->dx0, p->dy0, t->dx0 + t->dst_w, p->dy1}, 4u * sizeof(int));
        return;
    }
    caja[0] = p->t.w.dx0 + p->t.a;
    caja[1] = p->dy0;
    caja[2] = p->t.w.dx0 + p->t.b;
    caja[3] = p->dy1;
}

bool bp_imagen_plan_cortar(bp_imagen_plan *p, const int caja[4]) {
    const int x0 = p->t.w.dx0;
    if (p->t.a < caja[0] - x0) p->t.a = caja[0] - x0;
    if (p->t.b > caja[2] - x0) p->t.b = caja[2] - x0;
    if (p->dy0 < caja[1]) p->dy0 = caja[1];
    if (p->dy1 > caja[3]) p->dy1 = caja[3];
    if (p->caja) return p->dy0 < p->dy1 && bp_caja_plan_cortar(p->caja, caja[0], caja[2]);
    return p->t.a < p->t.b && p->dy0 < p->dy1;
}

void bp_imagen_plan_filas(const bp_imagen_plan *p, bp_surface *surf, float *mem, int y0, int y1) {
    bp_filas_tarea t = p->t;
    t.w.surf = surf;
    t.w.y_start = y0 > p->dy0 ? y0 : p->dy0;
    t.w.y_end = y1 < p->dy1 ? y1 : p->dy1;
    if (t.w.y_start >= t.w.y_end) return;
    for (int y = t.w.y_start; p->px && y < t.w.y_end; y++) {
        const float *f = p->px + (size_t)(y - p->px_y) * (size_t)p->px_w * 4u;
        for (int x = t.w.dx0 + t.a; x < t.w.dx0 + t.b; x++) {
            const float *c = f + (size_t)(x - p->px_x) * 4u;
            if (c[3] > 0.0f) bp_composite_pixel(surf, y * surf->w + x, c[0], c[1], c[2], c[3], t.w.bm);
        }
    }
    if (p->px) return;
    if (p->cuarto) {
        bp_norm_worker_args n = {.raw = t.w.raw, .raw_len = t.w.raw_len, .row_bytes = t.w.row_bytes, .info = t.w.info, .inv_ctm = t.w.inv_ctm,
                                 .alpha = t.w.alpha, .bm = t.w.bm, .surf = surf, .dx0 = t.w.dx0 + t.a, .dx1 = t.w.dx0 + t.b,
                                 .y_start = t.w.y_start, .y_end = t.w.y_end, .step_x = t.w.step_x, .step_y = t.w.step_y};
        bp_render_normal_worker(&n);
        return;
    }
    if (p->girada) {
        bp_girada_tarea g = {.w = t.w, .cerca = t.cerca, .bucle = t.bucle, .tabla = mem, .mem = mem + (p->por - (size_t)BP_GIRADA_LADO * 4u)};
        g.w.dx0 = t.w.dx0 + t.a;
        g.w.dx1 = t.w.dx0 + t.b;
        bp_girada_obrero(&g);
        return;
    }
    if (p->bits) {
        bp_bits_plan_filas(p->bits, &t.w, t.a, t.b, mem, t.w.y_start, t.w.y_end);
        return;
    }
    if (p->caja) {
        bp_caja_plan_filas(p->caja, surf, mem, t.w.y_start, t.w.y_end);
        return;
    }
    t.mem = mem; /* solo aquí: las demás no lo piden, y puede ser NULL */
    t.fina = bp_fina_del_hilo(&p->fina, mem ? mem + (p->por - bp_fina_por(&p->fina)) : NULL);
    (t.pesos ? bp_area_obrero : bp_filas_obrero)(&t);
}

size_t bp_imagen_plan_sumar(bp_imagen_plan *p, double tope, int num_threads) {
    struct bp_caja_plan *c = p->caja;
    if (!c || c->t.celdas) return 0;
    /* una guardada (de) es de más dibujos y sigue entera; si para guardar otras ya se quitó, solo la sujeta este */
    if (p->pixeles.de && __atomic_load_n(&p->pixeles.de->usan, __ATOMIC_ACQUIRE) > 1) return 0;
    const size_t celdas = bp_celdas_bytes(bp_caja_canales(p->info), c->t.dst_w, p->dy1 - p->dy0), h = (size_t)p->info->img_h;
    const size_t muestras = p->info->jpeg ? stbi_kripta_ocupa((const stbi_kripta_planos *)p->info->jpeg) : p->pixeles.n;
    if ((double)celdas > tope || celdas >= muestras || p->bytes < muestras) return 0;
    if (!bp_caja_plan_sumar(c, p->dy0, p->dy1, p->por * sizeof(float), num_threads)) return 0;
    bp_muestras_soltar(&p->pixeles);
    p->info->jpeg = NULL;
    p->por = ((size_t)c->t.dst_w * 4u * sizeof(uint64_t) + 15u) / sizeof(float) + 1u;
    const size_t menos = muestras + h * 20u - celdas; /* lo de bp_caja_guardar y bp_imagen_apartar */
    p->bytes -= menos;
    return menos;
}

bool bp_imagen_plan_directa(const bp_imagen_plan *p, uint8_t *bytes, int ancho, int y0, int y1, const uint8_t *fondo, float *mem, float *aparte,
                            void (*convertir)(const float *rgba, uint8_t *bytes, size_t npx), int dx, int dy, const bp_recorte *rec) {
    return bp_imagen_directa(p, bytes, ancho, y0, y1, fondo, mem, aparte, convertir, BP_DIRECTA_UMBRAL, BP_DIRECTA_VECTOR, dx, dy, rec);
}

void bp_imagen_plan_liberar(bp_imagen_plan *p) {
    if (!p) return;
    bp_free_image_mask(p->mascara);
    if (p->info) bp_func_free(p->info->tinta);
    bp_muestras_soltar(&p->pixeles);
    bp_caja_plan_liberar(p->caja);
    bp_bits_plan_liberar(p->bits);
    free(p->px);
    free(p->cal);
    free(p->cols);
    free(p->fina.cols);
    free(p);
}

#include "flujos/kripta_ventana_releido.inc"
