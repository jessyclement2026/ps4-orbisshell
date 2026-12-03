#include <sys/mman.h>
#include <sys/stat.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "ps4_sys.h"
#include "fs_cmd.h"
#include "web_ui.h"

#define PORT 8080

/* PS4 native package installer via libSceBgft.sprx + libSceAppInstUtil */
struct bgft_init_params {
    void *heap;
    size_t heapSize;
};

struct bgft_download_param {
    int user_id;
    int entitlement_type;
    const char *id;
    const char *content_url;
    const char *content_ex_url;
    const char *content_name;
    const char *icon_path;
    const char *sku_id;
    int option;
    const char *playgo_scenario_id;
    const char *release_date;
    const char *package_type;
    const char *package_sub_type;
    unsigned long package_size;
};

struct bgft_download_param_ex {
    struct bgft_download_param param;
    unsigned int slot;
};

extern int sceKernelLoadStartModule(const char *moduleFileName, size_t args, const void *argp, uint32_t flags, void *opt, int *pRes);
extern int sceKernelDlsym(int handle, const char *symbol, void **addrp);
extern int sceAppInstUtilInitialize(void);
extern int sceAppInstUtilGetTitleIdFromPkg(const char *pkgPath, char *titleId, int *isApp);

static int (*fn_BgftIntInit)(struct bgft_init_params *params) = NULL;
static int (*fn_BgftIntRegisterTaskByStorageEx)(struct bgft_download_param_ex *params, int *task_id) = NULL;
static int (*fn_BgftIntStartTask)(int task_id) = NULL;
static int bgft_ready = 0;

typedef struct {
    char pkg_path[512];
    char err[256];
    int ok;
} install_job_t;

