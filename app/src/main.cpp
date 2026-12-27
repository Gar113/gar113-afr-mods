// GAR113 Mod Installer — PS4 homebrew (OpenOrbis)
// Baca manifest dari repo gar113-afr-mods (CDN jsDelivr), tampilkan daftar mod,
// unduh zip terpilih, verifikasi ukuran, ekstrak ke /data/GoldHEN/AFR/<TITLEID>/.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <sys/stat.h>

#include <orbis/Http.h>
#include <orbis/Ssl.h>
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/Zlib.h>

#include "graphics.h"
#include "log.h"
#include <sstream>
std::stringstream debugLogStream;

#define MANIFEST_URL "https://cdn.jsdelivr.net/gh/Gar113/gar113-afr-mods@main/manifest.json"
#define ZIP_BASE_URL "https://cdn.jsdelivr.net/gh/Gar113/gar113-afr-mods@main/"
#define AFR_BASE "/data/GoldHEN/AFR"
#define TMP_DIR "/data/GAR113"
#define MAX_MODS 32

#define HTTP_USER_AGENT "Mozilla/5.0 (PLAYSTATION 4; 1.00)"
#define NET_POOLSIZE (4 * 1024)

typedef struct {
    char id[64];
    char name[128];
    char title_id[16];
    char file[256];
    char target_dir[32];
    uint64_t size;
} ModEntry;

// Log diagnostik ke /data/GAR113/log.txt (dibaca via FTP bila crash)
static void flog(const char *fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    FILE *f = fopen("/data/GAR113/log.txt", "a");
    if (f) { fprintf(f, "%s\n", buf); fclose(f); }
    printf("%s\n", buf);
}

static ModEntry g_mods[MAX_MODS];
static int g_modCount = 0;
static char g_status[256] = "Memuat...";
static int libnetMemId = 0, libhttpCtxId = 0, libsslCtxId = 0;

static int skipSslCallback(int libsslId, unsigned int verifyErr, void *const sslCert[], int certNum, void *userArg) {
    (void)libsslId; (void)verifyErr; (void)sslCert; (void)certNum; (void)userArg;
    return 1; // HTTP_SUCCESS: lewati verifikasi sertifikat (CDN tepercaya)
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

// Unduh URL ke memori. Return 0 sukses.
static int http_get_mem(const char *url, uint8_t **out, size_t *outLen) {
    int tpl = sceHttpCreateTemplate(libhttpCtxId, HTTP_USER_AGENT, ORBIS_HTTP_VERSION_1_1, 1);
    if (tpl < 0) return -1;
    sceHttpsSetSslCallback(tpl, skipSslCallback, NULL);
    int conn = sceHttpCreateConnectionWithURL(tpl, url, 1);
    if (conn < 0) { sceHttpDeleteTemplate(tpl); return -2; }
    int req = sceHttpCreateRequestWithURL(conn, ORBIS_METHOD_GET, url, 0);
    if (req < 0) { sceHttpDeleteConnection(conn); sceHttpDeleteTemplate(tpl); return -3; }
    if (sceHttpSendRequest(req, NULL, 0) < 0) goto fail;
    {
        int32_t status = 0;
        if (sceHttpGetStatusCode(req, &status) < 0 || status != 200) goto fail;
    }
    {
        size_t cap = 1 << 20, len = 0;
        uint8_t *buf = (uint8_t *)malloc(cap);
        uint8_t chunk[64 * 1024];
        for (;;) {
            int32_t n = sceHttpReadData(req, chunk, sizeof(chunk));
            if (n < 0) { free(buf); goto fail; }
            if (n == 0) break;
            if (len + (size_t)n > cap) {
                while (len + (size_t)n > cap) cap *= 2;
                buf = (uint8_t *)realloc(buf, cap);
            }
            memcpy(buf + len, chunk, (size_t)n);
            len += (size_t)n;
        }
        *out = buf; *outLen = len;
    }
    sceHttpDeleteRequest(req);
    sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    return 0;
fail:
    sceHttpDeleteRequest(req);
    sceHttpDeleteConnection(conn);
    sceHttpDeleteTemplate(tpl);
    return -4;
}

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

static void parse_manifest(const char *json) {
    const char *p = json;
    g_modCount = 0;
    while ((p = strstr(p, "\"id\"")) != NULL && g_modCount < MAX_MODS) {
        ModEntry *m = &g_mods[g_modCount];
        if (json_str(p, "id", m->id, sizeof(m->id)) < 0) break;
        if (json_str(p, "name", m->name, sizeof(m->name)) < 0) break;
        if (json_str(p, "title_id", m->title_id, sizeof(m->title_id)) < 0) break;
        if (json_str(p, "file", m->file, sizeof(m->file)) < 0) break;
        if (json_str(p, "target_dir", m->target_dir, sizeof(m->target_dir)) < 0) break;
        if (json_num(p, "size", &m->size) < 0) break;
        g_modCount++;
        p += 4;
    }
}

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

// Init zlib ditunda sampai instalasi (startup tidak boleh crash di sini).
static int g_zlibReady = 0;
static int ensure_zlib(void) {
    if (g_zlibReady) return 0;
    int32_t rc1 = sceSysmoduleLoadModule(ORBIS_SYSMODULE_ZLIB);
    flog("LoadModule ZLIB rc=%d", rc1);
    int32_t rc2 = sceZlibInitialize(NULL, 0);
    flog("sceZlibInitialize rc=%d", rc2);
    if (rc2 < 0) return rc2;
    g_zlibReady = 1;
    return 0;
}

static int unzip_to(const uint8_t *zip, size_t zipLen, const char *destDir) {
    if (ensure_zlib() < 0) return -90;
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
        flog("unzip %s method=%d csize=%u usize=%u", fname, (int)method, csize, usize);
        FILE *f = fopen(outpath, "wb");
        if (!f) return -100 - files;
        if (method == 0) {
            fwrite(data, 1, csize, f);
        } else if (method == 8) {
            uint8_t *buf = (uint8_t *)malloc(usize ? usize : 1);
            uint64_t id = 0;
            int32_t r = sceZlibInflate((void *)data, csize, buf, usize, &id);
            if (r == 0 && id) {
                uint32_t maxwait = 0xFFFFFFFFu;
                sceZlibWaitForDone(&id, &maxwait);
                uint32_t destlen = 0; int32_t result = 0;
                sceZlibGetResult(id, &destlen, &result);
                if (result == 0) fwrite(buf, 1, destlen, f);
            }
            free(buf);
        }
        fclose(f);
        files++;
        off += 30 + fnlen + extralen + csize;
    }
    return files;
}

