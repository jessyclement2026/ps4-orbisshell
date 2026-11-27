python3 - << 'EOF'
import os

# 1. Update ps4_sys.h
with open("ps4_sys.h", "r", encoding="utf-8") as f:
    h_txt = f.read()

if "ps4_install_pkg" not in h_txt:
    if "#include <stddef.h>" not in h_txt:
        h_txt = h_txt.replace("#pragma once", "#pragma once\n#include <stddef.h>", 1)
    h_txt = h_txt.rstrip() + "\nint  ps4_install_pkg(const char *pkg_path, char *out_title_id, size_t tid_max);\n"
    with open("ps4_sys.h", "w", encoding="utf-8") as f:
        f.write(h_txt)
    print("[OK] Updated ps4_sys.h")

# 2. Update ps4_sys.c
with open("ps4_sys.c", "r", encoding="utf-8") as f:
    c_txt = f.read()

if "ps4_install_pkg" not in c_txt:
    inc_add = ""
    if "<stdio.h>" not in c_txt:
        inc_add += "#include <stdio.h>\n"
    if "<stdint.h>" not in c_txt:
        inc_add += "#include <stdint.h>\n"
    if "<sys/stat.h>" not in c_txt:
        inc_add += "#include <sys/stat.h>\n"
    c_txt = c_txt.replace('#include "ps4_sys.h"', '#include "ps4_sys.h"\n' + inc_add, 1)

    pkg_func = """
int sceKernelLoadStartModule(const char *moduleFileName, size_t args, const void *argp, uint32_t flags, void *opt, int *pRes);

typedef struct {
    const char *uri;
    const char *ex_uri;
    const char *playgo_scenario_id;
    const char *content_id;
    const char *content_name;
    const char *icon_url;
} pkg_info_t;

typedef struct {
    char title_id[16];
    int  is_patch;
    char content_id[48];
} pkg_result_t;

int ps4_install_pkg(const char *pkg_path, char *out_title_id, size_t tid_max) {
    static int app_inst_handle = -1;
    static int (*fn_init)(void) = NULL;
    static int (*fn_install_by_pkg)(pkg_info_t *, pkg_result_t *) = NULL;

    if (app_inst_handle < 0) {
        app_inst_handle = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
        if (app_inst_handle < 0) return app_inst_handle;
    }

    if (!fn_init) {
        sceKernelDlsym(app_inst_handle, "sceAppInstUtilInitialize", (void **)&fn_init);
    }
    if (!fn_install_by_pkg) {
        sceKernelDlsym(app_inst_handle, "sceAppInstUtilInstallByPackage", (void **)&fn_install_by_pkg);
    }
    if (!fn_init || !fn_install_by_pkg) return -1;

    int rc = fn_init();
    if (rc < 0 && (uint32_t)rc != 0x80020001) {
        return rc;
    }

    char final_path[512];
    if (strncmp(pkg_path, "/data/pkg/", 10) == 0) {
        snprintf(final_path, sizeof(final_path), "%s", pkg_path);
    } else {
        mkdir("/data/pkg", 0777);
        const char *base = strrchr(pkg_path, '/');
        base = base ? base + 1 : pkg_path;
        snprintf(final_path, sizeof(final_path), "/data/pkg/%s", base);

        FILE *src = fopen(pkg_path, "rb");
        if (!src) return -2;
        FILE *dst = fopen(final_path, "wb");
        if (!dst) { fclose(src); return -3; }

        char buf[32768];
        size_t r;
        while ((r = fread(buf, 1, sizeof(buf), src)) > 0) {
            fwrite(buf, 1, r, dst);
        }
        fclose(src);
        fclose(dst);
    }

    pkg_info_t info = {0};
    info.uri = final_path;
    info.ex_uri = "";
    info.playgo_scenario_id = "";
    info.content_id = "";
    info.content_name = "";
    info.icon_url = "";

    pkg_result_t res = {0};
    rc = fn_install_by_pkg(&info, &res);

    if (rc == 0 && out_title_id && tid_max > 0) {
        snprintf(out_title_id, tid_max, "%s", res.title_id);
    }
    return rc;
}
"""
    c_txt = c_txt.rstrip() + "\n" + pkg_func
    with open("ps4_sys.c", "w", encoding="utf-8") as f:
        f.write(c_txt)
    print("[OK] Updated ps4_sys.c")

