#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include "fs_cmd.h"
#include "ps4_sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/mount.h>
#include <sys/user.h>

static char cwd[512] = "/";

static void resolve_path(const char *in, char *out, size_t max) {
    while (*in == ' ') in++;
    if (!*in || !strcmp(in, ".")) {
        snprintf(out, max, "%s", cwd);
        return;
    }
    if (!strcmp(in, "..")) {
        snprintf(out, max, "%s", cwd);
        char *slash = strrchr(out, '/');
        if (slash && slash != out) *slash = '\0';
        else strcpy(out, "/");
        return;
    }
    if (in[0] == '/') {
        snprintf(out, max, "%s", in);
    } else if (!strcmp(cwd, "/")) {
        snprintf(out, max, "/%s", in);
    } else {
        snprintf(out, max, "%s/%s", cwd, in);
    }
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') out[--len] = '\0';
}

void url_decode(char *dst, const char *src, size_t max) {
    size_t i = 0;
    while (*src && i + 1 < max) {
        if (*src == '+') { dst[i++] = ' '; src++; }
        else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = {src[1], src[2], 0};
            dst[i++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

void http_send_text(int sock, const char *ctype, const void *body, size_t len) {
    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store, no-cache, must-revalidate\r\n"
        "Connection: close\r\n\r\n", ctype, len);
    send(sock, hdr, (size_t)n, 0);
    const char *p = (const char *)body;
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(sock, p + off, len - off, 0);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

void http_send_file(int sock, const char *raw_path) {
    char path[512];
    resolve_path(raw_path, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) {
        const char *err = "File not found\n";
        http_send_text(sock, "text/plain", err, strlen(err));
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) sz = 0;

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;

    char hdr[512];
    int n = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n"
        "Content-Length: %ld\r\n"
        "Connection: close\r\n\r\n", base, sz);
    send(sock, hdr, (size_t)n, 0);

    char chunk[8192];
    size_t r;
    while ((r = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        size_t off = 0;
        while (off < r) {
            ssize_t w = send(sock, chunk + off, r - off, 0);
            if (w <= 0) { fclose(f); return; }
            off += (size_t)w;
        }
    }
    fclose(f);
}

static void find_rec(const char *dir, int depth, char *out, size_t *pos, size_t max) {
    if (depth > 4 || *pos + 300 >= max) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) && *pos + 300 < max) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char full[512];
        if (!strcmp(dir, "/")) snprintf(full, sizeof(full), "/%s", de->d_name);
        else snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        *pos += (size_t)snprintf(out + *pos, max - *pos, "%s\n", full);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            find_rec(full, depth + 1, out, pos, max);
        }
    }
    closedir(d);
}

static int send_to_local_binloader(const char *path, int port, long *sent_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { fclose(f); return -2; }

    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(s);
        fclose(f);
        return -3;
    }

    char buf[16384];
    size_t r;
    long total = 0;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) {
        size_t off = 0;
        while (off < r) {
            ssize_t w = send(s, buf + off, r - off, 0);
            if (w <= 0) { close(s); fclose(f); return -4; }
            off += (size_t)w;
            total += (long)w;
        }
    }
    close(s);
    fclose(f);
    if (sent_out) *sent_out = total;
    return 0;
}

static void fmt_size(long bytes, char *buf, size_t max) {
    if (bytes >= 1073741824L) {
        long whole = bytes / 1073741824L;
        long dec = ((bytes % 1073741824L) * 100) / 1073741824L;
        snprintf(buf, max, "%ld.%02ld GB", whole, dec);
    } else if (bytes >= 1048576L) {
        long whole = bytes / 1048576L;
        long dec = ((bytes % 1048576L) * 100) / 1048576L;
        snprintf(buf, max, "%ld.%02ld MB", whole, dec);
    } else if (bytes >= 1024L) {
        long whole = bytes / 1024L;
        long dec = ((bytes % 1024L) * 10) / 1024L;
        snprintf(buf, max, "%ld.%ld KB", whole, dec);
    } else {
        snprintf(buf, max, "%ld B", bytes);
    }
}

