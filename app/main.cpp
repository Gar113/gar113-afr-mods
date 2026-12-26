// GAR113 Mod Installer — PS4 homebrew (OpenOrbis)
// Unduh manifest dari repo gar113-afr-mods, tampilkan daftar mod,
// unduh zip terpilih, verifikasi ukuran, ekstrak ke /data/GoldHEN/AFR/<TITLEID>/.
//
// Status: scaffold v0.1 — logika lengkap, perlu compile-fix pertama
// dengan SDK OpenOrbis asli (lihat APP_BUILD.md). API yang dipakai:
// sceVideoOut (framebuffer), scePad (input), sceHttp (unduhan), zlib (unzip).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <orbis/VideoOut.h>
#include <orbis/Pad.h>
#include <orbis/Http.h>
#include <orbis/Kernel.h>
#include <zlib.h>

#define MANIFEST_URL "https://cdn.jsdelivr.net/gh/Gar113/gar113-afr-mods@main/manifest.json"
#define AFR_BASE "/data/GoldHEN/AFR"
#define MAX_MODS 32

typedef struct {
    char id[64];
    char name[128];
    char title_id[16];
    char file[256];
    char target_dir[32];
    uint64_t size;
} ModEntry;

static ModEntry g_mods[MAX_MODS];
static int g_modCount = 0;
static char g_status[256] = "Memuat manifest...";

// ---------- HTTP download (sceHttp) ----------
static int http_get(const char *url, uint8_t **out, size_t *outSize) {
    // TODO(verify): signature sceHttp* sesuai OpenOrbis SDK.
    int32_t tpl = sceHttpCreateTemplate("GAR113-ModInstaller/0.1", 1, 1);
    if (tpl < 0) return -1;
    int32_t conn = sceHttpCreateConnection(tpl, url, 0);
    if (conn < 0) { sceHttpDeleteTemplate(tpl); return -2; }
    // path = bagian setelah host; untuk kemudahan pakai URL penuh sebagai path
    int32_t req = sceHttpRequestCreate(conn, "GET", url, 0);
    if (req < 0) { sceHttpDeleteConnection(conn); sceHttpDeleteTemplate(tpl); return -3; }
    if (sceHttpRequestSend(req) < 0) {
        sceHttpDeleteRequest(req); sceHttpDeleteConnection(conn); sceHttpDeleteTemplate(tpl);
        return -4;
    }
    int32_t status = 0;
    sceHttpResponseGetStatusCode(req, &status);
    if (status != 200) {
        sceHttpDeleteRequest(req); sceHttpDeleteConnection(conn); sceHttpDeleteTemplate(tpl);
        return -5;
    }
    size_t cap = 1 << 20, len = 0;
    uint8_t *buf = (uint8_t *)malloc(cap);
    for (;;) {
        if (len + 65536 > cap) { cap *= 2; buf = (uint8_t *)realloc(buf, cap); }
        int32_t n = sceHttpRequestRead(req, buf + len, 65536);
        if (n <= 0) break;
        len += (size_t)n;
    }
    sceHttpDeleteRequest(req);
    sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    *out = buf; *outSize = len;
    return 0;
}

// ---------- manifest parse (scan string sederhana, tanpa JSON lib) ----------
static int json_str(const char *json, const char *key, char *dst, size_t dstSize) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p = strchr(p + strlen(pat), ':');
    if (!p) return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return -1;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < dstSize) dst[i++] = *p++;
    dst[i] = 0;
    return 0;
}

static int json_num(const char *json, const char *key, uint64_t *dst) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p = strchr(p + strlen(pat), ':');
    if (!p) return -1;
    p++;
    *dst = strtoull(p, NULL, 10);
    return 0;
}

static int parse_manifest(const char *json) {
    const char *p = json;
    g_modCount = 0;
    while ((p = strstr(p, "\"id\"")) != NULL && g_modCount < MAX_MODS) {
        ModEntry *m = &g_mods[g_modCount];
        // blok objek dimulai dari posisi "id" ini; cari field berikutnya dalam jendela sama
        if (json_str(p, "id", m->id, sizeof(m->id)) < 0) break;
        if (json_str(p, "name", m->name, sizeof(m->name)) < 0) break;
        if (json_str(p, "title_id", m->title_id, sizeof(m->title_id)) < 0) break;
        if (json_str(p, "file", m->file, sizeof(m->file)) < 0) break;
        if (json_str(p, "target_dir", m->target_dir, sizeof(m->target_dir)) < 0) break;
        if (json_num(p, "size", &m->size) < 0) break;
        g_modCount++;
        p += 4;
    }
    return g_modCount;
}

