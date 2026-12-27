// PatchKu (GAR113) — PS4 homebrew (OpenOrbis)
// UI remake dari contoh PatchKu: sidebar menu, hero gradasi, grid kartu,
// pencarian, jam, footer. Data asli dari manifest server repo gar113-afr-mods:
// unduh zip mod, verifikasi SHA-256, ekstrak ke /data/GoldHEN/AFR/<TITLEID>/.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <sys/stat.h>

#include <orbis/Http.h>
#include <orbis/Ssl.h>
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>

#include "graphics.h"
#include "log.h"
#include "inflate.h"
#include "sha256.h"
#include <sstream>
std::stringstream debugLogStream;

#define MANIFEST_URL "https://cdn.jsdelivr.net/gh/Gar113/gar113-afr-mods@main/manifest.json"
#define ZIP_BASE_URL "https://cdn.jsdelivr.net/gh/Gar113/gar113-afr-mods@main/"
#define AFR_BASE "/data/GoldHEN/AFR"
#define TMP_DIR "/data/GAR113"
#define MAX_MODS 32

#define HTTP_USER_AGENT "Mozilla/5.0 (PLAYSTATION 4; 1.00)"
#define NET_POOLSIZE (4 * 1024)

// ---------- logging ----------
static void flog(const char *fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    FILE *f = fopen("/data/GAR113/log.txt", "a");
    if (f) { fprintf(f, "%s\n", buf); fclose(f); }
    printf("%s\n", buf);
}

// ---------- data ----------
enum ModStatus { ST_NOTINSTALLED = 0, ST_DOWNLOADING = 1, ST_INSTALLED = 2, ST_UPDATE = 3 };

typedef struct {
    char id[64];
    char name[160];
    char title_id[16];
    char game[64];
    char version[32];
    char file[256];
    char sha[65];
    char target_dir[32];
    char desc[512];
    uint64_t size;
    int status;
} ModEntry;

static ModEntry g_mods[MAX_MODS];
static int g_modCount = 0;
static char g_status[256] = "Memuat...";

enum Page { PAGE_BERANDA = 0, PAGE_PUSTAKA = 1, PAGE_UNDUHAN = 2, PAGE_PEMBARUAN = 3, PAGE_PENGATURAN = 4 };
static const char *PAGE_NAMES[5] = {"Beranda", "Pustaka", "Unduhan", "Pembaruan", "Pengaturan"};

static Scene2D *g_scene = NULL;
static FT_Face g_fontBig = NULL, g_fontSmall = NULL, g_fontTiny = NULL;
static int g_frameId = 0;
static int g_pad = -1;
static int g_page = PAGE_BERANDA;
static int g_selMod = -1;
static char g_query[64] = "";
static int g_searchEdit = 0;
static int g_searchCursor = 0;
static int g_themeIdx = 0;
static int g_autoUpdate = 0;
static int g_installingMod = -1;
static int g_installPct = 0;
static int g_cancel = 0;
static int g_infoOpen = 0;
static int g_confirmDelete = 0;
static int g_focusReset = 1;
static int g_hideSplashDone = 0;

static const Color THEMES[3] = {{47,107,255}, {112,72,232}, {9,146,104}};
static const Color PALETTE[8][2] = {
    {{59,91,219},{112,72,232}}, {{194,37,92},{232,89,12}}, {{8,127,91},{16,152,173}},
    {{95,61,196},{194,37,92}}, {{24,100,171},{12,166,120}}, {{166,30,77},{95,61,196}},
    {{217,72,15},{134,46,156}}, {{11,114,133},{54,79,199}}
};
static Color accentColor(void) { return THEMES[g_themeIdx]; }

// ---------- fokus navigasi (model geser HTML PatchKu) ----------
enum FocusAction { ACT_MENU, ACT_SEARCH, ACT_PRIMARY, ACT_INFO, ACT_CARD, ACT_THEME, ACT_AUTO, ACT_RESET };
typedef struct { int x, y, w, h; int action; int idx; } FocusItem;
static FocusItem g_focus[96];
static int g_focusCount = 0;
static int g_focusIdx = 0;
static void addFocus(int x, int y, int w, int h, int action, int idx) {
    if (g_focusCount >= 96) return;
    g_focus[g_focusCount] = {x, y, w, h, action, idx};
    g_focusCount++;
}

// ---------- maju deklarasi ----------
static void draw_ui(void);
static void flip_once(void);
static void refresh_statuses(void);

// ---------- HTTP (pola sample net_http SDK) ----------
static int libnetMemId = 0, libhttpCtxId = 0, libsslCtxId = 0;

static int skipSslCallback(int libsslId, unsigned int verifyErr, void *const sslCert[], int certNum, void *userArg) {
    (void)libsslId; (void)verifyErr; (void)sslCert; (void)certNum; (void)userArg;
    return 1;
}

static int http_init(void) {
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET) < 0) return 0;
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP) < 0) return 0;
    if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL) < 0) return 0;
    if (libnetMemId == 0 || libhttpCtxId == 0) {
        int ret = sceNetInit();
        (void)ret;
        ret = sceNetPoolCreate("netPool", NET_POOLSIZE, 0);
        if (ret < 0) return 0;
        libnetMemId = ret;
        ret = sceSslInit(SSL_POOLSIZE);
        if (ret < 0) return 0;
        libsslCtxId = ret;
        ret = sceHttpInit(libnetMemId, libsslCtxId, LIBHTTP_POOLSIZE);
        if (ret < 0) return 0;
        libhttpCtxId = ret;
    }
    return 1;
}

// Gambar UI + flip untuk progress instalasi; cek tombol O untuk batal.
static void install_progress_draw(int pct) {
    g_installPct = pct;
    if (g_pad >= 0) {
        OrbisPadData pd;
        memset(&pd, 0, sizeof(pd));
        if (scePadReadState(g_pad, &pd) == 0 && (pd.buttons & ORBIS_PAD_BUTTON_CIRCLE)) g_cancel = 1;
    }
    draw_ui();
    flip_once();
}

