<p align="center">
  <img src="docs/banner.svg" alt="MiniLinux: a Linux-like shell for ESP32 boards, over SSH" width="100%">
</p>

<p align="center">
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-green"></a>
  <img alt="Board: ESP32-C6" src="https://img.shields.io/badge/board-ESP32--C6%20%7C%20ESP32-blue">
  <img alt="Built with PlatformIO" src="https://img.shields.io/badge/built%20with-PlatformIO-orange">
  <img alt="Python: MicroPython" src="https://img.shields.io/badge/python-MicroPython%201.29-yellow">
</p>

**MiniLinux turns a $5 ESP32 board into a tiny Linux-like computer you log into with SSH.**
Flash it, connect it to your Wi-Fi from your phone, then `ssh root@<ip>` from your laptop and
you get a Debian-flavoured shell: files and folders, `apt install`, `nano`, `htop`, a text web
browser, Python, network tools and games.

> **Honest note:** these chips have about 512 KB of RAM and no MMU, so they can't run the real
> Linux kernel or Debian packages. MiniLinux is its own small userland written in C++ that looks
> and feels like Linux. Every command and "package" is our own implementation (Python is
> [MicroPython](https://micropython.org)).

## Features

- **SSH login** with a random first password, forced password change, hashed passwords and login rate limits
- **Phone-friendly Wi-Fi setup**: a setup hotspot with a captive portal, then `minilinux.local`
- **Real files** that survive a reboot: `ls cd cat cp mv rm mkdir tree df`, `/proc` with live chip info, `>` and `>>` redirects
- **`apt`** with installable packages: `nano`, `vim` (and `vim-colors` with code colours), `htop`, `fastfetch`, `curl`, `wget`, `lynx`, `ping`, `nmap`, `grep`, `sed`, `jq`, `httpd` (host a website), `netwatch` (watch your network), and more
- **`docker`**: run Python apps and WebAssembly images from Docker Hub in containers (web servers too, with `-p`; several WebAssembly containers at once), in the background, with `docker build`, `pull`, `ps`, `logs`, `stop`
- **Network tools**: `traceroute`, `mtr`, `dig`/`nslookup`/`host`, `whois`, `iperf3`, `ip`, `ethtool`, plus `git clone`, `unzip`/`zip`, `rsync` and `tmux`
- **Security tools** for your own/authorized hosts (look-only): `nmap`, `tcpdump`/`tshark` (frame headers), `gobuster`, `nikto`
- **Python 3** (MicroPython 1.29): a `>>>` prompt, scripts, files, TCP `socket`s, and a `machine` module for pins, PWM, ADC and the RGB LED
- **Text web browser** (`lynx`) with numbered links, search and HTTPS
- Tab completion, command history, Ctrl-C, full-screen programs

## Quick start (no programming needed)

### 1. Flash the firmware

**Easiest: one click in the browser.** Plug the board into your computer with USB (the port
marked **UART** on the C6 DevKit), open the
**[MiniLinux web installer](https://otraxdev.github.io/MiniLinux/flash/)** in Chrome or Edge and click
**Connect & install**. It detects your chip and writes everything at the right address.

**Or by hand:** download the `.bin` for your board from the [**latest release**](../../releases/latest):

| Board | File | Status |
|---|---|---|
| ESP32-C6 DevKit | `minilinux-esp32c6-factory.bin` | tested |
| ESP32 (classic) DevKit | `minilinux-esp32-factory.bin` | builds; not yet tested on hardware |

Write it at address **`0x0`** (not `0x10000`: these are complete images that include the
bootloader, and writing them anywhere else makes the board restart over and over):

```
pip install esptool
python -m esptool write_flash 0x0 minilinux-esp32c6-factory.bin
```

or use the [ESP web flasher](https://espressif.github.io/esptool-js/) with **Flash Address** `0x0`.

> **Updating a board that already runs MiniLinux?** Flashing a release image resets the saved
> Wi-Fi, root password and SSH host key (your files are kept). Set it up again as below; your
> SSH app will warn that the host key changed, which is expected.

### 2. Connect it to your Wi-Fi

1. With no Wi-Fi saved, the board starts a hotspot called **MiniLinux-Setup-XXXX**.
2. Join it from your phone. The password is **`minilinux`**.
3. The setup page opens by itself (or browse to **http://192.168.4.1**). Pick your Wi-Fi and type its password.
4. The page shows the board's **IP address** and its **first root password**. Write both down.

### 3. Log in

```
ssh root@<board-ip>          (or: ssh root@minilinux.local)
```

Use the first password; you'll be asked to choose your own right away. Any SSH app works:
Windows Terminal, macOS/Linux terminal, Termius, PuTTY, JuiceSSH.

To change Wi-Fi later, hold the **BOOT** button for 3 seconds and let go: the setup hotspot comes
back. From the shell: `wifi scan`, `wifi connect "Name" password`, `wifi forget`.

## What you can do

```
help                     all commands          apt list               all packages
apt install nano htop    install packages      neofetch               system info with a logo
nano notes.txt           edit a file           htop                   live CPU and memory
lynx text.npr.org        browse the web        python                 Python 3 prompt
wget URL                 download a file       snake                  play snake
reboot now               restart the board     shutdown / halt        power off (sleep till RESET)
```

### Packages (`apt`)

`apt` installs only from the signed MiniLinux package list at
`https://otraxdev.github.io/MiniLinux/packages/`:

```
apt update            # fetch the package list and check its signature
apt list              # what you can install
apt install hangman   # install a package (also: apt remove, apt upgrade)
```

There are two kinds of package. **Built-in** packages are already in the firmware, and
installing one switches it on. **Online** packages are small Python programs: the board
downloads them, checks them, and saves them in `/usr/lib/apt`.

**Why this is safe:** the package list is signed with a key that never leaves the
maintainer's PC, and every board has the matching public key built in. A board installs a
file only if its size and SHA-256 match the signed list, and it refuses an older list than
the last one it accepted. A hacked website or GitHub account can't push code to your board.

**Built-in packages**

| Package | Command | What it does |
|---|---|---|
| `nano` | `nano FILE` | full-screen text editor (^O save, ^X exit, ^W search) |
| `vim` | `vim FILE`, `vi FILE` | vim-style editor for bigger files (i, Esc, dd, yy, p, u, /, :wq, :help) |
| `vim-colors` | `vim FILE` | the same vim with code colours (C/Arduino, Python, JS, HTML, CSS, JSON, shell...) |
| `htop` | `htop` | live CPU, memory and task monitor |
| `fastfetch` | `fastfetch` | system information with a logo |
| `tree` | `tree [-a] [-L N]` | folders as a tree |
| `iputils-ping` | `ping [-c N] HOST` | test if a host answers |
| `curl` / `wget` | `curl [-o FILE] URL`, `wget URL` | fetch pages and files (HTTPS with certificate checks) |
| `lynx` | `lynx [URL\|FILE]` | text web browser with numbered links |
| `python3` | `python`, `python FILE` | Python 3 (MicroPython) |
| `net-tools` | `arp`, `netstat` | ARP table and connections |
| `iproute2` | `ip addr`, `ip route`, `ip link`, `ip neigh` | addresses, routes and the neighbour cache over Wi-Fi |
| `ethtool` | `ethtool [wlan0]` | Wi-Fi link settings: SSID, channel, signal, BSSID |
| `traceroute` | `traceroute HOST` | the routers on the way to a host (ICMP, growing TTL) |
| `mtr` | `mtr HOST` | live traceroute + per-hop ping statistics |
| `dnsutils` | `dig [TYPE] NAME`, `nslookup NAME`, `host NAME` | DNS lookups (A, AAAA, MX, TXT, NS, CNAME, SOA, PTR) |
| `whois` | `whois DOMAIN\|IP` | who registered a domain or owns an IP (port 43, IANA referral) |
| `iperf3` | `iperf3 -c HOST [-t N] [-R]` | TCP throughput to a real `iperf3 -s` server (up/down) |
| `httpd` | `httpd [DIR]`, `httpd stop` | host a website (a folder of files) to devices on your Wi-Fi |
| `docker` | `docker run hello-world`, `docker build`, `docker ps`... | run Python apps and WebAssembly images in containers ([below](#containers-docker)) |
| `git` | `git clone OWNER/REPO [DIR]` | download a snapshot of a public GitHub repo (no history) |
| `unzip` / `zip` | `unzip [-l] F.zip [-d DIR]`, `zip [-r] OUT.zip ...` | read and write `.zip` archives |
| `rsync` | `rsync [-a] [-v] [-n] [--delete] SRC... DST` | copy/sync folders on the board (local only) |
| `tmux` | `tmux`, `tmux ls`, `tmux attach -t NAME` | sessions and windows that persist; prefix `Ctrl-b` |
| `netwatch` | `netwatch` → `net.probe`, `net.show`, `net.watch` | watch **your own** network: list devices, warn on ARP spoofing. No spoofing or sniffing. |
| `cowsay`, `sl`, `cmatrix`, `snake` | | for fun |

**Security tools** — for learning and for checking **your own or authorized** hosts and networks. They only look; they never try to break in, crack passwords or exploit anything.

| Package | Command | What it does |
|---|---|---|
| `nmap` | `nmap [-p PORTS] HOST` | scan a host for open TCP ports |
| `tcpdump` / `tshark` | `tcpdump [-c N] [-a]` | summarise 802.11 frame **headers** on your Wi-Fi channel (never payload) |
| `gobuster` | `gobuster dir -u URL [-w LIST]` | find paths that exist on a web server (rate-limited) |
| `nikto` | `nikto -h URL` | flag sensitive paths and missing security headers |

**Online packages** (Python)

| Package | What it does |
|---|---|
| `grep`, `coreutils` (head, tail, wc, sort, uniq, cut, seq, du), `sed`, `diffutils`, `findutils`, `less`, `jq`, `bc`, `xxd`, `ncal` (cal), `figlet` | the everyday Linux command-line tools |
| `hangman`, `guess`, `tictactoe`, `minesweeper`, `2048` | games |
| `calc` | calculator: `calc "(2+3)*4"` (never runs your text as code) |
| `todo` | to-do list: `todo add buy milk`, `todo done 1` |
| `dice`, `stopwatch`, `quote` | roll dice or flip a coin, lap timer, a proverb a day |

Making your own: see [Publishing packages](#publishing-packages).

### Python and hardware

```python
>>> import machine, time
>>> for i in range(5):
...     machine.led(0, 0, 40); time.sleep(0.3)   # the C6 DevKit's RGB LED blinks blue
...     machine.led(False);    time.sleep(0.3)
...
>>> button = machine.Pin(9, machine.Pin.IN, machine.Pin.PULL_UP)   # BOOT button, 0 when pressed
>>> open('hello.txt', 'w').write('hi from Python')
```

Modules: `math`, `random`, `json`, `re`, `time`, `os`, `sys`, `collections`, `struct`, `machine`,
`socket` (TCP over IPv4: servers and clients, no TLS) and more (`help('modules')`). Pins the board needs (flash, serial console, USB) are protected.
No `pip` or big libraries; scripts get up to 64 KB of memory.

**File share** ([`examples/fileshare.py`](examples/fileshare.py)): a web page where phones and laptops
on your Wi-Fi can upload, download and delete files on the board.

```
apt install python3 wget
wget -O fileshare.py https://raw.githubusercontent.com/Otraxdev/MiniLinux/main/examples/fileshare.py
python3 fileshare.py                 # shares /root/share; open http://<board-ip>:8080
python3 fileshare.py /root/www 80    # another folder and port
```

There is no password: anyone on your Wi-Fi can use it while it runs. Ctrl-C stops it.

### Web browsing

`lynx` shows pages as text: type a link's number and Enter to follow it, `g` opens a URL, `s`
searches the web, Left goes back, `q` quits. `lynx -dump URL > page.txt` saves a page as text.

### Containers (`docker`)

`apt install docker` adds MiniLinux's own small Docker. It is **not the real Docker**, which needs
the Linux kernel and hundreds of MB of RAM. Here a container runs a **Python program** or a
**WebAssembly (`.wasm`) program** in a folder of its own that it sees as `/`, with its own
environment variables and log, attached to your terminal or in the background.

```
docker run hello-world             # the built-in test image
docker run -it python              # a >>> prompt inside a container
docker run -d -p 8080:80 hello-web # a web server: open http://minilinux.local:8080
docker ps -a                       # list containers
docker images                      # list images
```

**Your own image:** put a program and a `Dockerfile` in a folder, e.g. `/root/blink`:

```dockerfile
FROM python
WORKDIR /app
COPY blink.py .
ENV SPEED=0.5
CMD ["python", "blink.py"]
```

```python
# blink.py: blinks the RGB LED until the container is stopped
import env, machine, time
speed = float(env.get('SPEED', '1'))
while True:
    machine.led(0, 0, 40); time.sleep(speed)
    machine.led(False);    time.sleep(speed)
```

```
cd /root/blink
docker build -t blink .
docker run -d --name blinker -e SPEED=0.2 --restart always blink
docker logs -f blinker             # Ctrl-C stops following, not the container
docker stop blinker
docker rm blinker
```

| Option | What it does |
|---|---|
| `-d` | run in the background (the shell stays free) |
| `-it` | attached to the terminal (the default); Ctrl-C stops it |
| `--name NAME` | name the container (otherwise a random one like `brave_turing`) |
| `-e KEY=VALUE` | a variable; the program reads it with `import env; env.get('KEY')` |
| `-v /root/data:/data` | share a board folder with the container |
| `-p 8080:80` | publish a port: the program's port 80 answers on the board's port 8080 |
| `-w /dir` | the folder the program starts in |
| `--rm` | remove the container when it ends |
| `--restart always` | start it again when the board boots |
| `-m 32k` | Python memory for the container (16k to 64k) |

Also: `start [-a]`, `restart`, `rm [-f]`, `logs [--tail N]`, `rmi`, `pull`,
`container prune`, `image prune`, `info`, `version`.

**Web servers.** Python programs in containers have TCP sockets, so they can serve web pages
and APIs. `-p BOARD:CONTAINER` publishes a port; without `-p` the program uses the board's
ports directly (like Docker's `--network host`). The built-in `hello-web` image serves the
files in its `/www`; give it your own:

```
mkdir /root/site                    # put index.html (and css, images...) in it
docker run -d --name site -p 80:80 -v /root/site:/www --restart always hello-web
docker logs -f site                 # one line per visit
```

Or write your own server (`FROM python`, `CMD ["python", "server.py"]`):

```python
import socket
s = socket.socket()
s.bind(('0.0.0.0', 80))
s.listen(2)
while True:
    c, addr = s.accept()
    while c.readline() not in (b'', b'\r\n'):   # skip the request
        pass
    c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nHello from a container!\n')
    c.close()
```

One request is handled at a time, and all containers together can have 8 sockets open. Port 22 is the
board's SSH login and can't be published. Sockets are plain TCP: no HTTPS server.

**WebAssembly images from Docker Hub.** `docker pull` and `docker run` download images built
for the `wasi/wasm` platform from Docker Hub, the kind that `docker buildx --platform wasi/wasm`
makes for Rust, C, Go (TinyGo) and other languages:

```
docker run secondstate/rust-example-hello
docker run wasmedge/example-wasi hello there    # arguments go to the program
```

- They run in [WAMR](https://github.com/bytecodealliance/wasm-micro-runtime)'s interpreter with
  MiniLinux's own WASI layer: output, keyboard input, files inside the container (and `-v`
  folders), the clock, random numbers, `-e` variables and arguments, and network sockets for
  web servers (below).
- Layers are unpacked while they download and checked against their sha256 digest. Debug
  information is removed from `.wasm` files, which often makes them 20 times smaller.
- **Memory:** most Docker Hub programs ask for 1 MB or more of memory at start. That needs an
  **ESP32-S3 with PSRAM** (build env `esp32-s3-psram`). A board without PSRAM (C6, C3, classic
  ESP32) runs programs built for small memory, about 100 KB, e.g. made with
  `-C link-arg=--initial-memory=65536` (Rust) or `-Wl,--initial-memory=65536` (C, wasi-sdk);
  `docker pull` and `run` say when an image is too big for the board.
- **Linux images** (`nginx`, `ubuntu`, `python:3.12`...) are refused with a message: an ESP32
  can't run Linux programs, which are built for another processor and need the Linux kernel.
- Your own: `FROM scratch`, `COPY app.wasm /`, `CMD ["/app.wasm"]`, then `docker build`. A
  WebAssembly image from Docker Hub also works as a base (`FROM user/app`).
- Only public Docker Hub images (no login, no other registries), WASI preview 1 (`wasm32-wasip1`,
  not components), no threads.

**Several WebAssembly containers at once.** Up to 4 WebAssembly containers run at the same time,
each in a task of its own, beside one Python container. They share the processor and the memory:
`docker run` says when there is not enough memory left for one more.

```
docker run -d --name api -p 8081:80 myapi
docker run -d --name site -p 8082:80 mysite
docker ps                          # both Up
```

**WebAssembly web servers.** WASI preview 1 programs can't open a listening socket themselves,
so `docker run -p 8080:80` opens the board's port 8080 and gives it to the program, already
listening, as file descriptor 4 (like systemd socket activation: `LISTEN_FDS=1` and
`LISTEN_FDS_FIRST_FD=4` are in its environment; with two `-p`, ports get 4 and 5). The program
accepts connections on it and reads and writes them:

```c
// C (wasi-sdk or zig cc -target wasm32-wasi)
int c = accept(4, NULL, NULL);
read(c, buf, sizeof buf);
write(c, reply, len);
close(c);
```

```rust
// Rust (wasm32-wasip1)
use std::os::wasi::io::FromRawFd;
let listener = unsafe { std::net::TcpListener::from_raw_fd(4) };
for stream in listener.incoming() { /* ... */ }
```

The container port (`:80`) is only for show: the program uses whatever it is given at fd 4.
Outgoing connections (a WebAssembly program connecting to another server) are not possible in
WASI preview 1.

**Limits:** one Python container runs at a time, because MicroPython has one interpreter; up to 4
WebAssembly containers run beside it. While a Python container runs in the background, `python`
and the Python packages (`grep`, `head`...) say they are busy: `docker stop` it first. One
container at a time can be attached to a terminal. Dockerfiles support `FROM python`, `FROM scratch` or one of
your images, plus `COPY`/`ADD`, `WORKDIR`, `ENV`, `CMD` and `ENTRYPOINT`; `RUN` is skipped (there
is no shell inside images). A container keeps its
files apart from the rest of the board, but it is not a security sandbox: only run code you trust.

## Boards

| Board | Status | PlatformIO env |
|---|---|---|
| ESP32-C6 DevKit | ✅ Works | `esp32-c6` |
| ESP32 (classic) | ✅ Works | `esp32` |
| ESP32-S3 N8R8 (8 MB PSRAM) | ✅ Works | `esp32-s3-psram` |
| ESP32-C3 / S2 / S3 | ⚪ Planned | `esp32-c3`, `esp32-s2`, `esp32-s3` |
| ESP8266 | ⚪ Planned (telnet, reduced command set) | `esp8266` |

## Build from source

You need [PlatformIO](https://platformio.org) (`python -m pip install -U platformio`).

```
git clone https://github.com/Otraxdev/MiniLinux.git
cd MiniLinux
python -m platformio run -e esp32-c6 -t upload
python -m platformio device monitor -e esp32-c6
```

- The toolchain goes to `C:/pio` (set in `platformio.ini`) to avoid Windows' 260-character path
  limit; change `core_dir` on macOS/Linux if you like.
- On Windows PCs with Smart App Control, [scripts/smart_app_control.py](scripts/smart_app_control.py)
  avoids the toolchain's blocked unsigned helpers without changing any Windows setting.
- Python lives in `lib/micropython`, generated from MicroPython's source by
  [scripts/gen_micropython.py](scripts/gen_micropython.py). You only need that script if you
  change the Python configuration.
- WebAssembly lives in `lib/wamr`, the classic interpreter of WAMR 2.4.1 generated by
  [scripts/gen_wamr.py](scripts/gen_wamr.py). You only need it to change WAMR's version or
  options; its usage is at the top of the script.

## Publishing packages

For the maintainer (needs the signing key):

1. Put a package in `packages/<name>/`, containing `main.py` and a `package.ini`:
   ```
   version = 1.0
   summary = what it does, in one line
   command = <name> main.py
   ```
2. Test it: `python -m unittest scripts/test_packages.py`
   (`python -m unittest scripts/test_docker.py` tests docker's Dockerfile reader and its Docker
   Hub code with g++; with `WAMR_DIR` and zig it also runs WebAssembly web servers on the PC)
3. Sign and build the website files: `python scripts/pkg_publish.py` (asks for the key's
   passphrase), then commit and push `docs/packages/`.

The key is created once with `python scripts/pkg_publish.py --new-key`. It is stored in
`%USERPROFILE%\.minilinux\` outside the project and never committed. Keep an offline backup:
without it, no new package list can be published until a firmware with a new key is out.

## Security

MiniLinux gives a root shell over your network. Change the first password (you'll be asked to),
and **never forward the board's port 22 to the internet**. Details and how to report a problem:
[SECURITY.md](SECURITY.md).

## Credits and license

MiniLinux is MIT-licensed ([LICENSE](LICENSE)). It builds on
[MicroPython](https://micropython.org) (MIT),
[WAMR](https://github.com/bytecodealliance/wasm-micro-runtime) (Apache-2.0 WITH LLVM-exception,
[lib/wamr/LICENSE](lib/wamr/LICENSE)), [LibSSH-ESP32](https://github.com/ewpa/LibSSH-ESP32)
(libssh, LGPL-2.1) and [Arduino-ESP32](https://github.com/espressif/arduino-esp32) /
ESP-IDF. All commands, games and the text browser are original implementations.