static int rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) < 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (!d) return -1;
        struct dirent *de;
        while ((de = readdir(d))) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char sub[600];
            snprintf(sub, sizeof(sub), "%s/%s", !strcmp(path, "/") ? "" : path, de->d_name);
            if (rm_rf(sub) < 0) { closedir(d); return -1; }
        }
        closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

void run_shell_cmd(const char *raw_cmd, char *out, size_t max) {
    while (*raw_cmd == ' ') raw_cmd++;
    size_t pos = 0;
    char p1[512], p2[512];

    if (!strcmp(raw_cmd, "help") || !strcmp(raw_cmd, "?")) {
        snprintf(out, max,
            "=== OrbisShell Command Reference ===\n"
            "Navigation & Files:\n"
            "  pwd                    Print current working directory\n"
            "  cd <dir>               Change directory (supports .. and relative paths)\n"
            "  ls [dir]               List directory contents with size & permissions\n"
            "  cat <file>             Print full file contents\n"
            "  orbispad <file>        Create or edit file (Ctrl+S save, Ctrl+X exit; alias: orb)\n"
            "  head <file>            Print first 20 lines of file\n"
            "  tail <file>            Print last 20 lines of file\n"
            "  cp <src> <dst>         Copy file\n"
            "  mv <src> <dst>         Move or rename file/directory\n"
            "  rm <file>              Delete file\n"
            "  mkdir <dir>            Create directory\n"
            "  rmdir <dir>            Remove empty directory\n"
            "  touch <file>           Create empty file or update timestamp\n"
            "  chmod <octal> <file>   Change permissions (e.g. chmod 777 /data/test)\n"
            "  find [dir]             Recursively list files (up to 4 levels)\n"
            "  grep <text> <file>     Search lines matching text in file\n"
            "  hexdump <file>         Hex + ASCII dump of first 512 bytes\n"
            "  df                     Show filesystem storage usage\n"
            "  echo <text>            Print text\n\n"
            "Processes & System:\n"
            "  ps                     List all running PS4 processes (PID, PPID, NAME)\n"
            "  kill <pid>             Kill process by PID (SIGKILL)\n"
            "  killall <name>         Kill all processes matching name\n"
            "  uname                  Show OrbisOS kernel & architecture info\n"
            "  uptime                 Show system uptime\n"
            "  whoami                 Show current process user & UID/GID\n\n"
            "PS4 Hardware & Power:\n"
            "  temp                   Read APU temperature (C)\n"
            "  fan <50-85>            Set target fan threshold temperature (C)\n"
            "  run <file.elf|bin>     Launch PS4 payload via local BinLoader (9090/9020)\n"
            "  install <file.pkg>     Queue PS4 PKG file for native installation\n"
            "  notify <message>       Send on-screen PS4 notification popup\n"
            "  clear                  Clear terminal screen (or press Ctrl+L)\n"
            "  exit                   Stop OrbisShell payload cleanly\n"
            "  reboot                 Reboot PS4 console\n");
    } else if (!strcmp(raw_cmd, "pwd")) {
        snprintf(out, max, "%s\n", cwd);
    } else if (!strncmp(raw_cmd, "cd", 2) && (raw_cmd[2] == '\0' || raw_cmd[2] == ' ')) {
        const char *arg = (raw_cmd[2] == ' ') ? raw_cmd + 3 : "/";
        resolve_path(arg, p1, sizeof(p1));
        DIR *d = opendir(p1);
        if (d) {
            closedir(d);
            snprintf(cwd, sizeof(cwd), "%s", p1);
            snprintf(out, max, "%s\n", cwd);
        } else {
            snprintf(out, max, "cd: cannot open %s\n", p1);
        }
    } else if (!strncmp(raw_cmd, "ls", 2) && (raw_cmd[2] == '\0' || raw_cmd[2] == ' ')) {
        const char *arg = (raw_cmd[2] == ' ') ? raw_cmd + 3 : "";
        while (*arg == ' ') arg++;
        resolve_path(arg, p1, sizeof(p1));

        if (!strcmp(p1, "/")) {
            const char *roots[] = {
                "app0", "data", "dev", "mnt", "preinst", "preinst2",
                "system", "system_data", "system_ex", "temp", "update", "user"
            };
            int count = (int)(sizeof(roots) / sizeof(roots[0]));
            for (int i = 0; i < count && pos + 128 < max; i++) {
                pos += (size_t)snprintf(out + pos, max - pos, "drwxr-xr-x  0:0         0 B  %s\n", roots[i]);
            }
            return;
        }

        DIR *d = opendir(p1);
        if (!d) {
            snprintf(out, max, "ls: cannot open %s: %s\n", p1, strerror(errno));
            return;
        }
        struct dirent *de;
        while ((de = readdir(d)) && pos + 360 < max) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            char full[600];
            struct stat st;
            snprintf(full, sizeof(full), "%s/%s", p1, de->d_name);
            if (lstat(full, &st) == 0) {
                char perms[11];
                mode_t m = st.st_mode;
                perms[0] = S_ISDIR(m) ? 'd' : '-';
                perms[1] = (m & S_IRUSR) ? 'r' : '-';
                perms[2] = (m & S_IWUSR) ? 'w' : '-';
                perms[3] = (m & S_IXUSR) ? 'x' : '-';
                perms[4] = (m & S_IRGRP) ? 'r' : '-';
                perms[5] = (m & S_IWGRP) ? 'w' : '-';
                perms[6] = (m & S_IXGRP) ? 'x' : '-';
                perms[7] = (m & S_IROTH) ? 'r' : '-';
                perms[8] = (m & S_IWOTH) ? 'w' : '-';
                perms[9] = (m & S_IXOTH) ? 'x' : '-';
                perms[10] = '\0';
                char szbuf[24];
                fmt_size((long)st.st_size, szbuf, sizeof(szbuf));
                pos += (size_t)snprintf(out + pos, max - pos, "%s  %u:%u  %10s  %s\n",
                    perms, (unsigned)st.st_uid, (unsigned)st.st_gid, szbuf, de->d_name);
            } else {
                int is_dir = (de->d_type == DT_DIR);
                pos += (size_t)snprintf(out + pos, max - pos, "%crwxr-xr-x  0:0           -  %s\n",
                    is_dir ? 'd' : '-', de->d_name);
            }
        }
        closedir(d);
    } else if (!strncmp(raw_cmd, "cat ", 4)) {
        resolve_path(raw_cmd + 4, p1, sizeof(p1));
        FILE *f = fopen(p1, "rb");
        if (!f) { snprintf(out, max, "cat: cannot read %s\n", p1); return; }
        size_t r = fread(out, 1, max - 1, f);
        out[r] = '\0';
        fclose(f);
    } else if (!strncmp(raw_cmd, "head ", 5)) {
        resolve_path(raw_cmd + 5, p1, sizeof(p1));
        FILE *f = fopen(p1, "r");
        if (!f) { snprintf(out, max, "head: cannot read %s\n", p1); return; }
        char line[512];
        int lines = 0;
        while (lines < 20 && fgets(line, sizeof(line), f) && pos + sizeof(line) < max) {
            pos += (size_t)snprintf(out + pos, max - pos, "%s", line);
            lines++;
        }
        fclose(f);
    } else if (!strncmp(raw_cmd, "tail ", 5)) {
        resolve_path(raw_cmd + 5, p1, sizeof(p1));
        FILE *f = fopen(p1, "rb");
        if (!f) { snprintf(out, max, "tail: cannot read %s\n", p1); return; }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        long start = sz > 4096 ? sz - 4096 : 0;
        fseek(f, start, SEEK_SET);
        size_t r = fread(out, 1, max - 1, f);
        out[r] = '\0';
        fclose(f);
    } else if (!strncmp(raw_cmd, "cp ", 3)) {
        char a[256], b[256];
        if (sscanf(raw_cmd + 3, "%255s %255s", a, b) != 2) { snprintf(out, max, "Usage: cp <src> <dst>\n"); return; }
        resolve_path(a, p1, sizeof(p1));
        resolve_path(b, p2, sizeof(p2));
        FILE *in = fopen(p1, "rb");
        if (!in) { snprintf(out, max, "cp: cannot open %s\n", p1); return; }
        FILE *fo = fopen(p2, "wb");
        if (!fo) { fclose(in); snprintf(out, max, "cp: cannot create %s\n", p2); return; }
        char buf[8192];
        size_t r, tot = 0;
        while ((r = fread(buf, 1, sizeof(buf), in)) > 0) { fwrite(buf, 1, r, fo); tot += r; }
        fclose(in); fclose(fo);
        snprintf(out, max, "Copied %zu bytes -> %s\n", tot, p2);
    } else if (!strncmp(raw_cmd, "mv ", 3)) {
        char a[256], b[256];
        if (sscanf(raw_cmd + 3, "%255s %255s", a, b) != 2) { snprintf(out, max, "Usage: mv <src> <dst>\n"); return; }
        resolve_path(a, p1, sizeof(p1));
        resolve_path(b, p2, sizeof(p2));
        snprintf(out, max, rename(p1, p2) == 0 ? "Moved %s -> %s\n" : "mv: failed\n", p1, p2);
    } else if (!strcmp(raw_cmd, "rm") || !strncmp(raw_cmd, "rm ", 3)) {
        const char *arg = (raw_cmd[2] == ' ') ? raw_cmd + 3 : "";
        int rec = 0;
        while (*arg) {
            while (*arg == ' ') arg++;
            if (*arg != '-') break;
            arg++;
            if (!*arg || *arg == ' ') {
                snprintf(out, max, "rm: invalid option '-'\n");
                return;
            }
            while (*arg && *arg != ' ') {
                if (*arg == 'r' || *arg == 'R') rec = 1;
                else if (*arg == 'f') {}
                else {
                    snprintf(out, max, "rm: invalid option -- '%c'\n", *arg);
                    return;
                }
                arg++;
            }
        }
        while (*arg == ' ') arg++;
        if (!*arg) {
            snprintf(out, max, "rm: missing operand\n");
            return;
        }
        resolve_path(arg, p1, sizeof(p1));
        size_t plen = strlen(p1);
        if (plen >= 2 && p1[plen - 1] == '*' && p1[plen - 2] == '/') {
            p1[plen - 2] = '\0';
            if (!p1[0]) strcpy(p1, "/");
            if (!strcmp(p1, "/")) {
                snprintf(out, max, "rm: refusing to wipe '/'\n");
                return;
            }
            DIR *d = opendir(p1);
            if (!d) {
                snprintf(out, max, "rm: cannot open '%s': %s\n", p1, strerror(errno));
                return;
            }
            struct dirent *de;
            int removed = 0, skipped_dirs = 0;
            while ((de = readdir(d))) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                char item[600];
                snprintf(item, sizeof(item), "%s/%s", p1, de->d_name);
                struct stat st;
                if (lstat(item, &st) == 0 && S_ISDIR(st.st_mode) && !rec) {
                    skipped_dirs++;
                    continue;
                }
                int rc = rec ? rm_rf(item) : unlink(item);
                if (rc == 0) removed++;
            }
            closedir(d);
            if (skipped_dirs > 0 && removed == 0)
                snprintf(out, max, "rm: cannot remove directories in '%s' without -r/-rf\n", p1);
            else
                snprintf(out, max, "Removed %d item(s) in %s\n", removed, p1);
        } else {
            struct stat st;
            if (lstat(p1, &st) == 0 && S_ISDIR(st.st_mode) && !rec) {
                snprintf(out, max, "rm: cannot remove '%s': Is a directory (use 'rm -rf')\n", p1);
            } else {
                int rc = rec ? rm_rf(p1) : unlink(p1);
                if (rc == 0) snprintf(out, max, "Removed: %s\n", p1);
                else snprintf(out, max, "rm: cannot remove '%s': %s\n", p1, strerror(errno));
            }
        }
    } else if (!strncmp(raw_cmd, "mkdir ", 6)) {
        resolve_path(raw_cmd + 6, p1, sizeof(p1));
        snprintf(out, max, mkdir(p1, 0777) == 0 ? "Created: %s\n" : "mkdir: failed %s\n", p1);
    } else if (!strncmp(raw_cmd, "rmdir ", 6)) {
        resolve_path(raw_cmd + 6, p1, sizeof(p1));
        snprintf(out, max, rmdir(p1) == 0 ? "Removed: %s\n" : "rmdir: failed %s\n", p1);
    } else if (!strncmp(raw_cmd, "touch ", 6)) {
        resolve_path(raw_cmd + 6, p1, sizeof(p1));
        FILE *f = fopen(p1, "ab");
        if (f) { fclose(f); snprintf(out, max, "Touched: %s\n", p1); }
        else snprintf(out, max, "touch: failed %s\n", p1);
    } else if (!strncmp(raw_cmd, "chmod ", 6)) {
        unsigned mode = 0; char a[256];
        if (sscanf(raw_cmd + 6, "%o %255s", &mode, a) != 2) { snprintf(out, max, "Usage: chmod <octal> <file>\n"); return; }
        resolve_path(a, p1, sizeof(p1));
        snprintf(out, max, chmod(p1, (mode_t)mode) == 0 ? "chmod %04o %s\n" : "chmod: failed\n", mode, p1);
    } else if (!strncmp(raw_cmd, "find", 4) && (raw_cmd[4] == '\0' || raw_cmd[4] == ' ')) {
        resolve_path(raw_cmd[4] == ' ' ? raw_cmd + 5 : "", p1, sizeof(p1));
        find_rec(p1, 0, out, &pos, max);
        if (pos == 0) snprintf(out, max, "No entries in %s\n", p1);
    } else if (!strncmp(raw_cmd, "grep ", 5)) {
        char pat[128], a[256];
        if (sscanf(raw_cmd + 5, "%127s %255s", pat, a) != 2) { snprintf(out, max, "Usage: grep <text> <file>\n"); return; }
        resolve_path(a, p1, sizeof(p1));
        FILE *f = fopen(p1, "r");
        if (!f) { snprintf(out, max, "grep: cannot open %s\n", p1); return; }
        char line[512]; int ln = 0;
        while (fgets(line, sizeof(line), f) && pos + sizeof(line) + 16 < max) {
            ln++;
            if (strstr(line, pat)) pos += (size_t)snprintf(out + pos, max - pos, "%d: %s", ln, line);
        }
        fclose(f);
        if (pos == 0) snprintf(out, max, "No matches.\n");
    } else if (!strncmp(raw_cmd, "hexdump ", 8)) {
        resolve_path(raw_cmd + 8, p1, sizeof(p1));
        FILE *f = fopen(p1, "rb");
        if (!f) { snprintf(out, max, "hexdump: cannot open %s\n", p1); return; }
        uint8_t buf[512];
        size_t r = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        for (size_t i = 0; i < r && pos + 80 < max; i += 16) {
            pos += (size_t)snprintf(out + pos, max - pos, "%04zx: ", i);
            for (size_t j = 0; j < 16; j++) {
                if (i + j < r) pos += (size_t)snprintf(out + pos, max - pos, "%02x ", buf[i + j]);
                else pos += (size_t)snprintf(out + pos, max - pos, "   ");
            }
            pos += (size_t)snprintf(out + pos, max - pos, " ");
            for (size_t j = 0; j < 16 && i + j < r; j++) {
                uint8_t c = buf[i + j];
                out[(pos)++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
            out[(pos)++] = '\n';
        }
        out[pos] = '\0';
    } else if (!strcmp(raw_cmd, "df")) {
        const char *pts[] = {"/", "/user", "/data", "/system", "/mnt/usb0", "/mnt/usb1"};
        pos += (size_t)snprintf(out + pos, max - pos, "%-14s %10s %10s\n", "MOUNT", "FREE(MB)", "TOTAL(MB)");
        for (int i = 0; i < 6; i++) {
            struct statfs sf;
            if (statfs(pts[i], &sf) == 0 && sf.f_blocks > 0) {
                uint64_t tot = ((uint64_t)sf.f_blocks * sf.f_bsize) / (1024 * 1024);
                uint64_t fr  = ((uint64_t)sf.f_bfree  * sf.f_bsize) / (1024 * 1024);
                pos += (size_t)snprintf(out + pos, max - pos, "%-14s %10llu %10llu\n",
                    pts[i], (unsigned long long)fr, (unsigned long long)tot);
            }
        }
    } else if (!strncmp(raw_cmd, "echo ", 5)) {
        snprintf(out, max, "%s\n", raw_cmd + 5);
    } else if (!strcmp(raw_cmd, "ps")) {
        int mib[3] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC};
        size_t len = 0;
        if (sysctl(mib, 3, NULL, &len, NULL, 0) < 0 || len == 0) {
            snprintf(out, max, "ps: sysctl failed\n"); return;
        }
        uint8_t *buf = malloc(len);
        if (!buf) { snprintf(out, max, "OOM\n"); return; }
        if (sysctl(mib, 3, buf, &len, NULL, 0) == 0) {
            pos += (size_t)snprintf(out + pos, max - pos, "%-7s %-7s %s\n", "PID", "PPID", "NAME");
            size_t off = 0;
            while (off + sizeof(struct kinfo_proc) <= len && pos + 128 < max) {
                struct kinfo_proc *kp = (struct kinfo_proc *)(buf + off);
                if (kp->ki_structsize <= 0) break;
                pos += (size_t)snprintf(out + pos, max - pos, "%-7d %-7d %s\n",
                                        kp->ki_pid, kp->ki_ppid, kp->ki_comm);
                off += (size_t)kp->ki_structsize;
            }
        }
        free(buf);
    } else if (!strncmp(raw_cmd, "kill ", 5)) {
        int pid = atoi(raw_cmd + 5);
        if (pid <= 0) snprintf(out, max, "Usage: kill <pid>\n");
        else if (kill(pid, SIGKILL) == 0) snprintf(out, max, "Killed PID %d\n", pid);
        else snprintf(out, max, "Failed to kill PID %d\n", pid);
    } else if (!strncmp(raw_cmd, "killall ", 8)) {
        const char *name = raw_cmd + 8;
        while (*name == ' ') name++;
        int mib[3] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC};
        size_t len = 0;
        int killed = 0;
        if (sysctl(mib, 3, NULL, &len, NULL, 0) == 0 && len > 0) {
            uint8_t *buf = malloc(len);
            if (buf && sysctl(mib, 3, buf, &len, NULL, 0) == 0) {
                size_t off = 0;
                while (off + sizeof(struct kinfo_proc) <= len) {
                    struct kinfo_proc *kp = (struct kinfo_proc *)(buf + off);
                    if (kp->ki_structsize <= 0) break;
                    if (strstr(kp->ki_comm, name) && kp->ki_pid != getpid()) {
                        if (kill(kp->ki_pid, SIGKILL) == 0) killed++;
                    }
                    off += (size_t)kp->ki_structsize;
                }
            }
            free(buf);
        }
        snprintf(out, max, "Killed %d process(es) matching '%s'\n", killed, name);
    } else if (!strcmp(raw_cmd, "uname")) {
        char os[64] = "OrbisOS", rel[64] = "unknown", arch[64] = "x86_64";
        size_t l1 = sizeof(os), l2 = sizeof(rel), l3 = sizeof(arch);
        int m1[2] = {CTL_KERN, KERN_OSTYPE}, m2[2] = {CTL_KERN, KERN_OSRELEASE}, m3[2] = {CTL_HW, HW_MACHINE};
        sysctl(m1, 2, os, &l1, NULL, 0);
        sysctl(m2, 2, rel, &l2, NULL, 0);
        sysctl(m3, 2, arch, &l3, NULL, 0);
        snprintf(out, max, "%s %s %s\n", os, rel, arch);
    } else if (!strcmp(raw_cmd, "whoami")) {
        uid_t uid = getuid();
        gid_t gid = getgid();
        snprintf(out, max, "%s (uid=%u, gid=%u)\n", uid == 0 ? "root" : "user", (unsigned)uid, (unsigned)gid);
    } else if (!strcmp(raw_cmd, "uptime")) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        long s = ts.tv_sec;
        snprintf(out, max, "Uptime: %ldh %ldm %lds\n", s / 3600, (s % 3600) / 60, s % 60);
    } else if (!strcmp(raw_cmd, "temp")) {
        int t = ps4_get_temp();
        if (t >= 0) snprintf(out, max, "APU Temp: %d C\n", t);
        else snprintf(out, max, "Temp unavailable\n");
    } else if (!strncmp(raw_cmd, "fan ", 4)) {
        int target = atoi(raw_cmd + 4);
        if (ps4_set_fan(target) == 0) snprintf(out, max, "Fan threshold set to %d C\n", target);
        else snprintf(out, max, "Fan control unavailable\n");
    } else if (!strcmp(raw_cmd, "run") || !strncmp(raw_cmd, "run ", 4)) {
        const char *arg = (raw_cmd[3] == ' ') ? raw_cmd + 4 : "";
        while (*arg == ' ') arg++;
        if (!*arg) {
            snprintf(out, max, "Usage: run <file.elf|file.bin>\n");
            return;
        }
        resolve_path(arg, p1, sizeof(p1));
        struct stat st;
        if (stat(p1, &st) != 0 || S_ISDIR(st.st_mode)) {
            snprintf(out, max, "run: cannot open '%s': %s\n", p1, strerror(errno));
            return;
        }
        long sent = 0;
        int used_port = 9090;
        int rc = send_to_local_binloader(p1, 9090, &sent);
        if (rc == -3) {
            used_port = 9020;
            rc = send_to_local_binloader(p1, 9020, &sent);
        }
        if (rc == 0) {
            snprintf(out, max, "Launched %s (%ld bytes -> 127.0.0.1:%d)\n", p1, sent, used_port);
        } else if (rc == -3) {
            snprintf(out, max, "run: GoldHEN BinLoader is not listening on port 9090 or 9020\nEnable BinLoader Server in GoldHEN Settings first.\n");
        } else {
            snprintf(out, max, "run: failed to stream %s (err=%d)\n", p1, rc);
        }
    } else if (!strncmp(raw_cmd, "notify ", 7)) {
        ps4_notify(raw_cmd + 7);
        snprintf(out, max, "Notification sent.\n");
    } else if (!strcmp(raw_cmd, "exit")) {
        snprintf(out, max, "Stopping OrbisShell...\n");
    } else if (!strcmp(raw_cmd, "reboot")) {
        snprintf(out, max, "Rebooting PS4...\n");
    } else {
        snprintf(out, max, "Unknown command: '%s' (type 'help' for all commands)\n", raw_cmd);
    }
}

