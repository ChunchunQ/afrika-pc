/*
 * ps3recomp - cellHttpUtil HLE implementation
 *
 * URL parsing, percent-encoding, and Base64 codec. Pure C, no
 * external dependencies.
 */

#include "cellHttpUtil.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "../../runtime/ppu/ppu_memory.h"   /* vm_write*: guest EA -> host, byte-swapped */
#include <stddef.h>   /* offsetof */

/* ---------------------------------------------------------------------------
 * Internal helpers
 * -----------------------------------------------------------------------*/

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static const char s_hex[] = "0123456789ABCDEF";

/* Is a character "unreserved" per RFC 3986? */
static int is_unreserved(u8 c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
        return 1;
    return (c == '-' || c == '_' || c == '.' || c == '~');
}

/* ---------------------------------------------------------------------------
 * URL parsing
 * -----------------------------------------------------------------------*/

/* [NOBK] As the SDK has it: CellHttpUri is five string pointers and the port, the strings lie in the caller's pool, and a first call without uri or
 * pool asks only how large that must be. (What stood here wrote a structure of its own, 1 KB of arrays, over the title's 28 bytes.) */
s32 cellHttpUtilParseUri(CellHttpUtilUri* uri, const char* url,
                          void* pool, u32 poolSize, u32* required)
{
    if (!url || ((!uri || !pool) && !required)) return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;
    const char* p = GUEST_PTR(url, const char*);
    const char* end = p + strlen(p);
    const char* colon = strstr(p, "://");
    if (!colon || colon == p) return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;
    const char* from[5]; u32 len[5];   /* scheme, hostname, username, password, path (with the query) */
    from[0] = p; len[0] = (u32)(colon - p);
    p = colon + 3;
    const char* host_end = p;
    while (host_end < end && *host_end != '/' && *host_end != '?' && *host_end != '#') host_end++;
    from[2] = from[3] = end; len[2] = len[3] = 0;
    for (const char* at = p; at < host_end; at++) if (*at == '@') {
        const char* sep = memchr(p, ':', (size_t)(at - p));
        from[2] = p; len[2] = (u32)((sep ? sep : at) - p);
        if (sep) { from[3] = sep + 1; len[3] = (u32)(at - sep - 1); }
        p = at + 1;
        break;
    }
    u32 port = len[0] == 5 && !strncmp(from[0], "https", 5) ? 443u : 80u;
    const char* sep = memchr(p, ':', (size_t)(host_end - p));
    from[1] = p; len[1] = (u32)((sep ? sep : host_end) - p);
    if (sep) port = (u32)atoi(sep + 1);
    const char* path_end = memchr(host_end, '#', (size_t)(end - host_end));
    from[4] = host_end; len[4] = (u32)((path_end ? path_end : end) - host_end);
    if (!len[4]) { from[4] = "/"; len[4] = 1; }

    u32 need = 0;
    for (int i = 0; i < 5; i++) need += len[i] + 1u;
    if (required) vm_write32((u32)(uintptr_t)required, need);
    if (!uri || !pool) return CELL_OK;
    if (poolSize < need) return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;
    const u32 ea = (u32)(uintptr_t)uri;
    u32 at = (u32)(uintptr_t)pool;
    for (u32 i = 0; i < 5; i++) {
        memcpy(vm_base + at, from[i], len[i]); vm_base[at + len[i]] = 0;
        vm_write32(ea + i * 4u, at);
        at += len[i] + 1u;
    }
    vm_write32(ea + 20, port);
    vm_write32(ea + 24, 0);
    return CELL_OK;
}

