#pragma once
#include <stddef.h>

void url_decode(char *dst, const char *src, size_t max);
void run_shell_cmd(const char *cmd, char *out, size_t max);
void http_send_text(int sock, const char *ctype, const void *body, size_t len);
void http_send_file(int sock, const char *path);

void http_recv_upload(int sock, const char *raw_path, const char *initial_body, size_t initial_len, long content_len);
