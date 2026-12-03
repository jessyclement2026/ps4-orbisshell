# OrbisShell

A lightweight, self-contained PS4 web terminal & file manager payload written in C (`ps4-payload-sdk`). OrbisShell embeds its entire dark-mode terminal UI inside a single `.elf` binary, letting you browse files, edit configs, manage processes, monitor APU thermals, upload/download files & folders, and launch payloads directly from any desktop or mobile browser.

## Screenshots

| Catalog Grid & Search | Session Cookie & Filters | `/data/pkg` Local Manager |
| :---: | :---: | :---: |
| ![Catalog Grid](1.png) | ![Session Cookie & Filters](2.png) | ![Local Package Manager](3.png) |

## Features

- **Inline Linux-Style Web Terminal**:
  - Direct inline command prompt (`orbis:/data$ `) with command history (`Up`/`Down`), Fish/Zsh-style ghost autosuggestions (`Right Arrow` or `Tab`), `Ctrl+C` (`^C`) interrupt, and `Ctrl+L` screen clear.
  - Interactive `[y/N]` confirmation prompts in the terminal with zero browser alert popups.
- **Interactive File Manager (`ls`)**:
  - Displays UNIX permissions (`drwxr-xr-x`), `uid:gid`, human-readable sizes (`B`, `KB`, `MB`, `GB`), and clickable entries.
  - One-click directory navigation, **`[download]`**, **`[edit]`**, **`[rename]`**, and recursive **`[remove]`** actions.
- **Built-in File Editor (`orbispad` / `orb`)**:
  - Create or edit text/config files directly on the PS4 (`orbispad test.txt` or `orb test.txt`), save with **`Ctrl+S`**, and exit with **`Ctrl+X`** / **`Esc`**.
- **Streaming File & Folder Transfers**:
  - **Upload**: Click **Upload** for multi-file selection or **drag & drop** any mix of folders and files onto the terminal window with a live `1%–100%` speed (`KB/s`, `MB/s`, `GB/s`) and remaining-bytes progress bar.
  - **Download**: Click `[download]` next to any file or fetch via `/dl?p=/path/to/file`.
- **1-Click Payload Runner (`run`)**:
  - Stream any `.elf` or `.bin` payload on the PS4 (`run /data/payloads/payload.elf` or click **`[run]`** in `ls`) directly to GoldHEN's local BinLoader (`127.0.0.1:9090` / `9020`).
- **1-Click PKG Installer (`install`)**:
  - Queue any `.pkg` file on internal storage or USB (`install /data/pkg/game.pkg` or click **`[install]`** in `ls`) directly into the native PS4 installer via `libSceBgft` and `libSceAppInstUtil`.
- **Process & PS4 Hardware Control**:
  - View running processes (`ps` with `[kill]` buttons on userland processes), terminate processes (`kill`, `killall`), monitor live APU temperature (`temp`), adjust fan target threshold (`fan <50-85>`), send PS4 notifications (`notify`), or stop/reboot cleanly (`exit`, `reboot`).

## Building

Requires [`ps4-payload-sdk`](https://github.com/ps4-payload-dev/sdk) and `xxd`:

```bash
export PS4_PAYLOAD_SDK=/path/to/ps4-payload-sdk
make
```

This embeds `web/index.html` into `web_ui.h` and compiles **`ps4-orbisshell.elf`**.

## Usage

1. Enable **BinLoader Server** in GoldHEN Settings on your PS4.
2. Send `ps4-orbisshell.elf` to your PS4 (port `9090` or `9020`):
   ```bash
   nc -w 2 <PS4_IP> 9090 < ps4-orbisshell.elf
   ```
3. A PS4 notification will display the URL:
   ```text
   OrbisShell: http://<PS4_IP>:8080
   ```
4. Open `http://<PS4_IP>:8080` in your browser.

## Command Reference

| Command | Description |
| :--- | :--- |
| `help` / `?` | Show full command reference |
| `pwd` | Print current working directory |
| `cd <dir>` | Change directory (supports `..` and relative paths) |
| `ls [dir]` | List contents with permissions, `uid:gid`, size, and action links |
| `cat <file>` | Print full file contents |
| `head <file>` / `tail <file>` | Print first 20 lines or last 4 KB of a file |
| `orbispad <file>` / `orb <file>` | Create or edit a file in the inline editor (`Ctrl+S` save, `Ctrl+X` exit) |
| `cp <src> <dst>` | Copy file |
| `mv <src> <dst>` | Move or rename file/directory |
| `rm [-rf] <path>` | Remove file or directory (`rm -rf *` clears current directory) |
| `mkdir <dir>` / `rmdir <dir>` | Create or remove empty directory |
| `touch <file>` | Create empty file |
| `chmod <octal> <file>` | Change permissions (e.g. `chmod 777 /data/test`) |
| `find [dir]` | Recursively list files (up to 4 levels) |
| `grep <text> <file>` | Search matching lines in a file |
| `hexdump <file>` | Hex + ASCII dump of first 512 bytes |
| `df` | Show filesystem storage usage |
| `ps` | List running processes with interactive `[kill]` links |
| `kill <pid>` / `killall <name>` | Send `SIGKILL` by PID or process name |
| `run <file.elf\|file.bin>` | Forward payload on PS4 storage to local BinLoader (`9090`/`9020`) |
| `uname` / `uptime` / `whoami` | Show OrbisOS kernel info, uptime, and process UID/GID |
| `temp` | Read live APU temperature (°C) |
| `fan <50-85>` | Set target fan threshold temperature (°C) |
| `notify <message>` | Display an on-screen PS4 notification popup |
| `clear` | Clear terminal screen (`Ctrl+L`) |
| `exit` | Stop the OrbisShell payload cleanly |
| `reboot` | Reboot the PS4 console |

## CLI Transfer Examples (from PC)

- **Upload a file via `curl`:**
  ```bash
  curl -T local_file.elf "http://<PS4_IP>:8080/upload?p=/data/payloads/local_file.elf"
  ```
- **Download a file via `curl`:**
  ```bash
  curl -O -J "http://<PS4_IP>:8080/dl?p=/data/ps4-stream.log"
  ```

---

## Credits & License
- **SDK:** [ps4-payload-dev / ps4-payload-sdk](https://github.com/ps4-payload-dev/sdk).
- **License:** **GPL-3.0-or-later**

---

## Support / Donations

If **PS4 Game Catalog** helped you organize your feeds and you'd like to support further PS4 homebrew development:

- **Bitcoin (BTC):** `bc1qt9wxjtq6th3nxmkwg5pa8jhskrn29z6zd7nvum`

Starring the repository (⭐) or sharing test results on other PS4 firmwares also helps a lot!