s32 cellHttpUtilBuildUri(char* urlBuf, u32 urlBufSize,
                          const CellHttpUtilUri* uri, u32* written)
{
    if (!urlBuf || !uri)
        return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;

    u32 port = vm_read32((u32)(uintptr_t)uri + (u32)offsetof(CellHttpUtilUri, port));
    urlBuf = GUEST_PTR(urlBuf, char*);
    uri    = GUEST_PTR(uri, const CellHttpUtilUri*);

    int n = snprintf(urlBuf, urlBufSize, "%s://%s",
                     uri->scheme[0] ? uri->scheme : "http",
                     uri->hostname);
    if (n < 0) return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;

    /* Append port if non-default */
    int default_port = (strcmp(uri->scheme, "https") == 0) ? 443 : 80;
    if (port && port != (u32)default_port) {
        n += snprintf(urlBuf + n, urlBufSize - n, ":%u", port);
    }

    /* Path */
    n += snprintf(urlBuf + n, urlBufSize - n, "%s",
                  uri->path[0] ? uri->path : "/");

    /* Query */
    if (uri->query[0])
        n += snprintf(urlBuf + n, urlBufSize - n, "?%s", uri->query);

    /* Fragment */
    if (uri->fragment[0])
        n += snprintf(urlBuf + n, urlBufSize - n, "#%s", uri->fragment);

    if (written)
        vm_write32((u32)(uintptr_t)written, (u32)n);

    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * URL encoding / decoding
 * -----------------------------------------------------------------------*/

/* Host-pointer core, shared by the guest entry point and by
 * cellHttpUtilFormUrlEncode.
 *
 * FormUrlEncode used to call cellHttpUtilEscapeUri directly, which is an HLE
 * ENTRY POINT: it translates its arguments as guest EAs. Two of the three
 * pointers it was handed were already host pointers (out, and the address of a
 * local u32 for `written`), so translating them a second time sent the escaped
 * output and its length somewhere else entirely. An entry point cannot be
 * called from inside the library it lives in. */
static s32 http_escape_uri_host(char* out, u32 outSize,
                                const u8* src, u32 srcSize, u32* written)
{
    if (!out || !src)
        return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;

    u32 pos = 0;
    for (u32 i = 0; i < srcSize; i++) {
        if (is_unreserved(src[i])) {
            if (pos >= outSize)
                return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;
            out[pos++] = (char)src[i];
        } else {
            if (pos + 3 > outSize)
                return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;
            out[pos++] = '%';
            out[pos++] = s_hex[(src[i] >> 4) & 0xF];
            out[pos++] = s_hex[src[i] & 0xF];
        }
    }

    if (pos < outSize)
        out[pos] = '\0';

    if (written)
        *written = pos;

    return CELL_OK;
}

s32 cellHttpUtilEscapeUri(char* out, u32 outSize,
                           const u8* src, u32 srcSize, u32* written)
{
    u32 n = 0;
    s32 rc = http_escape_uri_host(GUEST_PTR(out, char*), outSize,
                                  GUEST_PTR(src, const u8*), srcSize, &n);
    if (rc == CELL_OK && written)
        vm_write32((u32)(uintptr_t)written, n);
    return rc;
}

s32 cellHttpUtilUnescapeUri(u8* out, u32 outSize,
                             const char* src, u32* required)
{
    src = GUEST_PTR(src, const char*);
    out = GUEST_PTR(out, u8*);
    if (!src)
        return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;
    if (!out && !required)
        return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;

    u32 srcSize = (u32)strlen(src);
    u32 pos = 0;
    for (u32 i = 0; i < srcSize; i++) {
        if (out && pos >= outSize)
            return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;

        u8 decoded;
        if (src[i] == '%' && i + 2 < srcSize) {
            int hi = hex_digit(src[i + 1]);
            int lo = hex_digit(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded = (u8)((hi << 4) | lo);
                i += 2;
            } else {
                decoded = (u8)src[i];
            }
        } else {
            decoded = (u8)src[i];
        }

        if (out)
            out[pos] = decoded;
        pos++;
    }

    if (required)
        vm_write32((u32)(uintptr_t)required, (u32)pos);

    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Form URL encoding
 * -----------------------------------------------------------------------*/

/* [NOBK] (out, outSize, in, inSize, required), as the SDK has it: one value of a form, '+' for a space. It had been (out, size, key, value). */
s32 cellHttpUtilFormUrlEncode(char* out, u32 outSize,
                               const char* in, u32 inSize, u32* required)
{
    if (!in || (!out && !required)) return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;
    const u8* src = GUEST_PTR(in, const u8*);
    char* dst = out ? GUEST_PTR(out, char*) : NULL;
    u32 need = 1;
    for (u32 i = 0; i < inSize; i++) need += is_unreserved(src[i]) || src[i] == ' ' ? 1u : 3u;
    if (required) vm_write32((u32)(uintptr_t)required, need);
    if (!dst) return CELL_OK;
    if (outSize < need) return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;
    for (u32 i = 0; i < inSize; i++) {
        if (is_unreserved(src[i])) *dst++ = (char)src[i];
        else if (src[i] == ' ') *dst++ = '+';
        else { *dst++ = '%'; *dst++ = s_hex[src[i] >> 4]; *dst++ = s_hex[src[i] & 0xF]; }
    }
    *dst = 0;
    return CELL_OK;
}

/* ---------------------------------------------------------------------------
 * Base64
 * -----------------------------------------------------------------------*/

static const char s_b64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

s32 cellHttpUtilBase64Encode(char* out, u32 outSize,
                              const u8* data, u32 dataSize, u32* written)
{
    if (!out || !data)
        return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;

    u32 needed = ((dataSize + 2) / 3) * 4;
    if (needed >= outSize)
        return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;

    u32 pos = 0;
    for (u32 i = 0; i < dataSize; i += 3) {
        u32 n = ((u32)data[i]) << 16;
        if (i + 1 < dataSize) n |= ((u32)data[i + 1]) << 8;
        if (i + 2 < dataSize) n |= data[i + 2];

        out[pos++] = s_b64_table[(n >> 18) & 0x3F];
        out[pos++] = s_b64_table[(n >> 12) & 0x3F];
        out[pos++] = (i + 1 < dataSize) ? s_b64_table[(n >> 6) & 0x3F] : '=';
        out[pos++] = (i + 2 < dataSize) ? s_b64_table[n & 0x3F] : '=';
    }

    out[pos] = '\0';
    if (written)
        vm_write32((u32)(uintptr_t)written, (u32)pos);

    return CELL_OK;
}

static int b64_decode_char(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

s32 cellHttpUtilBase64Decode(u8* out, u32 outSize,
                              const char* encoded, u32 encodedLen, u32* written)
{
    if (!out || !encoded)
        return (s32)CELL_HTTP_UTIL_ERROR_INVALID_PARAM;

    u32 pos = 0;
    for (u32 i = 0; i < encodedLen; i += 4) {
        int a = (i < encodedLen) ? b64_decode_char(encoded[i]) : 0;
        int b = (i + 1 < encodedLen) ? b64_decode_char(encoded[i + 1]) : 0;
        int c = (i + 2 < encodedLen) ? b64_decode_char(encoded[i + 2]) : -1;
        int d = (i + 3 < encodedLen) ? b64_decode_char(encoded[i + 3]) : -1;

        if (a < 0 || b < 0)
            return (s32)CELL_HTTP_UTIL_ERROR_PARSE_FAILED;

        u32 triple = ((u32)a << 18) | ((u32)b << 12);
        if (c >= 0) triple |= ((u32)c << 6);
        if (d >= 0) triple |= (u32)d;

        if (pos >= outSize) return (s32)CELL_HTTP_UTIL_ERROR_NO_BUFFER;
        out[pos++] = (u8)((triple >> 16) & 0xFF);

        if (c >= 0 && pos < outSize)
            out[pos++] = (u8)((triple >> 8) & 0xFF);

        if (d >= 0 && pos < outSize)
            out[pos++] = (u8)(triple & 0xFF);
    }

    if (written)
        vm_write32((u32)(uintptr_t)written, (u32)pos);

    return CELL_OK;
}

s32 cellHttpUtilBase64Decoder(char* output, const void* input, u32 len)
{
    if (!input || !output || (len & 3u)) return CELL_HTTP_UTIL_ERROR_INVALID_PARAM;
    const char* in = GUEST_PTR(input, const char*);
    char* out = GUEST_PTR(output, char*);
    u32 bits = 0, have = 0, n = 0;
    for (u32 i = 0; i < len; i++) {
        const char c = in[i];
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) break;
        bits = bits << 6 | (u32)v; have += 6;
        if (have >= 8) { have -= 8; out[n++] = (char)(bits >> have); }
    }
    return (s32)n;
}