// Unduh URL ke memori dengan progress (expectedSize boleh 0).
static int http_get_mem(const char *url, uint8_t **out, size_t *outLen, uint64_t expectedSize) {
    int tpl = sceHttpCreateTemplate(libhttpCtxId, HTTP_USER_AGENT, ORBIS_HTTP_VERSION_1_1, 1);
    if (tpl < 0) return -1;
    sceHttpsSetSslCallback(tpl, skipSslCallback, NULL);
    int conn = sceHttpCreateConnectionWithURL(tpl, url, 1);
    if (conn < 0) { sceHttpDeleteTemplate(tpl); return -2; }
    int req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, url, 0);
    if (req < 0) { sceHttpDeleteConnection(conn); sceHttpDeleteTemplate(tpl); return -3; }
    int rc = -4;
    uint8_t *buf = NULL;
    if (sceHttpSendRequest(req, NULL, 0) < 0) goto done;
    {
        int32_t status = 0;
        if (sceHttpGetStatusCode(req, &status) < 0 || status != 200) goto done;
    }
    {
        size_t cap = 1 << 20, len = 0, lastDraw = 0;
        buf = (uint8_t *)malloc(cap);
        uint8_t chunk[64 * 1024];
        for (;;) {
            int32_t n = sceHttpReadData(req, chunk, sizeof(chunk));
            if (n < 0) { rc = -5; break; }
            if (n == 0) { rc = 0; break; }
            if (len + (size_t)n > cap) {
                while (len + (size_t)n > cap) cap *= 2;
                buf = (uint8_t *)realloc(buf, cap);
            }
            memcpy(buf + len, chunk, (size_t)n);
            len += (size_t)n;
            if (g_installingMod >= 0) {
                int pct = expectedSize ? (int)((len * 100) / expectedSize) : 0;
                if (pct > 100) pct = 100;
                if (len - lastDraw >= 256 * 1024 || (expectedSize && len >= expectedSize)) {
                    lastDraw = len;
                    install_progress_draw(pct);
                    if (g_cancel) { rc = -99; break; }
                }
            }
        }
        if (rc == 0) { *out = buf; *outLen = len; buf = NULL; }
    }
done:
    if (buf) free(buf);
    sceHttpDeleteRequest(req);
    sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    return rc;
}

// ---------- parse manifest (format lama tetap didukung) ----------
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
    while (*p && *p != '"' && *p != '\\' && i + 1 < dstSize) dst[i++] = *p++;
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
    while (*p == ' ' || *p == '\t') p++;
    *dst = strtoull(p, NULL, 10);
    return 0;
}

static void parse_manifest(const char *json) {
    const char *p = json;
    g_modCount = 0;
    while ((p = strstr(p, "\"id\"")) != NULL && g_modCount < MAX_MODS) {
        ModEntry *m = &g_mods[g_modCount];
        memset(m, 0, sizeof(*m));
        m->status = ST_NOTINSTALLED;
        if (json_str(p, "id", m->id, sizeof(m->id)) < 0) break;
        if (json_str(p, "name", m->name, sizeof(m->name)) < 0) break;
        if (json_str(p, "title_id", m->title_id, sizeof(m->title_id)) < 0) break;
        if (json_str(p, "file", m->file, sizeof(m->file)) < 0) break;
        uint64_t sz = 0;
        if (json_num(p, "size", &sz) < 0) break;
        m->size = sz;
        if (json_str(p, "target_dir", m->target_dir, sizeof(m->target_dir)) < 0) break;
        // Field opsional (tidak menggagalkan mod bila tidak ada)
        json_str(p, "game", m->game, sizeof(m->game));
        json_str(p, "version", m->version, sizeof(m->version));
        json_str(p, "sha256", m->sha, sizeof(m->sha));
        json_str(p, "description", m->desc, sizeof(m->desc));
        if (!m->version[0]) snprintf(m->version, sizeof(m->version), "1.00");
        g_modCount++;
        p += 4;
    }
}

// ---------- file marker status terpasang ----------
static void marker_path(const char *id, char *out, size_t outSize) {
    snprintf(out, outSize, "/data/GAR113/installed/%s.state", id);
}
static int read_marker(ModEntry *m, uint64_t *markerSize) {
    char path[512];
    marker_path(m->id, path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    unsigned long long sz = 0;
    char ver[32] = "";
    int ok = fscanf(f, "%llu %31s", &sz, ver) == 2 ? 0 : -1;
    fclose(f);
    if (ok == 0 && markerSize) *markerSize = (uint64_t)sz;
    return ok;
}
static void refresh_statuses(void) {
    for (int i = 0; i < g_modCount; i++) {
        if (g_installingMod == i) { g_mods[i].status = ST_DOWNLOADING; continue; }
        uint64_t msz = 0;
        if (read_marker(&g_mods[i], &msz) == 0)
            g_mods[i].status = (msz == g_mods[i].size) ? ST_INSTALLED : ST_UPDATE;
        else
            g_mods[i].status = ST_NOTINSTALLED;
    }
}
static const char *status_text(int st) {
    switch (st) {
        case ST_INSTALLED: return "Terpasang";
        case ST_DOWNLOADING: return "Mengunduh";
        case ST_UPDATE: return "Perlu update";
        default: return "Belum dipasang";
    }
}

// ---------- settings ----------
static void load_settings(void) {
    FILE *f = fopen("/data/GAR113/settings.txt", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf(line, "theme=%d", &v) == 1 && v >= 0 && v < 3) g_themeIdx = v;
        if (sscanf(line, "auto=%d", &v) == 1) g_autoUpdate = v ? 1 : 0;
    }
    fclose(f);
}
static void save_settings(void) {
    FILE *f = fopen("/data/GAR113/settings.txt", "w");
    if (!f) return;
    fprintf(f, "theme=%d\nauto=%d\n", g_themeIdx, g_autoUpdate);
    fclose(f);
}

// ---------- unzip (inflate software sendiri) ----------
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void make_dirs_for(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *c = tmp + 1; *c; c++) {
        if (*c == '/') {
            *c = 0;
            mkdir(tmp, 0777);
            *c = '/';
        }
    }
}

static int unzip_to(const uint8_t *zip, size_t zipLen, const char *destDir, FILE *markerList) {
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
        if (g_installingMod >= 0) {
            install_progress_draw((int)((off * 100) / (zipLen ? zipLen : 1)));
            if (g_cancel) return -99;
        }
        flog("unzip %s method=%d csize=%u usize=%u", fname, (int)method, csize, usize);
        char outpath[1024];
        snprintf(outpath, sizeof(outpath), "%s/%s", destDir, fname);
        make_dirs_for(outpath);
        FILE *f = fopen(outpath, "wb");
        if (!f) return -100 - files;
        int bad = 0;
        if (method == 0) {
            if (fwrite(data, 1, csize, f) != csize) bad = 1;
        } else if (method == 8) {
            uint8_t *buf = (uint8_t *)malloc(usize ? usize : 1);
            long r = puff_inflate(buf, usize, data, csize);
            if (r != (long)usize) { bad = 1; flog("inflate FAIL ret=%ld usize=%u", r, usize); }
            else if (fwrite(buf, 1, usize, f) != usize) bad = 1;
            free(buf);
        } else {
            bad = 1;
        }
        fclose(f);
        if (bad) return -200 - files;
        if (markerList) fprintf(markerList, "%s\n", fname);
        files++;
        off += 30 + fnlen + extralen + csize;
    }
    return files;
}

static void sha256_hex(const uint8_t *data, size_t len, char out[65]) {
    unsigned char h[32];
    gar_sha256(data, len, h);
    for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", h[i]);
    out[64] = 0;
}