static void *install_worker(void *arg) {
    install_job_t *job = (install_job_t *)arg;
    job->ok = 0;

    if (!bgft_ready) {
        sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
        sceAppInstUtilInitialize();

        int bgft_mod = sceKernelLoadStartModule("/system/common/lib/libSceBgft.sprx", 0, NULL, 0, NULL, NULL);
        if (bgft_mod < 0) {
            snprintf(job->err, sizeof(job->err), "Failed to load libSceBgft (0x%08X)", bgft_mod);
            return NULL;
        }
        sceKernelDlsym(bgft_mod, "10000000000", (void **)&fn_BgftIntInit);
        if (!fn_BgftIntInit) sceKernelDlsym(bgft_mod, "v4265465465", (void **)&fn_BgftIntInit);
        sceKernelDlsym(bgft_mod, "sceBgftServiceIntInit", (void **)&fn_BgftIntInit);
        sceKernelDlsym(bgft_mod, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", (void **)&fn_BgftIntRegisterTaskByStorageEx);
        sceKernelDlsym(bgft_mod, "sceBgftServiceIntDownloadStartTask", (void **)&fn_BgftIntStartTask);
        if (!fn_BgftIntInit) sceKernelDlsym(bgft_mod, "50000000000", (void **)&fn_BgftIntInit);
        if (!fn_BgftIntInit) sceKernelDlsym(bgft_mod, "e+8+8+8+8+8+", (void **)&fn_BgftIntInit);

        if (!fn_BgftIntRegisterTaskByStorageEx || !fn_BgftIntStartTask) {
            snprintf(job->err, sizeof(job->err), "BGFT symbols unavailable (use GoldHEN Package Installer)");
            return NULL;
        }
        if (fn_BgftIntInit) {
            void *bgft_heap = mmap(NULL, 1024 * 1024, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (bgft_heap == MAP_FAILED) {
                snprintf(job->err, sizeof(job->err), "BGFT heap mmap failed");
                return NULL;
            }
            struct bgft_init_params ip = { .heap = bgft_heap, .heapSize = 1024 * 1024 };
            fn_BgftIntInit(&ip);
        }
        bgft_ready = 1;
    }

    char real_path[600];
    if (!strncmp(job->pkg_path, "/data/", 6)) {
        snprintf(real_path, sizeof(real_path), "/user%s", job->pkg_path);
    } else {
        snprintf(real_path, sizeof(real_path), "%s", job->pkg_path);
    }

    struct stat st;
    if (stat(real_path, &st) != 0) {
        snprintf(job->err, sizeof(job->err), "File not found: %s", real_path);
        return NULL;
    }

    char title_id[16] = {0};
    int is_app = 0;
    if (sceAppInstUtilGetTitleIdFromPkg(real_path, title_id, &is_app) != 0) {
        snprintf(job->err, sizeof(job->err), "Invalid PKG header");
        return NULL;
    }

    char content_id[48] = {0};
    FILE *fp = fopen(real_path, "rb");
    if (fp) {
        if (fseek(fp, 0x40, SEEK_SET) == 0) {
            fread(content_id, 1, 36, fp);
        }
        fclose(fp);
    }
    if (!content_id[0]) snprintf(content_id, sizeof(content_id), "IV0000-%s_00-0000000000000000", title_id);

    const char *fname = strrchr(real_path, '/');
    fname = fname ? fname + 1 : real_path;

    struct bgft_download_param_ex task = {
        .param = {
            .user_id = 0x10000000,
            .entitlement_type = 5,
            .id = content_id,
            .content_url = real_path,
            .content_ex_url = "",
            .content_name = fname,
            .icon_path = "",
            .sku_id = "",
            .option = 0,
            .playgo_scenario_id = "",
            .release_date = "",
            .package_type = "",
            .package_sub_type = "",
            .package_size = (unsigned long)st.st_size
        },
        .slot = 0
    };

    int task_id = -1;
    int reg_ret = fn_BgftIntRegisterTaskByStorageEx(&task, &task_id);
    if (reg_ret != 0) {
        snprintf(job->err, sizeof(job->err), "BGFT register failed (0x%08X)", reg_ret);
        return NULL;
    }

    int start_ret = fn_BgftIntStartTask(task_id);
    if (start_ret != 0) {
        snprintf(job->err, sizeof(job->err), "BGFT start failed (0x%08X)", start_ret);
        return NULL;
    }

    job->ok = 1;
    return NULL;
}

static int ps4_install_pkg(const char *pkg_path, char *err, size_t err_size) {
    install_job_t *job = mmap(NULL, sizeof(install_job_t), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (job == MAP_FAILED) {
        snprintf(err, err_size, "mmap failed");
        return 0;
    }
    snprintf(job->pkg_path, sizeof(job->pkg_path), "%s", pkg_path);

    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);

    if (pthread_create(&tid, &attr, install_worker, job) == 0) {
        pthread_join(tid, NULL);
    } else {
        install_worker(job);
    }
    pthread_attr_destroy(&attr);

    int ok = job->ok;
    if (!ok) snprintf(err, err_size, "%s", job->err);
    munmap(job, sizeof(install_job_t));
    return ok;
}

int main(void) {
    ps4_net_init();

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(PORT);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(srv, 8) < 0) {
        ps4_notify("OrbisShell: port 8080 bind failed");
        return 1;
    }

    char ip[INET_ADDRSTRLEN];
    ps4_get_ip(ip, sizeof(ip));

    char msg[64];
    snprintf(msg, sizeof(msg), "OrbisShell: http://%s:8080", ip);
    ps4_notify(msg);

    char *out_buf = mmap(NULL, 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    while (1) {
        int c = accept(srv, NULL, NULL);
        if (c < 0) break;

        char req[4096] = {0};
        size_t total = 0;
        char *hdr_end = NULL;
        while (total < sizeof(req) - 1) {
            ssize_t n = recv(c, req + total, sizeof(req) - 1 - total, 0);
            if (n <= 0) break;
            total += (size_t)n;
            req[total] = '\0';
            hdr_end = strstr(req, "\r\n\r\n");
            if (hdr_end) break;
        }

        if (total > 0) {
            if (!strncmp(req, "POST /upload?p=", 15) && hdr_end) {
                char *url_end = strstr(req + 15, " HTTP/");
                if (url_end) *url_end = '\0';
                char path[512];
                url_decode(path, req + 15, sizeof(path));

                long content_len = 0;
                char *cl = strstr(url_end ? url_end + 1 : req + 15, "Content-Length:");
                if (!cl) cl = strstr(url_end ? url_end + 1 : req + 15, "content-length:");
                if (cl) content_len = atol(cl + 15);

                char *body_start = hdr_end + 4;
                size_t init_len = total - (size_t)(body_start - req);
                http_recv_upload(c, path, body_start, init_len, content_len);
            } else if (!strncmp(req, "GET /install?file=", 18) || !strncmp(req, "POST /install?file=", 19)) {
                char *q = strstr(req, "file=") + 5;
                char *end = strstr(q, " HTTP/");
                if (end) *end = '\0';
                char full[512], err_msg[256] = {0};
                url_decode(full, q, sizeof(full));
                if (!full[0] || strstr(full, "..")) {
                    const char *bad = "{\"error\":\"Invalid package path\"}";
                    http_send_text(c, "application/json; charset=utf-8", bad, strlen(bad));
                } else {
                    ps4_notify("Starting PKG installation...");
                    if (ps4_install_pkg(full, err_msg, sizeof(err_msg))) {
                        const char *ok = "{\"status\":\"installing\"}";
                        ps4_notify("PKG queued for install!");
                        http_send_text(c, "application/json; charset=utf-8", ok, strlen(ok));
                    } else {
                        char err_json[384];
                        snprintf(err_json, sizeof(err_json), "{\"error\":\"%s\"}", err_msg);
                        http_send_text(c, "application/json; charset=utf-8", err_json, strlen(err_json));
                    }
                }
            } else if (!strncmp(req, "GET /cmd?q=", 11)) {
                char *end = strstr(req + 11, " HTTP/");
                if (end) *end = '\0';
                char cmd[512];
                url_decode(cmd, req + 11, sizeof(cmd));
                memset(out_buf, 0, 0x10000);

                if (!strcmp(cmd, "install")) {
                    snprintf(out_buf, 0x10000, "usage: install <path-to-file.pkg>\n");
                } else if (!strncmp(cmd, "install ", 8)) {
                    char *p = cmd + 8;
                    while (*p == ' ') p++;
                    size_t plen = strlen(p);
                    if (plen >= 2 && ((p[0] == '"' && p[plen - 1] == '"') || (p[0] == '\'' && p[plen - 1] == '\''))) {
                        p[plen - 1] = '\0';
                        p++;
                    }
                    char err_msg[256] = {0};
                    ps4_notify("Starting PKG installation...");
                    if (ps4_install_pkg(p, err_msg, sizeof(err_msg))) {
                        ps4_notify("PKG queued for install!");
                        snprintf(out_buf, 0x10000, "Queued %s for installation (check PS4 Notifications)\n", p);
                    } else {
                        snprintf(out_buf, 0x10000, "Install error: %s\n", err_msg);
                    }
                } else {
                    run_shell_cmd(cmd, out_buf, 0x10000);
                }

                http_send_text(c, "text/plain; charset=utf-8", out_buf, strlen(out_buf));
                if (!strcmp(cmd, "exit")) {
                    ps4_notify("OrbisShell stopped.");
                    close(c);
                    break;
                }
                if (!strcmp(cmd, "reboot")) {
                    close(c);
                    ps4_reboot();
                    break;
                }
            } else if (!strncmp(req, "GET /dl?p=", 10)) {
                char *end = strstr(req + 10, " HTTP/");
                if (end) *end = '\0';
                char path[512];
                url_decode(path, req + 10, sizeof(path));
                http_send_file(c, path);
            } else {
                http_send_text(c, "text/html; charset=utf-8", web_index_html, web_index_html_len);
            }
        }
        close(c);
    }

    munmap(out_buf, 0x10000);
    close(srv);
    return 0;
}