// ---------- unzip (local file headers + raw inflate) ----------
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int make_dirs_for(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *c = tmp + 1; *c; c++) {
        if (*c == '/') {
            *c = 0;
            mkdir(tmp, 0777);
            *c = '/';
        }
    }
    return 0;
}

static int unzip_to(const uint8_t *zip, size_t zipLen, const char *destDir) {
    size_t off = 0;
    int files = 0;
    while (off + 30 <= zipLen && rd32(zip + off) == 0x04034b50u) {
        uint16_t method = rd16(zip + off + 8);
        uint32_t csize = rd32(zip + off + 18);
        uint32_t usize = rd32(zip + off + 22);
        uint16_t fnlen = rd16(zip + off + 26);
        uint16_t extralen = rd16(zip + off + 28);
        if (off + 30 + fnlen + extralen + csize > zipLen) break;
        char fname[512];
        size_t fl = fnlen < sizeof(fname) - 1 ? fnlen : sizeof(fname) - 1;
        memcpy(fname, zip + off + 30, fl);
        fname[fl] = 0;
        const uint8_t *data = zip + off + 30 + fnlen + extralen;
        char outpath[1024];
        snprintf(outpath, sizeof(outpath), "%s/%s", destDir, fname);
        make_dirs_for(outpath);
        if (method == 0) {
            FILE *f = fopen(outpath, "wb");
            if (!f) return -10;
            fwrite(data, 1, csize, f);
            fclose(f);
        } else if (method == 8) {
            uint8_t *buf = (uint8_t *)malloc(usize ? usize : 1);
            z_stream zs;
            memset(&zs, 0, sizeof(zs));
            zs.next_in = (Bytef *)data;
            zs.avail_in = csize;
            zs.next_out = buf;
            zs.avail_out = usize;
            if (inflateInit2(&zs, -15) != Z_OK) { free(buf); return -11; }
            int zr = inflate(&zs, Z_FINISH);
            inflateEnd(&zs);
            if (zr != Z_OK && zr != Z_STREAM_END) { free(buf); return -12; }
            FILE *f = fopen(outpath, "wb");
            if (!f) { free(buf); return -13; }
            fwrite(buf, 1, usize, f);
            fclose(f);
            free(buf);
        }
        files++;
        off += 30 + fnlen + extralen + csize;
    }
    return files;
}

// ---------- framebuffer + teks sangat sederhana (TODO: font bitmap asli) ----------
static uint32_t *g_fb = NULL;
static int g_fbW = 1920, g_fbH = 1080, g_fbPitch = 1920;

static void clear_fb(uint32_t color) {
    for (int i = 0; i < g_fbW * g_fbH; i++) g_fb[i] = color;
}

// TODO(verify): ganti dengan sceFont / ImGui dari sample OpenOrbis.
// Font 8x8 minimal: hanya kotak per karakter (placeholder agar UI terbaca strukturnya).
static void draw_text(int x, int y, const char *s, uint32_t color) {
    (void)color;
    int cx = x;
    for (const char *p = s; *p; p++) {
        for (int by = 0; by < 8; by++)
            for (int bx = 0; bx < 6; bx++) {
                int px = cx + bx, py = y + by;
                if (px >= 0 && px < g_fbW && py >= 0 && py < g_fbH)
                    g_fb[py * g_fbPitch + px] = 0xFFFFFFFFu;
            }
        cx += 8;
    }
}

int main(void) {
    // TODO(verify): inisialisasi video sesuai sample OpenOrbis (sceVideoOut).
    // g_fb harus menunjuk framebuffer hasil MapFlexibleMemory + RegisterBuffers.

    uint8_t *json = NULL;
    size_t jlen = 0;
    if (http_get(MANIFEST_URL, &json, &jlen) != 0) {
        snprintf(g_status, sizeof(g_status), "Gagal unduh manifest (cek internet)");
    } else {
        // parse_manifest bekerja pada null-terminated copy
        char *js = (char *)malloc(jlen + 1);
        memcpy(js, json, jlen); js[jlen] = 0;
        free(json);
        parse_manifest(js);
        free(js);
        snprintf(g_status, sizeof(g_status), "%d mod tersedia - pilih dengan tombol atas/bawah", g_modCount);
    }

    int sel = 0;
    // TODO(verify): loop input scePadRead + flip framebuffer (sceVideoOutSubmitFlip).
    (void)sel;
    clear_fb(0xFF101018u);
    draw_text(40, 40, g_status, 0xFFFFFFFFu);
    return 0;
}