# 3. Update fs_cmd.c
with open("fs_cmd.c", "r", encoding="utf-8") as f:
    fs_txt = f.read()

if '"pkg "' not in fs_txt:
    help_target = '            "  run <file.elf|bin>     Launch PS4 payload via local BinLoader (9090/9020)\\n"'
    help_add = help_target + '\n            "  pkg <file.pkg>         Install PS4 .pkg package via AppInstUtil\\n"'
    fs_txt = fs_txt.replace(help_target, help_add, 1)

    notify_anchor = '    } else if (!strncmp(raw_cmd, "notify ", 7)) {'
    pkg_cmd_block = """    } else if (!strcmp(raw_cmd, "pkg") || !strncmp(raw_cmd, "pkg ", 4)) {
        const char *arg = (raw_cmd[3] == ' ') ? raw_cmd + 4 : "";
        while (*arg == ' ') arg++;
        if (!*arg) {
            snprintf(out, max, "Usage: pkg <file.pkg>\\n");
            return;
        }
        resolve_path(arg, p1, sizeof(p1));
        struct stat st;
        if (stat(p1, &st) != 0 || S_ISDIR(st.st_mode)) {
            snprintf(out, max, "pkg: cannot open '%s': %s\\n", p1, strerror(errno));
            return;
        }
        char tid[32] = {0};
        int rc = ps4_install_pkg(p1, tid, sizeof(tid));
        if (rc == 0) {
            char msg[128];
            snprintf(msg, sizeof(msg), "Installing PKG: %s", tid[0] ? tid : p1);
            ps4_notify(msg);
            snprintf(out, max, "Started installation of %s (Title ID: %s)\\nCheck PS4 Notifications / Downloads for progress.\\n",
                     p1, tid[0] ? tid : "unknown");
        } else {
            snprintf(out, max, "pkg: installation failed (err=0x%08x / %d)\\n", (unsigned int)rc, rc);
        }
""" + notify_anchor
    fs_txt = fs_txt.replace(notify_anchor, pkg_cmd_block, 1)

    with open("fs_cmd.c", "w", encoding="utf-8") as f:
        f.write(fs_txt)
    print("[OK] Updated fs_cmd.c")

# 4. Update web/index.html
html_path = "web/index.html" if os.path.exists("web/index.html") else "index.html"
with open(html_path, "r", encoding="utf-8") as f:
    html_txt = f.read()

if "'pkg'" not in html_txt:
    html_txt = html_txt.replace("'run','temp'", "'run','pkg','temp'", 1)

    ls_anchor = """          if (/\\.(elf|bin)$/i.test(name)) {
            const rBtn = document.createElement('span');
            rBtn.className = 'file-run';
            rBtn.textContent = '[run]';
            rBtn.onclick = () => askConfirm("run: launch payload '" + name + "'? [y/N] ", () => execSingle('run ' + full));
            out.appendChild(rBtn);
          }"""

    ls_add = ls_anchor + """
          if (/\\.pkg$/i.test(name)) {
            const iBtn = document.createElement('span');
            iBtn.className = 'file-run';
            iBtn.textContent = '[install]';
            iBtn.onclick = () => askConfirm("pkg: install package '" + name + "'? [y/N] ", () => execSingle('pkg ' + full));
            out.appendChild(iBtn);
          }"""
    html_txt = html_txt.replace(ls_anchor, ls_add, 1)

    runcmd_anchor = """      if (trimmed.startsWith('run ')) {
        const target = trimmed.slice(4).trim();
        if (target) {
          const full = resolveClientPath(target);
          appendText('\\n' + ps1.textContent + trimmed + '\\n');
          askConfirm("run: launch payload '" + full + "'? [y/N] ", () => execSingle('run ' + full));
          return;
        }
      }"""

    runcmd_add = runcmd_anchor + """

      if (trimmed.startsWith('pkg ')) {
        const target = trimmed.slice(4).trim();
        if (target) {
          const full = resolveClientPath(target);
          appendText('\\n' + ps1.textContent + trimmed + '\\n');
          askConfirm("pkg: install package '" + full + "'? [y/N] ", () => execSingle('pkg ' + full));
          return;
        }
      }"""
    html_txt = html_txt.replace(runcmd_anchor, runcmd_add, 1)

    with open(html_path, "w", encoding="utf-8") as f:
        f.write(html_txt)
    print(f"[OK] Updated {html_path}")
EOF