// ---------- plugin AFR otomatis (untuk pengguna awam yang belum punya) ----------
static int plugin_present(void) {
    FILE *f = fopen("/data/GoldHEN/plugins/afr.prx", "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}
static int ensure_one_plugin(const char *fname, const char *urlPath, uint64_t expectedSize) {
    char dest[512];
    snprintf(dest, sizeof(dest), "/data/GoldHEN/plugins/%s", fname);
    FILE *chk = fopen(dest, "rb");
    if (chk) { fclose(chk); flog("%s sudah ada", fname); return 0; }
    {
        // Offline: salin dari bundle di dalam PKG kalau ada.
        char bundle[512];
        snprintf(bundle, sizeof(bundle), "/app0/assets/plugins/%s", fname);
        FILE *bf = fopen(bundle, "rb");
        if (bf) {
            mkdir("/data/GoldHEN/plugins", 0777);
            FILE *out = fopen(dest, "wb");
            int ok = out ? 1 : 0;
            if (out) {
                unsigned char buf[16384]; size_t n;
                while ((n = fread(buf, 1, sizeof(buf), bf)) > 0) {
                    if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
                }
                fclose(out);
            }
            fclose(bf);
            if (ok) { flog("%s terpasang dari bundle offline", fname); return 0; }
            flog("%s bundle gagal disalin, lanjut unduh dari server", fname);
        }
    }
    flog("%s belum ada, mengunduh dari server publik...", fname);
    snprintf(g_status, sizeof(g_status), "Mengunduh plugin %s ...", fname);
    char url[1024];
    snprintf(url, sizeof(url), "%s%s", ZIP_BASE_URL, urlPath);
    uint8_t *buf = NULL;
    size_t len = 0;
    int rc = http_get_mem(url, &buf, &len, expectedSize);
    if (rc != 0 || !buf) { flog("plugin %s download FAIL rc=%d", fname, rc); return -1; }
    mkdir("/data/GoldHEN/plugins", 0777);
    FILE *out = fopen(dest, "wb");
    if (!out) { free(buf); return -2; }
    size_t wr = fwrite(buf, 1, len, out);
    fclose(out);
    free(buf);
    if (wr != len) return -3;
    flog("%s terunduh %zu bytes", fname, len);
    return 0;
}
static int entry_in_default(const char *content, const char *entry) {
    if (!content) return 0;
    const char *def = strstr(content, "[default]");
    if (!def) return 0;
    const char *end = strstr(def + 9, "\n[");
    const char *hit = strstr(def, entry);
    return hit && (!end || hit < end);
}
static int ensure_plugins(void) {
    // Plugin yang diunduh dari server publik: semua plugin G113MODS kecuali
    // OrbisNet, gnmscale, dan grup vfg (force_1080p/force_30_fps/fliprate).
    static const struct { const char *fname; uint64_t expected; } SPECS[6] = {
        {"afr.prx", 91000},
        {"game_patch.prx", 155936},
        {"aio_fix_505.prx", 77696},
        {"button_swap.prx", 73784},
        {"gamepad_helper.prx", 112344},
        {"no_share_watermark.prx", 92208},
    };
    for (int i = 0; i < 6; i++) {
        char urlPath[128];
        snprintf(urlPath, sizeof(urlPath), "server/plugins/%s", SPECS[i].fname);
        if (ensure_one_plugin(SPECS[i].fname, urlPath, SPECS[i].expected) < 0) return -1;
        if (g_cancel) return -99;
    }
    const char *iniPath = "/data/GoldHEN/plugins.ini";
    char entriesBuf[6][512];
    const char *entries[6];
    for (int i = 0; i < 6; i++) {
        snprintf(entriesBuf[i], sizeof(entriesBuf[i]), "/data/GoldHEN/plugins/%s", SPECS[i].fname);
        entries[i] = entriesBuf[i];
    }
    char *content = NULL;
    size_t clen = 0;
    FILE *f = fopen(iniPath, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long s = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (s > 0) {
            content = (char *)malloc(s + 1);
            clen = fread(content, 1, s, f);
            content[clen] = 0;
        }
        fclose(f);
    }
    int need[6];
    int anyNeed = 0;
    for (int i = 0; i < 6; i++) { need[i] = entry_in_default(content, entries[i]) ? 0 : 1; if (need[i]) anyNeed = 1; }
    if (!anyNeed) {
        free(content);
        flog("plugins.ini: semua plugin sudah tercatat di [default]");
        return 0;
    }
    if (content) {
        FILE *bk = fopen("/data/GoldHEN/plugins.ini.bak", "wb");
        if (bk) { fwrite(content, 1, clen, bk); fclose(bk); flog("plugins.ini dicadangkan ke plugins.ini.bak"); }
    }
    char insertBuf[512] = "";
    for (int i = 0; i < 6; i++) {
        if (!need[i]) continue;
        strncat(insertBuf, entries[i], sizeof(insertBuf) - strlen(insertBuf) - 1);
        strncat(insertBuf, "\n", sizeof(insertBuf) - strlen(insertBuf) - 1);
    }
    char *out = NULL;
    size_t outlen = 0;
    char *defPos = content ? strstr(content, "[default]") : NULL;
    if (defPos) {
        char *nl = strchr(defPos, '\n');
        size_t headLen = nl ? (size_t)(nl - content + 1) : clen;
        outlen = clen + strlen(insertBuf) + 1;
        out = (char *)malloc(outlen + 1);
        memcpy(out, content, headLen);
        int pos = (int)headLen;
        memcpy(out + pos, insertBuf, strlen(insertBuf));
        pos += (int)strlen(insertBuf);
        memcpy(out + pos, content + headLen, clen - headLen);
        pos += (int)(clen - headLen);
        out[pos] = 0;
        outlen = (size_t)pos;
    } else {
        char add[640];
        snprintf(add, sizeof(add), "\n[default]\n%s", insertBuf);
        outlen = clen + strlen(add);
        out = (char *)malloc(outlen + 1);
        if (clen) memcpy(out, content, clen);
        memcpy(out + clen, add, strlen(add));
        outlen = clen + strlen(add);
        out[outlen] = 0;
    }
    FILE *wf = fopen(iniPath, "wb");
    if (!wf) { free(content); free(out); return -4; }
    fwrite(out, 1, outlen, wf);
    fclose(wf);
    free(content);
    free(out);
    flog("plugins.ini diperbarui (6 plugin di [default])");
    return 0;
}

static int install_mod(int idx) {
    ModEntry *m = &g_mods[idx];
    char url[1024];
    snprintf(url, sizeof(url), "%s%s", ZIP_BASE_URL, m->file);
    g_selMod = idx;
    g_installingMod = idx;
    g_installPct = 0;
    g_cancel = 0;
    m->status = ST_DOWNLOADING;
    snprintf(g_status, sizeof(g_status), "Mengunduh %s ...", m->name);
    flog("install_mod[%d] downloading %s", idx, url);
    draw_ui();
    flip_once();
    if (ensure_plugins() < 0) {
        snprintf(g_status, sizeof(g_status), "%s", g_cancel ? "Dibatalkan." : "Gagal unduh plugin. Cek internet.");
        g_installingMod = -1;
        refresh_statuses();
        return -10;
    }
    snprintf(g_status, sizeof(g_status), "Mengunduh %s ...", m->name);
    uint8_t *zip = NULL;
    size_t zlen = 0;
    int drc = -1;
    {
        // Offline: pakai zip mod yang dibundel di dalam PKG kalau ada.
        char bundleZip[512];
        snprintf(bundleZip, sizeof(bundleZip), "/app0/assets/mods/%s.zip", m->id);
        FILE *bf = fopen(bundleZip, "rb");
        if (bf) {
            fseek(bf, 0, SEEK_END); long blen = ftell(bf); fseek(bf, 0, SEEK_SET);
            zip = (uint8_t *)malloc(blen > 0 ? blen : 1);
            if (zip && blen > 0 && fread(zip, 1, blen, bf) == (size_t)blen) {
                zlen = (size_t)blen; drc = 0;
                flog("install_mod[%d] memakai bundle offline %s (%zu bytes)", idx, bundleZip, zlen);
                install_progress_draw(50);
            }
            fclose(bf);
            if (drc != 0) { free(zip); zip = NULL; }
        }
    }
    if (drc != 0) drc = http_get_mem(url, &zip, &zlen, m->size);
    if (drc != 0) {
        flog("install_mod[%d] download FAIL rc=%d", idx, drc);
        snprintf(g_status, sizeof(g_status), "%s", g_cancel ? "Dibatalkan." : "Gagal unduh. Cek internet.");
        g_installingMod = -1;
        refresh_statuses();
        return -1;
    }
    flog("install_mod[%d] downloaded %zu bytes", idx, zlen);
    if (m->size && zlen != m->size) {
        snprintf(g_status, sizeof(g_status), "Ukuran tidak cocok (%zu vs %llu)", zlen, (unsigned long long)m->size);
        free(zip);
        g_installingMod = -1;
        refresh_statuses();
        return -2;
    }
    if (m->sha[0]) {
        char hx[65];
        sha256_hex(zip, zlen, hx);
        if (strcmp(hx, m->sha) != 0) {
            flog("install_mod[%d] SHA MISMATCH got %s", idx, hx);
            snprintf(g_status, sizeof(g_status), "SHA-256 tidak cocok, unduhan ditolak.");
            free(zip);
            g_installingMod = -1;
            refresh_statuses();
            return -3;
        }
        flog("install_mod[%d] SHA256 OK", idx);
    }
    mkdir("/data/GAR113/installed", 0777);
    char markerPath[512];
    marker_path(m->id, markerPath, sizeof(markerPath));
    FILE *mf = fopen(markerPath, "w");
    if (!mf) {
        snprintf(g_status, sizeof(g_status), "Gagal tulis status terpasang.");
        free(zip);
        g_installingMod = -1;
        refresh_statuses();
        return -4;
    }
    fprintf(mf, "%llu %s\n", (unsigned long long)m->size, m->version);
    snprintf(g_status, sizeof(g_status), "Menginstall ke AFR/%s ...", m->target_dir);
    int n = unzip_to(zip, zlen, AFR_BASE, mf);
    fclose(mf);
    free(zip);
    if (n < 0) {
        remove(markerPath);
        if (g_cancel) snprintf(g_status, sizeof(g_status), "Dibatalkan.");
        else snprintf(g_status, sizeof(g_status), "Gagal ekstrak (kode %d)", n);
        flog("install_mod[%d] unzip FAIL n=%d cancel=%d", idx, n, g_cancel);
        g_installingMod = -1;
        refresh_statuses();
        return -5;
    }
    flog("install_mod[%d] OK %d files", idx, n);
    g_installingMod = -1;
    g_installPct = 0;
    refresh_statuses();
    snprintf(g_status, sizeof(g_status), "Patch Indo-Ku ke-load! Restart game-nya untuk main.");
    return 0;
}

static int hapus_mod(int idx) {
    ModEntry *m = &g_mods[idx];
    char markerPath[512];
    marker_path(m->id, markerPath, sizeof(markerPath));
    FILE *f = fopen(markerPath, "r");
    if (f) {
        char line[1024];
        int first = 1;
        while (fgets(line, sizeof(line), f)) {
            if (first) { first = 0; continue; }
            line[strcspn(line, "\r\n")] = 0;
            if (!line[0]) continue;
            char full[1400];
            snprintf(full, sizeof(full), "%s/%s", AFR_BASE, line);
            remove(full);
        }
        fclose(f);
    }
    remove(markerPath);
    g_confirmDelete = 0;
    refresh_statuses();
    snprintf(g_status, sizeof(g_status), "Patch dihapus: %s", m->name);
    flog("hapus_mod[%d] done", idx);
    return 0;
}

// ---------- gambar UI (layout PatchKu 1280x720, digambar di 1920x1080) ----------
static int textW(FT_Face face, const char *s) {
    if (!face) return 0;
    int total = 0;
    for (const char *p = s; *p; p++) {
        FT_UInt gi = FT_Get_Char_Index(face, (FT_ULong)(unsigned char)*p);
        if (FT_Load_Glyph(face, gi, FT_LOAD_DEFAULT) == 0)
            total += (int)(face->glyph->advance.x >> 6);
    }
    return total;
}
static void textAt(int x, int topY, const char *s, FT_Face face, int size, Color bgc, Color fgc) {
    if (!face || !s || !s[0]) return;
    g_scene->DrawText((char *)s, face, x, topY + (size * 85) / 100, bgc, fgc);
}
static void drawTextFit(int x, int topY, int maxW, const char *s, FT_Face face, int size, Color bgc, Color fgc) {
    if (!face || !s) return;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", s);
    while (buf[0] && textW(face, buf) > maxW) {
        size_t L = strlen(buf);
        if (L <= 3) { buf[0] = 0; break; }
        buf[L - 1] = 0;
        if (L >= 3) { buf[L - 3] = '.'; buf[L - 2] = '.'; }
    }
    textAt(x, topY, buf, face, size, bgc, fgc);
}
static Color lerpColor(Color a, Color b, int t1000) {
    Color c;
    c.r = (uint8_t)(a.r + (b.r - a.r) * t1000 / 1000);
    c.g = (uint8_t)(a.g + (b.g - a.g) * t1000 / 1000);
    c.b = (uint8_t)(a.b + (b.b - a.b) * t1000 / 1000);
    return c;
}
static void gradientRect(int x, int y, int w, int h, Color c1, Color c2) {
    int band = 16;
    for (int yy = y; yy < y + h; yy += band) {
        int bh = band < (y + h - yy) ? band : (y + h - yy);
        int t = h > 0 ? (yy - y) * 1000 / h : 0;
        g_scene->DrawRectangle(x, yy, w, bh, lerpColor(c1, c2, t));
    }
}
static void focusBorder(int x, int y, int w, int h, int focused) {
    if (!focused) return;
    Color white = {255, 255, 255};
    int t = 5, e = 5;
    g_scene->DrawRectangle(x - e, y - e, w + 2 * e, t, white);
    g_scene->DrawRectangle(x - e, y + h - t + e, w + 2 * e, t, white);
    g_scene->DrawRectangle(x - e, y - e, t, h + 2 * e, white);
    g_scene->DrawRectangle(x + w - t + e, y - e, t, h + 2 * e, white);
}
static void lowerStr(char *dst, const char *src, size_t dstSize) {
    size_t i = 0;
    for (; src[i] && i + 1 < dstSize; i++) dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = 0;
}
static int modInFilter(ModEntry *m) {
    if (g_query[0]) {
        char hn[256], hq[128];
        lowerStr(hn, m->name, sizeof(hn));
        lowerStr(hq, g_query, sizeof(hq));
        if (!strstr(hn, hq)) return 0;
    }
    switch (g_page) {
        case PAGE_PUSTAKA: return m->status == ST_INSTALLED;
        case PAGE_UNDUHAN: return m->status == ST_DOWNLOADING;
        case PAGE_PEMBARUAN: return m->status == ST_UPDATE;
        default: return 1;
    }
}

static void draw_ui(void) {
    if (!g_scene) return;
    Color white = {255, 255, 255};
    Color muted = {154, 163, 199};
    Color footerC = {141, 156, 196};
    Color accent = accentColor();
    g_focusCount = 0;

    // latar gradien vertikal
    gradientRect(0, 0, 1920, 1080, {10, 15, 34}, {20, 28, 61});
    // sidebar
    Color sideBg = {6, 8, 18};
    g_scene->DrawRectangle(0, 0, 330, 1080, sideBg);
    textAt(32, 36, "G113MODS", g_fontBig, 64, sideBg, white);

    // menu sidebar
    for (int i = 0; i < 5; i++) {
        int y = 170 + i * 84;
        bool active = (i == g_page);
        Color bgc = active ? accent : sideBg;
        g_scene->DrawRectangle(16, y, 298, 72, bgc);
        textAt(24 + 24, y + 16, PAGE_NAMES[i], g_fontSmall, 40, bgc, white);
        int fi = g_focusCount;
        addFocus(16, y, 298, 72, ACT_MENU, i);
        if (fi == g_focusIdx) focusBorder(16, y, 298, 72, 1);
    }

    const int mainX = 378;
    const int mainR = 1920 - 48;
    // header: kotak cari
    {
        int bx = mainX, by = 36, bw = 570, bh = 64;
        Color searchBg = {38, 44, 72};
        g_scene->DrawRectangle(bx, by, bw, bh, searchBg);
        int fi = g_focusCount;
        addFocus(bx, by, bw, bh, ACT_SEARCH, 0);
        bool focused = (fi == g_focusIdx);
        focusBorder(bx, by, bw, bh, focused);
        if (g_query[0]) {
            char disp[96];
            if (g_searchEdit) snprintf(disp, sizeof(disp), "%s_", g_query);
            else snprintf(disp, sizeof(disp), "%s", g_query);
            textAt(bx + 28, by + 12, disp, g_fontSmall, 40, searchBg, white);
        } else {
            textAt(bx + 28, by + 12, g_searchEdit ? "_" : "Cari game...", g_fontSmall, 40, searchBg, muted);
        }
        // notifikasi + jam di kanan
        int upd = 0;
        for (int i = 0; i < g_modCount; i++) if (g_mods[i].status == ST_UPDATE) upd++;
        char notif[128], jam[32] = "--:--";
        if (upd > 0) snprintf(notif, sizeof(notif), "%d pembaruan tersedia", upd);
        else snprintf(notif, sizeof(notif), "Semua sudah terbaru");
        time_t now = time(NULL);
        struct tm *lt = now != (time_t)-1 ? localtime(&now) : NULL;
        if (lt) strftime(jam, sizeof(jam), "%H:%M", lt);
        int jamW = textW(g_fontSmall, jam);
        int notifW = textW(g_fontSmall, notif);
        textAt(mainR - jamW, by + 12, jam, g_fontSmall, 40, {10,15,34}, white);
        textAt(mainR - jamW - 24 - notifW, by + 12, notif, g_fontSmall, 40, {10,15,34}, muted);
    }

    ModEntry *sel = (g_selMod >= 0 && g_selMod < g_modCount) ? &g_mods[g_selMod] : NULL;
    Color heroBg1 = {10, 15, 34}, heroBg2 = {20, 28, 61};
    if (sel) { heroBg1 = PALETTE[g_selMod % 8][0]; heroBg2 = PALETTE[g_selMod % 8][1]; }
    // hero
    const int heroX = mainX, heroY = 150, heroW = mainR - mainX, heroH = 315;
    gradientRect(heroX, heroY, heroW, heroH, heroBg1, heroBg2);
    if (sel) {
        char sub[384];
        char sizestr[32];
        if (sel->size >= 1024 * 1024) snprintf(sizestr, sizeof(sizestr), "%llu MB", (unsigned long long)((sel->size + 512 * 1024) / (1024 * 1024)));
        else snprintf(sizestr, sizeof(sizestr), "%llu KB", (unsigned long long)(sel->size / 1024));
        if (sel->status == ST_DOWNLOADING) snprintf(sub, sizeof(sub), "Patch Bahasa Indonesia v%s • %s • %s %d%%", sel->version, sizestr, status_text(sel->status), g_installPct);
        else if (sel->status == ST_INSTALLED) snprintf(sub, sizeof(sub), "Patch Bahasa Indonesia v%s • %s • Terpasang • Patch Indo-Ku ke-load", sel->version, sizestr);
        else snprintf(sub, sizeof(sub), "Patch Bahasa Indonesia v%s • %s • %s", sel->version, sizestr, status_text(sel->status));
        drawTextFit(heroX + 42, heroY + 40, heroW - 84, sel->name, g_fontBig, 64, heroBg1, white);
        drawTextFit(heroX + 42, heroY + 128, heroW - 84, sub, g_fontSmall, 40, heroBg1, {224, 231, 255});
        // progress bar
        int pct = sel->status == ST_DOWNLOADING ? g_installPct : (sel->status == ST_INSTALLED ? 100 : 0);
        Color barBg = {0, 0, 0};
        Color barFg = {56, 224, 139};
        g_scene->DrawRectangle(heroX + 42, heroY + 198, 690, 12, barBg);
        if (pct > 0) g_scene->DrawRectangle(heroX + 42, heroY + 198, 690 * pct / 100, 12, barFg);
        // tombol
        const char *primary = "Pasang patch";
        if (sel->status == ST_INSTALLED) primary = g_confirmDelete ? "Yakin hapus?" : "Hapus patch";
        else if (sel->status == ST_DOWNLOADING) primary = "Batalkan";
        else if (sel->status == ST_UPDATE) primary = "Perbarui";
        Color btnBg = {5, 7, 15};
        int bx1 = heroX + 42, by1 = heroY + 232;
        g_scene->DrawRectangle(bx1, by1, 300, 64, btnBg);
        int fi1 = g_focusCount;
        addFocus(bx1, by1, 300, 64, ACT_PRIMARY, g_selMod);
        focusBorder(bx1, by1, 300, 64, fi1 == g_focusIdx);
        textAt(bx1 + 28, by1 + 12, primary, g_fontSmall, 40, btnBg, white);
        int bx2 = bx1 + 300 + 16;
        g_scene->DrawRectangle(bx2, by1, 180, 64, btnBg);
        int fi2 = g_focusCount;
        addFocus(bx2, by1, 180, 64, ACT_INFO, g_selMod);
        focusBorder(bx2, by1, 180, 64, fi2 == g_focusIdx);
        textAt(bx2 + 28, by1 + 12, "Info", g_fontSmall, 40, btnBg, white);
    } else {
        textAt(heroX + 42, heroY + 40, "G113MODS", g_fontBig, 64, heroBg1, white);
        textAt(heroX + 42, heroY + 128, "Belum ada mod. Cek koneksi internet.", g_fontSmall, 40, heroBg1, {224, 231, 255});
    }

    // judul isi
    int contentY = heroY + heroH + 28;
    textAt(mainX, contentY, PAGE_NAMES[g_page], g_fontSmall, 40, {14,18,38}, white);
    int gridY = contentY + 64;

    if (g_page == PAGE_PENGATURAN) {
        const char *themeNames[3] = {"Warna biru", "Warna ungu", "Warna hijau"};
        for (int i = 0; i < 3; i++) {
            int y = gridY + i * 100;
            Color rowBg = {255, 255, 255};
            g_scene->DrawRectangle(mainX, y, mainR - mainX, 84, {30, 36, 66});
            g_scene->DrawRectangle(mainX + 24, y + 18, 48, 48, THEMES[i]);
            textAt(mainX + 96, y + 18, themeNames[i], g_fontSmall, 40, {30,36,66}, white);
            if (g_themeIdx == i) textAt(mainR - 180, y + 18, "Aktif", g_fontSmall, 40, {30,36,66}, accent);
            (void)rowBg;
            int fi = g_focusCount;
            addFocus(mainX, y, mainR - mainX, 84, ACT_THEME, i);
            focusBorder(mainX, y, mainR - mainX, 84, fi == g_focusIdx);
        }
        {
            int y = gridY + 3 * 100;
            char autoTxt[128];
            snprintf(autoTxt, sizeof(autoTxt), "Pembaruan otomatis: %s", g_autoUpdate ? "Nyala" : "Mati");
            g_scene->DrawRectangle(mainX, y, mainR - mainX, 84, {30, 36, 66});
            textAt(mainX + 24, y + 18, autoTxt, g_fontSmall, 40, {30,36,66}, white);
            int fi = g_focusCount;
            addFocus(mainX, y, mainR - mainX, 84, ACT_AUTO, 0);
            focusBorder(mainX, y, mainR - mainX, 84, fi == g_focusIdx);
        }
        {
            int y = gridY + 4 * 100;
            g_scene->DrawRectangle(mainX, y, mainR - mainX, 84, {30, 36, 66});
            textAt(mainX + 24, y + 18, "Reset data", g_fontSmall, 40, {30,36,66}, white);
            int fi = g_focusCount;
            addFocus(mainX, y, mainR - mainX, 84, ACT_RESET, 0);
            focusBorder(mainX, y, mainR - mainX, 84, fi == g_focusIdx);
        }
    } else {
        int filtered[MAX_MODS];
        int nf = 0;
        for (int i = 0; i < g_modCount; i++) if (modInFilter(&g_mods[i])) filtered[nf++] = i;
        if (nf == 0) {
            textAt(mainX, gridY + 10, "Belum ada game di sini.", g_fontSmall, 40, {14,18,38}, muted);
        } else {
            const int cardW = 278, cardH = 190, gapX = 36, gapY = 24;
            int cols = (mainR - mainX + gapX) / (cardW + gapX);
            if (cols < 1) cols = 1;
            // scroll sederhana: jaga kartu fokus terlihat
            int focusRow = 0;
            for (int k = 0; k < nf; k++) if (filtered[k] == g_selMod) focusRow = k / cols;
            int totalRows = (nf + cols - 1) / cols;
            int scrollRow = focusRow;
            if (scrollRow > totalRows - 2) scrollRow = totalRows - 2;
            if (scrollRow < 0) scrollRow = 0;
            int visibleRows = 2;
            for (int k = scrollRow * cols; k < nf && k < (scrollRow + visibleRows) * cols; k++) {
                int mi = filtered[k];
                int col = k % cols;
                int row = k / cols - scrollRow;
                int cx = mainX + col * (cardW + gapX);
                int cy = gridY + row * (cardH + gapY);
                Color c1 = PALETTE[mi % 8][0], c2 = PALETTE[mi % 8][1];
                int fi = g_focusCount;
                bool focused = false;
                // fokus ditentukan sesudah addFocus; gambar border sesudah kartu
                gradientRect(cx, cy, cardW, cardH, c1, c2);
                drawTextFit(cx + 18, cy + cardH - 92, cardW - 36, g_mods[mi].name, g_fontSmall, 40, c1, white);
                const char *st = status_text(g_mods[mi].status);
                char stLine[128];
                if (g_mods[mi].status == ST_DOWNLOADING && mi == g_installingMod)
                    snprintf(stLine, sizeof(stLine), "%s %d%%", st, g_installPct);
                else
                    snprintf(stLine, sizeof(stLine), "%s", st);
                textAt(cx + 18, cy + cardH - 48, stLine, g_fontTiny, 28, c1, {224, 231, 255});
                addFocus(cx, cy, cardW, cardH, ACT_CARD, mi);
                focused = (fi == g_focusIdx);
                if (focused) focusBorder(cx, cy, cardW, cardH, 1);
            }
        }
    }

    // footer
    textAt(mainX, 1014, "Tombol arah: pindah  |  X: pilih  |  O: kembali", g_fontSmall, 40, {14,18,38}, footerC);
    textAt(mainX, 1014 + 52, g_status, g_fontTiny, 28, {14,18,38}, footerC);

    // overlay info
    if (g_infoOpen && sel) {
        Color dim = {5, 7, 15};
        g_scene->DrawRectangle(0, 0, 1920, 1080, dim);
        int bx = 460, by = 240, bw = 1000, bh = 560;
        gradientRect(bx, by, bw, bh, {20, 28, 61}, {10, 15, 34});
        g_scene->DrawRectangle(bx, by, bw, 6, white);
        g_scene->DrawRectangle(bx, by + bh - 6, bw, 6, white);
        g_scene->DrawRectangle(bx, by, 6, bh, white);
        g_scene->DrawRectangle(bx + bw - 6, by, 6, bh, white);
        int ly = by + 36;
        drawTextFit(bx + 40, ly, bw - 80, sel->name, g_fontBig, 64, {20,28,61}, white); ly += 90;
        char line[512];
        snprintf(line, sizeof(line), "Game: %s", sel->game[0] ? sel->game : "-");
        textAt(bx + 40, ly, line, g_fontSmall, 40, {20,28,61}, white); ly += 56;
        snprintf(line, sizeof(line), "Versi patch %s • %s • %s", sel->version, sel->title_id, status_text(sel->status));
        textAt(bx + 40, ly, line, g_fontSmall, 40, {20,28,61}, {224,231,255}); ly += 56;
        if (sel->desc[0]) {
            // bungkus deskripsi per kata, maks 5 baris
            char work[512];
            snprintf(work, sizeof(work), "%s", sel->desc);
            int lines = 0;
            char *save = NULL;
            char *tok = strtok_r(work, " ", &save);
            char cur[256] = "";
            while (tok && lines < 5) {
                if ((int)strlen(cur) + (int)strlen(tok) + 1 > 62) {
                    textAt(bx + 40, ly, cur, g_fontTiny, 28, {20,28,61}, muted); ly += 40; lines++;
                    snprintf(cur, sizeof(cur), "%s", tok);
                } else {
                    if (cur[0]) strncat(cur, " ", sizeof(cur) - strlen(cur) - 1);
                    strncat(cur, tok, sizeof(cur) - strlen(cur) - 1);
                }
                tok = strtok_r(NULL, " ", &save);
            }
            if (cur[0] && lines < 5) textAt(bx + 40, ly, cur, g_fontTiny, 28, {20,28,61}, muted);
        }
        textAt(bx + 40, by + bh - 70, "X / O: tutup", g_fontSmall, 40, {20,28,61}, footerC);
    }

    if (g_focusIdx >= g_focusCount) g_focusIdx = 0;
    if (g_focusReset && g_focusCount > 0) {
        g_focusReset = 0;
        for (int i = 0; i < g_focusCount; i++) {
            if (g_focus[i].action == ACT_CARD && g_focus[i].idx == g_selMod) { g_focusIdx = i; break; }
            if (g_focus[i].action == ACT_PRIMARY) g_focusIdx = i;
        }
    }
}

static void flip_once(void) {
    int fid = g_frameId;
    int32_t submitRc = g_scene->SubmitFlip(fid);
    int32_t waitRc = g_scene->FrameWait(fid);
    if (fid <= 10) {
        flog("frame%d: submitRc=%d waitRc=%d flipNum=%lld flipArg=%lld pending=%d curBuf=%d",
             fid, submitRc, waitRc, (long long)g_scene->GetLastFlipNum(), (long long)g_scene->GetLastFlipArg(),
             g_scene->GetLastFlipPending(), g_scene->GetLastCurrentBuffer());
    }
    g_scene->FrameBufferSwap();
    g_frameId++;
    if (fid > 0 && fid % 300 == 0) flog("still running frame %d", fid);
}

static void hide_splash_once(void) {
    if (g_hideSplashDone) return;
    g_hideSplashDone = 1;
    int32_t rc = sceSystemServiceHideSplashScreen();
    flog("HideSplashScreen rc=%d", rc);
}

static void geser(int dx, int dy) {
    if (g_focusCount == 0) return;
    if (g_focusIdx >= g_focusCount) g_focusIdx = 0;
    FocusItem cur = g_focus[g_focusIdx];
    float cx = cur.x + cur.w / 2.0f, cy = cur.y + cur.h / 2.0f;
    int best = -1;
    float bestScore = 1e18f;
    for (int i = 0; i < g_focusCount; i++) {
        if (i == g_focusIdx) continue;
        FocusItem it = g_focus[i];
        float qx = it.x + it.w / 2.0f, qy = it.y + it.h / 2.0f;
        float ddx = qx - cx, ddy = qy - cy;
        float maju = ddx * (float)dx + ddy * (float)dy;
        if (maju < 10) continue;
        float score = maju + 3.0f * fabsf(dx ? ddy : ddx);
        if (score < bestScore) { bestScore = score; best = i; }
    }
    if (best >= 0) g_focusIdx = best;
}

static void reset_all_data(void) {
    for (int i = 0; i < g_modCount; i++) {
        char path[512];
        marker_path(g_mods[i].id, path, sizeof(path));
        remove(path);
    }
    g_confirmDelete = 0;
    refresh_statuses();
    snprintf(g_status, sizeof(g_status), "Data direset.");
    flog("reset data done");
}

static void activate_focus(void) {
    if (g_focusCount == 0 || g_focusIdx >= g_focusCount) return;
    FocusItem it = g_focus[g_focusIdx];
    switch (it.action) {
        case ACT_MENU:
            g_page = it.idx;
            g_focusReset = 1;
            break;
        case ACT_SEARCH:
            g_searchEdit = 1;
            g_searchCursor = (int)strlen(g_query);
            snprintf(g_status, sizeof(g_status), "Ketik: atas/bawah huruf, kiri/kanan geser, X selesai.");
            break;
        case ACT_PRIMARY: {
            if (g_selMod < 0) break;
            ModEntry *m = &g_mods[g_selMod];
            if (m->status == ST_DOWNLOADING) {
                g_cancel = 1;
            } else if (m->status == ST_INSTALLED) {
                if (!g_confirmDelete) {
                    g_confirmDelete = 1;
                    snprintf(g_status, sizeof(g_status), "Hapus patch ini? Tekan X lagi untuk yakin, O batal.");
                } else {
                    hapus_mod(g_selMod);
                }
            } else {
                install_mod(g_selMod);
            }
            break;
        }
        case ACT_INFO:
            if (g_selMod >= 0) g_infoOpen = 1;
            break;
        case ACT_CARD:
            g_selMod = it.idx;
            g_confirmDelete = 0;
            break;
        case ACT_THEME:
            g_themeIdx = it.idx;
            save_settings();
            snprintf(g_status, sizeof(g_status), "Tema diganti.");
            break;
        case ACT_AUTO:
            g_autoUpdate = g_autoUpdate ? 0 : 1;
            save_settings();
            snprintf(g_status, sizeof(g_status), "Pembaruan otomatis: %s", g_autoUpdate ? "Nyala" : "Mati");
            break;
        case ACT_RESET:
            reset_all_data();
            break;
    }
}

static char cycleChar(char c, int dir) {
    const char *cs = "abcdefghijklmnopqrstuvwxyz0123456789 ";
    const char *pos = strchr(cs, tolower((unsigned char)c));
    int n = (int)strlen(cs);
    int i = pos ? (int)(pos - cs) : 25;
    i = (i + dir + n) % n;
    return cs[i];
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("/data/GAR113", 0777);
    mkdir("/data/GAR113/installed", 0777);
    flog("PatchKu start");
    load_settings();

    g_scene = new Scene2D(1920, 1080, 4);
    if (!g_scene->Init(0xC000000, 2)) {
        flog("FAIL scene Init");
        return 1;
    }
    flog("scene Init OK videoUserId=%d videoHandle=%d", g_scene->GetVideoUserId(), g_scene->GetVideoHandle());

    const char *fontPath = "/app0/assets/fonts/font.ttf";
    bool fbOk = g_scene->InitFont(&g_fontBig, fontPath, 64);
    bool fsOk = g_scene->InitFont(&g_fontSmall, fontPath, 40);
    bool ftOk = g_scene->InitFont(&g_fontTiny, fontPath, 28);
    flog("InitFont big=%d small=%d tiny=%d", (int)fbOk, (int)fsOk, (int)ftOk);
    if (!g_fontSmall) g_fontSmall = g_fontBig;
    if (!g_fontTiny) g_fontTiny = g_fontSmall;

    // Pad
    int32_t userID = 0;
    OrbisUserServiceInitializeParams uparam;
    memset(&uparam, 0, sizeof(uparam));
    uparam.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    int32_t usRc = sceUserServiceInitialize(&uparam);
    int32_t guRc = sceUserServiceGetInitialUser(&userID);
    flog("userservice initRc=%d getInitialUserRc=%d userID=%d", usRc, guRc, userID);
    int32_t padInitRc = scePadInit();
    g_pad = scePadOpen(userID, 0, 0, NULL);
    flog("pad initRc=%d userID=%d handle=%d", padInitRc, userID, g_pad);

    // Tampilkan UI segera (menimpa splash PIC1) sebelum download manifest.
    snprintf(g_status, sizeof(g_status), "Memuat manifest...");
    g_selMod = -1;
    for (int pre = 0; pre < 3; pre++) {
        draw_ui();
        flip_once();
        if (pre == 0) hide_splash_once();
    }
    flog("preflip done, splash hidden=%d", g_hideSplashDone);

    // Jaringan + manifest
    mkdir(TMP_DIR, 0777);
    if (!http_init()) {
        flog("FAIL http_init");
        snprintf(g_status, sizeof(g_status), "Gagal init jaringan (cek internet)");
    } else {
        flog("http_init OK");
        uint8_t *json = NULL;
        size_t jlen = 0;
        {
            FILE *bf = fopen("/app0/assets/manifest.json", "rb");
            if (bf) {
                fseek(bf, 0, SEEK_END); long blen = ftell(bf); fseek(bf, 0, SEEK_SET);
                if (blen > 0) {
                    json = (uint8_t *)malloc(blen + 1);
                    if (json && fread(json, 1, blen, bf) == (size_t)blen) { json[blen] = 0; jlen = (size_t)blen; flog("manifest dari bundle offline (%zu bytes)", jlen); }
                    else { free(json); json = NULL; }
                }
                fclose(bf);
            }
        }
        if (!json && http_get_mem(MANIFEST_URL, &json, &jlen, 0) != 0) json = NULL;
        if (json) {
            char *js = (char *)malloc(jlen + 1);
            memcpy(js, json, jlen); js[jlen] = 0;
            parse_manifest(js);
            flog("manifest downloaded %zu bytes, mods=%d", jlen, g_modCount);
            free(js); free(json);
            refresh_statuses();
            if (g_modCount > 0) g_selMod = 0;
            {
                int anyInstalled = 0;
                for (int i = 0; i < g_modCount; i++) if (g_mods[i].status == ST_INSTALLED) anyInstalled = 1;
                if (anyInstalled && plugin_present())
                    snprintf(g_status, sizeof(g_status), "Patch Indo-Ku ke-load (sudah terpasang).");
                else if (!plugin_present())
                    snprintf(g_status, sizeof(g_status), "Plugin AFR belum ada - otomatis terunduh saat pasang mod.");
                else
                    snprintf(g_status, sizeof(g_status), "%d mod tersedia - atas/bawah pilih, X pasang, O keluar", g_modCount);
            }
            if (g_autoUpdate) {
                for (int i = 0; i < g_modCount; i++) {
                    if (g_mods[i].status == ST_UPDATE) {
                        flog("auto-update mod %d", i);
                        install_mod(i);
                    }
                }
            }
        } else {
            flog("FAIL manifest download");
            snprintf(g_status, sizeof(g_status), "Gagal unduh manifest (cek internet)");
        }
    }

    flog("entering main loop, mods=%d", g_modCount);
    uint32_t prevButtons = 0;
    for (;;) {
        OrbisPadData padData;
        memset(&padData, 0, sizeof(padData));
        int32_t prc = -1;
        if (g_pad >= 0) prc = scePadReadState(g_pad, &padData);
        uint32_t buttons = (prc == 0) ? padData.buttons : 0;
        if (g_frameId <= 10) flog("frame%d: pad buttons=%08x", g_frameId, buttons);
        uint32_t pressed = buttons & ~prevButtons;
        prevButtons = buttons;

        if (g_searchEdit) {
            int L = (int)strlen(g_query);
            if (pressed & ORBIS_PAD_BUTTON_UP) {
                if (g_searchCursor >= L) {
                    char nc = cycleChar(L > 0 ? g_query[L - 1] : 'a', 1);
                    if (L < (int)sizeof(g_query) - 1) { g_query[L] = nc; g_query[L + 1] = 0; g_searchCursor = L + 1; }
                } else {
                    g_query[g_searchCursor] = cycleChar(g_query[g_searchCursor], 1);
                }
            } else if (pressed & ORBIS_PAD_BUTTON_DOWN) {
                if (g_searchCursor >= L) {
                    char nc = cycleChar(L > 0 ? g_query[L - 1] : 'a', -1);
                    if (L < (int)sizeof(g_query) - 1) { g_query[L] = nc; g_query[L + 1] = 0; g_searchCursor = L + 1; }
                } else {
                    g_query[g_searchCursor] = cycleChar(g_query[g_searchCursor], -1);
                }
            } else if (pressed & ORBIS_PAD_BUTTON_LEFT) {
                if (g_searchCursor > 0) g_searchCursor--;
            } else if (pressed & ORBIS_PAD_BUTTON_RIGHT) {
                if (g_searchCursor < L) g_searchCursor++;
            } else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
                g_searchEdit = 0;
                snprintf(g_status, sizeof(g_status), "Pencarian: %s", g_query[0] ? g_query : "(kosong)");
            } else if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
                g_searchEdit = 0;
            }
        } else if (g_infoOpen) {
            if (pressed & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_CIRCLE)) g_infoOpen = 0;
        } else if (g_confirmDelete) {
            if (pressed & ORBIS_PAD_BUTTON_CROSS) {
                if (g_selMod >= 0) hapus_mod(g_selMod);
            } else if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
                g_confirmDelete = 0;
                snprintf(g_status, sizeof(g_status), "Batal hapus.");
            } else {
                if (pressed & ORBIS_PAD_BUTTON_UP) geser(0, -1);
                else if (pressed & ORBIS_PAD_BUTTON_DOWN) geser(0, 1);
                else if (pressed & ORBIS_PAD_BUTTON_LEFT) geser(-1, 0);
                else if (pressed & ORBIS_PAD_BUTTON_RIGHT) geser(1, 0);
            }
        } else {
            if (pressed & ORBIS_PAD_BUTTON_UP) geser(0, -1);
            else if (pressed & ORBIS_PAD_BUTTON_DOWN) geser(0, 1);
            else if (pressed & ORBIS_PAD_BUTTON_LEFT) geser(-1, 0);
            else if (pressed & ORBIS_PAD_BUTTON_RIGHT) geser(1, 0);
            else if (pressed & ORBIS_PAD_BUTTON_CROSS) activate_focus();
            else if (pressed & ORBIS_PAD_BUTTON_CIRCLE) {
                if (g_page != PAGE_BERANDA) {
                    g_page = PAGE_BERANDA;
                    g_focusReset = 1;
                } else {
                    break;
                }
            }
        }

        draw_ui();
        flip_once();
    }
    flog("exit by user");
    return 0;
}