static int install_mod(int idx) {
    ModEntry *m = &g_mods[idx];
    char url[1024];
    snprintf(url, sizeof(url), "%s%s", ZIP_BASE_URL, m->file);
    snprintf(g_status, sizeof(g_status), "Mengunduh %s ...", m->name);
    uint8_t *zip = NULL;
    size_t zlen = 0;
    flog("install_mod[%d] downloading %s", idx, url);
    if (http_get_mem(url, &zip, &zlen) != 0) {
        flog("install_mod[%d] download FAIL", idx);
        snprintf(g_status, sizeof(g_status), "Gagal unduh. Cek internet.");
        return -1;
    }
    flog("install_mod[%d] downloaded %zu bytes", idx, zlen);
    if (m->size && zlen != m->size) {
        snprintf(g_status, sizeof(g_status), "Ukuran tidak cocok (%zu vs %llu)", zlen, (unsigned long long)m->size);
        free(zip);
        return -2;
    }
    snprintf(g_status, sizeof(g_status), "Menginstall ke AFR/%s ...", m->target_dir);
    char dest[512];
    snprintf(dest, sizeof(dest), "%s/%s", AFR_BASE, m->target_dir);
    make_dirs_for(dest);
    int n = unzip_to(zip, zlen, AFR_BASE);
    free(zip);
    if (n < 0) {
        snprintf(g_status, sizeof(g_status), "Gagal ekstrak (file ke-%d)", -n);
        return -3;
    }
    snprintf(g_status, sizeof(g_status), "Selesai: %d file terinstall. Restart game-nya total.", n);
    return 0;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir("/data/GAR113", 0777);
    flog("GAR113 Mod Installer start");

    Scene2D *scene = new Scene2D(1920, 1080, 4);
    if (!scene->Init(0xC000000, 2)) {
        flog("FAIL scene Init");
        return 1;
    }
    flog("scene Init OK videoUserId=%d videoHandle=%d", scene->GetVideoUserId(), scene->GetVideoHandle());
    Color bg = {16, 16, 24};
    Color fg = {255, 255, 255};
    Color hi = {255, 200, 40};
    Color bar = {200, 30, 30}; // bar merah di header: bukti visual flip tampil

    // Font yang tersedia di PKG ini (assets bawaan template)
    FT_Face fontBig = NULL, fontSmall = NULL;
    bool fbOk = scene->InitFont(&fontBig, "/app0/assets/fonts/Gontserrat-Regular.ttf", 64);
    bool fsOk = scene->InitFont(&fontSmall, "/app0/assets/fonts/Gontserrat-Regular.ttf", 40);
    flog("InitFont big=%d small=%d", (int)fbOk, (int)fsOk);
    if (!fontSmall) fontSmall = fontBig;
    if (!fontBig) fontBig = fontSmall;

    // Pad
    int32_t userID = 0;
    OrbisUserServiceInitializeParams uparam;
    memset(&uparam, 0, sizeof(uparam));
    uparam.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    int32_t usRc = sceUserServiceInitialize(&uparam);
    int32_t guRc = sceUserServiceGetInitialUser(&userID);
    flog("userservice initRc=%d getInitialUserRc=%d userID=%d", usRc, guRc, userID);
    int32_t padInitRc = scePadInit();
    int32_t pad = scePadOpen(userID, 0, 0, NULL);
    flog("pad initRc=%d userID=%d handle=%d", padInitRc, userID, pad);

    // Tampilkan UI segera (menimpa splash PIC1) sebelum download manifest.
    {
        for (int pre = 0; pre < 3; pre++) {
            scene->FrameBufferFill(bg);
            scene->DrawRectangle(0, 0, 1920, 140, bar);
            scene->DrawText((char *)"GAR113 MOD INSTALLER", fontBig, 80, 40, bar, fg);
            scene->DrawText((char *)"Memuat manifest...", fontSmall, 80, 300, bg, fg);
            int32_t src_ = scene->SubmitFlip(pre);
            int32_t wrc_ = scene->FrameWait(pre);
            flog("preflip %d submitRc=%d waitRc=%d flipNum=%lld flipArg=%lld pending=%d curBuf=%d",
                 pre, src_, wrc_, (long long)scene->GetLastFlipNum(), (long long)scene->GetLastFlipArg(),
                 scene->GetLastFlipPending(), scene->GetLastCurrentBuffer());
            scene->FrameBufferSwap();
        }
    }

    // Jaringan + manifest
    mkdir(TMP_DIR, 0777);
    if (!http_init()) {
        flog("FAIL http_init");
        snprintf(g_status, sizeof(g_status), "Gagal init jaringan (cek internet)");
    } else {
        flog("http_init OK");
        uint8_t *json = NULL;
        size_t jlen = 0;
        if (http_get_mem(MANIFEST_URL, &json, &jlen) == 0) {
            char *js = (char *)malloc(jlen + 1);
            memcpy(js, json, jlen); js[jlen] = 0;
            parse_manifest(js);
            flog("manifest downloaded %zu bytes, mods=%d", jlen, g_modCount);
            free(js); free(json);
            snprintf(g_status, sizeof(g_status), "%d mod tersedia - atas/bawah pilih, X pasang, O keluar", g_modCount);
            // Zlib init ditunda ke saat instalasi (ensure_zlib) — crash di sini membuat UI tidak sempat tampil.
            flog("manifest OK, zlib init ditunda ke install time");
        } else {
            flog("FAIL manifest download");
            snprintf(g_status, sizeof(g_status), "Gagal unduh manifest (cek internet)");
        }
    }

    flog("entering main loop, mods=%d", g_modCount);
    int sel = 0;
    uint32_t prevButtons = 0;
    int frameID = 0;
    for (;;) {
        OrbisPadData padData;
        memset(&padData, 0, sizeof(padData));
        if (pad >= 0) scePadReadState(pad, &padData);
        uint32_t pressed = padData.buttons & ~prevButtons;
        prevButtons = padData.buttons;

        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) break;
        if (g_modCount > 0) {
            if (pressed & ORBIS_PAD_BUTTON_UP) sel = (sel + g_modCount - 1) % g_modCount;
            if (pressed & ORBIS_PAD_BUTTON_DOWN) sel = (sel + 1) % g_modCount;
            if (pressed & ORBIS_PAD_BUTTON_CROSS) {
                install_mod(sel);
            }
        }

        if (frameID <= 10) flog("frame%d: pad buttons=%08x", frameID, padData.buttons);
        scene->FrameBufferFill(bg);
        scene->DrawRectangle(0, 0, 1920, 140, bar);
        if (frameID <= 10) flog("frame%d: fill OK", frameID);
        scene->DrawText((char *)"GAR113 MOD INSTALLER", fontBig, 80, 40, bar, fg);
        int y = 220;
        if (g_modCount == 0) {
            scene->DrawText((char *)"Tidak ada mod.", fontSmall, 80, y, bg, fg);
        }
        for (int i = 0; i < g_modCount; i++) {
            Color col = (i == sel) ? hi : fg;
            char line[256];
            snprintf(line, sizeof(line), "%s  [%s]", g_mods[i].name, g_mods[i].title_id);
            scene->DrawText(line, fontSmall, 80, y, bg, col);
            y += 56;
        }
        scene->DrawText(g_status, fontSmall, 80, 980, bg, fg);
        if (frameID <= 10) flog("frame%d: draw OK", frameID);

        int32_t submitRc = scene->SubmitFlip(frameID);
        int32_t waitRc = scene->FrameWait(frameID);
        if (frameID <= 10) flog("frame%d: submitRc=%d waitRc=%d flipNum=%lld flipArg=%lld pending=%d curBuf=%d",
                               frameID, submitRc, waitRc, (long long)scene->GetLastFlipNum(), (long long)scene->GetLastFlipArg(),
                               scene->GetLastFlipPending(), scene->GetLastCurrentBuffer());
        scene->FrameBufferSwap();
        if (frameID == 0) flog("first frame drawn OK");
        if (frameID > 0 && frameID % 300 == 0) flog("still running frame %d", frameID);
        frameID++;
    }
    return 0;
}