static void mkdir_parents(const char *filepath) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", filepath);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
}

void http_recv_upload(int sock, const char *raw_path, const char *initial_body, size_t initial_len, long content_len) {
    char path[512];
    resolve_path(raw_path, path, sizeof(path));
    mkdir_parents(path);

    FILE *f = fopen(path, "wb");
    if (!f) {
        char msg[640];
        snprintf(msg, sizeof(msg), "Upload failed: cannot write %s (%s)\n", path, strerror(errno));
        http_send_text(sock, "text/plain", msg, strlen(msg));
        return;
    }

    long received = 0;
    if (initial_len > 0) {
        fwrite(initial_body, 1, initial_len, f);
        received += (long)initial_len;
    }

    char buf[32768];
    while (received < content_len) {
        long rem = content_len - received;
        size_t to_read = (rem < (long)sizeof(buf)) ? (size_t)rem : sizeof(buf);
        ssize_t r = recv(sock, buf, to_read, 0);
        if (r <= 0) break;
        fwrite(buf, 1, (size_t)r, f);
        received += (long)r;
    }
    fclose(f);

    char resp[640];
    snprintf(resp, sizeof(resp), "Uploaded %ld bytes -> %s\n", received, path);
    http_send_text(sock, "text/plain", resp, strlen(resp));
}
