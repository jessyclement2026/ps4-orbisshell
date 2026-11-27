#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "ps4_sys.h"
#include "fs_cmd.h"
#include "web_ui.h"

#define PORT 8080

int main(void) {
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
            } else if (!strncmp(req, "GET /cmd?q=", 11)) {
                char *end = strstr(req + 11, " HTTP/");
                if (end) *end = '\0';
                char cmd[512];
                url_decode(cmd, req + 11, sizeof(cmd));
                memset(out_buf, 0, 0x10000);
                run_shell_cmd(cmd, out_buf, 0x10000);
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
