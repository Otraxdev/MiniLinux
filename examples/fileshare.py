# fileshare.py - a tiny web file share for MiniLinux (MicroPython).
# Open it from any phone or laptop on the same Wi-Fi: list, download and upload files.
#
#   python3 fileshare.py              # share /root/share on port 8080
#   python3 fileshare.py /root/www    # share another folder
#   python3 fileshare.py /root/www 80 # ...on another port
#
# Then open  http://<board-ip>:8080  in a browser. Run `wifi` to see the board's IP.
# Stop it with Ctrl-C. Anyone on your Wi-Fi can use it: there is no password.
import os
import socket
import sys

SHARE = sys.argv[1] if len(sys.argv) > 1 else "/root/share"
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8080

try:
    os.mkdir(SHARE)
except OSError:
    pass


def is_dir(path):
    try:
        return os.stat(path)[0] & 0x4000 != 0
    except OSError:
        return False


def file_size(path):
    try:
        return os.stat(path)[6]
    except OSError:
        return 0


def human(n):
    for unit in ("B", "KB", "MB"):
        if n < 1024 or unit == "MB":
            return "%d %s" % (n, unit) if unit == "B" else "%.1f %s" % (n, unit)
        n /= 1024


# Keep only the file name, never a path, so an upload or link can't escape the folder.
def safe_name(name):
    name = name.replace("\\", "/").split("/")[-1].strip()
    name = "".join(c for c in name if c >= " " and c != "/")
    if not name or name in (".", ".."):
        return "upload.bin"
    return name


def unquote(s):
    s = s.replace("+", " ")
    parts = s.split("%")
    out = parts[0]
    for p in parts[1:]:
        try:
            out += chr(int(p[:2], 16)) + p[2:]
        except ValueError:
            out += "%" + p
    return out


def quote(s):
    out = ""
    for c in s:
        if c.isalpha() or c.isdigit() or c in "-_.":
            out += c
        else:
            out += "%%%02X" % ord(c)
    return out


def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")


PAGE = """<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Shared files on {HOST}</title><style>
:root{--paper:#eef1f4;--ink:#1d2733;--muted:#5f6b78;--rule:#d3d9e0;--label:#ffd23f;--stop:#b3261e;color-scheme:light}
*{box-sizing:border-box}
body{margin:0;background:var(--paper);color:var(--ink);
 font:16px/1.5 ui-rounded,"SF Pro Rounded","Segoe UI Variable Text","Segoe UI",system-ui,sans-serif}
main{max-width:44rem;margin:0 auto;padding:2.5rem 1.25rem 3rem}
header{display:flex;flex-wrap:wrap;align-items:flex-end;justify-content:space-between;gap:.5rem 1.5rem}
h1{margin:0;font-size:2rem;line-height:1.1;font-weight:750;letter-spacing:-.015em}
header p{margin:.35rem 0 0;color:var(--muted);overflow-wrap:anywhere}
.total{font-variant-numeric:tabular-nums}
#tray{position:relative;margin:1.75rem 0 1.25rem;background:#fff;border:2px dashed #93a0ad;border-radius:18px}
#tray label{display:block;padding:2.25rem 1.25rem;text-align:center;cursor:pointer}
#tray svg{display:block;margin:0 auto .6rem;width:44px;height:44px;fill:none;stroke:currentColor;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}
#tray strong{display:block;font-size:1.3rem;font-weight:700}
#tray span{color:var(--muted)}
#tray input{position:absolute;width:1px;height:1px;opacity:0}
#tray:focus-within{outline:3px solid var(--ink);outline-offset:3px}
.go{display:block;margin:0 auto 1.25rem}
[hidden]{display:none!important}
body.over #tray{background:var(--label);border:2px solid var(--ink)}
body.over #tray span{color:var(--ink)}
#up{margin:0 0 1.5rem}
.job{display:flex;flex-wrap:wrap;align-items:center;gap:.3rem .75rem;padding:.3rem 0;font-size:.95rem}
.job .n{flex:0 1 40%;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.bar{flex:1;height:6px;background:var(--rule);border-radius:3px;overflow:hidden}
.bar i{display:block;height:100%;width:0;background:var(--ink)}
.job .s{flex:none;min-width:3.5rem;text-align:right;font-variant-numeric:tabular-nums;color:var(--muted)}
.job .s.err{flex-basis:100%;text-align:left;color:var(--stop)}
ul{list-style:none;margin:0;padding:0;border-top:1px solid var(--rule)}
li{display:flex;align-items:center;gap:.9rem;padding:.8rem 0;border-bottom:1px solid var(--rule)}
.kind{flex:none;width:2.75rem;height:2.75rem;border-radius:11px;display:grid;place-items:center;
 font-size:.8rem;font-weight:700;background:#dde3ea}
.kind.img{background:#cfe7d8}.kind.doc{background:#d4e0f4}.kind.zip{background:#f1dec4}
.name{flex:1;min-width:0}
.name a{color:inherit;font-weight:600;text-decoration:none;overflow-wrap:anywhere}
.name a:hover{text-decoration:underline}
.size{display:block;color:var(--muted);font-size:.875rem;font-variant-numeric:tabular-nums}
li form{margin:0}
button,.btn{font:inherit;font-size:.9rem;line-height:1.2;padding:.5rem .85rem;border-radius:9px;
 border:1px solid var(--rule);background:#fff;color:var(--ink);cursor:pointer;text-decoration:none}
button:hover,.btn:hover{border-color:var(--ink)}
.del{background:none;border-color:transparent;color:var(--stop)}
.del:hover{border-color:var(--stop)}
:focus-visible{outline:3px solid var(--ink);outline-offset:2px}
.empty{margin:0;padding:1.75rem 0;color:var(--muted);border-top:1px solid var(--rule)}
footer{margin-top:2.5rem;color:var(--muted);font-size:.875rem;max-width:34rem}
@media (max-width:32rem){main{padding-top:1.75rem}h1{font-size:1.6rem}.dl{display:none}}
@media (prefers-reduced-motion:no-preference){.bar i{transition:width .2s}#tray{transition:background-color .12s}}
</style></head><body><main>
<header><div><h1>Shared files</h1><p>On {HOST}, in {WHERE}</p></div><p class="total">{TOTAL}</p></header>
<form id="tray" method="post" action="/up" enctype="multipart/form-data">
<label><svg viewBox="0 0 44 44" aria-hidden="true"><path d="M22 6v20M14 18l8 8 8-8"/><path d="M6 26v8a4 4 0 0 0 4 4h24a4 4 0 0 0 4-4v-8h-9a7 7 0 0 1-14 0z"/></svg><strong>Drop files here</strong><span>or tap to choose them from this device</span>
<input type="file" name="file" multiple></label>
<button class="go" type="submit">Upload</button>
</form>
<div id="up" aria-live="polite"></div>
{ROWS}
<footer>Anyone on this Wi-Fi can open, add and delete these files. Uploads with the same name replace the old file.</footer>
</main><script>
var t=document.getElementById("tray"),f=t.querySelector("input"),up=document.getElementById("up"),depth=0;
t.querySelector(".go").hidden=true;
f.onchange=function(){send(f.files)};
addEventListener("dragenter",function(e){e.preventDefault();depth++;document.body.className="over"});
addEventListener("dragleave",function(){if(--depth<=0){depth=0;document.body.className=""}});
addEventListener("dragover",function(e){e.preventDefault()});
addEventListener("drop",function(e){e.preventDefault();depth=0;document.body.className="";send(e.dataTransfer.files)});
function send(list){
 var q=[].slice.call(list);if(!q.length)return;
 (function next(){
  var x=q.shift();if(!x){location.reload();return}
  var row=document.createElement("div");row.className="job";
  row.innerHTML='<span class="n"></span><span class="bar"><i></i></span><span class="s">0%</span>';
  row.firstChild.textContent=x.name;up.appendChild(row);
  var bar=row.querySelector("i"),st=row.lastChild,r=new XMLHttpRequest(),d=new FormData();
  d.append("file",x);
  r.upload.onprogress=function(e){if(e.lengthComputable){var p=Math.round(e.loaded*100/e.total);bar.style.width=p+"%";st.textContent=p+"%"}};
  r.onload=function(){if(r.status<400){bar.style.width="100%";st.textContent="Done";next()}
   else{st.className="s err";st.textContent=r.responseText||"Upload failed"}};
  r.onerror=function(){st.className="s err";st.textContent="Lost the connection to the board. Try again."};
  r.open("POST","/up");r.send(d)})()}
document.querySelectorAll("form[data-name]").forEach(function(m){
 m.onsubmit=function(){return confirm("Delete "+m.getAttribute("data-name")+" from the board?")}});
</script></body></html>"""

KINDS = {"img": "jpg jpeg png gif webp svg bmp heic ico", "doc": "txt md pdf doc docx odt html htm css js py json csv xml ini log",
         "zip": "zip gz tgz tar 7z rar bz2 xz"}


def kind(name):
    ext = name.rsplit(".", 1)[1].lower() if "." in name[1:] else ""
    for k in KINDS:
        if ext and ext in KINDS[k].split():
            return k, ext[:4]
    return "", (ext[:4] or "file")


def host():
    try:
        return open("/etc/hostname").read().strip() or "minilinux"
    except OSError:
        return "minilinux"


def list_page():
    try:
        names = sorted((n for n in os.listdir(SHARE) if not is_dir(SHARE + "/" + n)), key=lambda n: n.lower())
    except OSError:
        names = []
    total = 0
    if names:
        rows = "<ul>"
        for n in names:
            size = file_size(SHARE + "/" + n)
            total += size
            k, label = kind(n)
            link = "/dl?f=" + quote(n)
            rows += ('<li><span class="kind ' + k + '" aria-hidden="true">' + esc(label) + '</span>'
                     '<div class="name"><a href="' + link + '" download>' + esc(n) + '</a>'
                     '<span class="size">' + human(size) + '</span></div>'
                     '<a class="btn dl" href="' + link + '" download>Download</a>'
                     '<form method="post" action="/rm" data-name="' + esc(n) + '">'
                     '<input type="hidden" name="f" value="' + esc(n) + '">'
                     '<button class="del">Delete</button></form></li>')
        rows += "</ul>"
        count = "1 file" if len(names) == 1 else "%d files" % len(names)
        summary = count + ", " + human(total)
    else:
        rows = '<p class="empty">Nothing here yet. Drop a file above to put it on the board.</p>'
        summary = "Empty"
    return (PAGE.replace("{HOST}", esc(host())).replace("{WHERE}", esc(SHARE))
            .replace("{TOTAL}", summary).replace("{ROWS}", rows))


def send(conn, status, body, ctype="text/html; charset=utf-8", extra=""):
    if isinstance(body, str):
        body = body.encode()
    head = "HTTP/1.0 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n%sConnection: close\r\n\r\n" % (
        status, ctype, len(body), extra)
    conn.sendall(head.encode())
    conn.sendall(body)


def redirect(conn):
    conn.sendall(b"HTTP/1.0 303 See Other\r\nLocation: /\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")


def send_file(conn, name):
    path = SHARE + "/" + name
    if not name or is_dir(path):
        send(conn, "404 Not Found", "Not found")
        return
    try:
        f = open(path, "rb")
    except OSError:
        send(conn, "404 Not Found", "Not found")
        return
    size = file_size(path)
    head = ('HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n'
            'Content-Length: %d\r\nContent-Disposition: attachment; filename="%s"\r\n'
            'Connection: close\r\n\r\n') % (size, name)
    conn.sendall(head.encode())
    while True:
        chunk = f.read(512)
        if not chunk:
            break
        conn.sendall(chunk)
    f.close()


# A reader over the socket that stops at Content-Length, with readline / read_exact /
# stream_to (copy bytes to a file until a delimiter) for multipart parsing.
class Body:
    def __init__(self, sock, length, initial):
        self.s = sock
        self.buf = initial
        self.left = length - len(initial)

    def _fill(self):
        if self.left <= 0:
            return False
        chunk = self.s.recv(512 if self.left > 512 else self.left)
        if not chunk:
            self.left = 0
            return False
        self.left -= len(chunk)
        self.buf += chunk
        return True

    def readline(self):
        while self.buf.find(b"\n") < 0 and self._fill():
            pass
        i = self.buf.find(b"\n")
        if i < 0:
            line, self.buf = self.buf, b""
            return line
        line, self.buf = self.buf[:i + 1], self.buf[i + 1:]
        return line

    def read_exact(self, n):
        while len(self.buf) < n and self._fill():
            pass
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def stream_to(self, delim, f):
        keep = len(delim) - 1
        while True:
            i = self.buf.find(delim)
            if i >= 0:
                if f:
                    f.write(self.buf[:i])
                self.buf = self.buf[i + len(delim):]
                return
            if len(self.buf) > keep:
                if f:
                    f.write(self.buf[:-keep])
                self.buf = self.buf[-keep:]
            if not self._fill():
                if f:
                    f.write(self.buf)
                self.buf = b""
                return


def handle_upload(conn, headers, rest):
    ctype = headers.get("content-type", "")
    if "boundary=" not in ctype:
        send(conn, "400 Bad Request", "Not a multipart upload")
        return
    boundary = ctype.split("boundary=", 1)[1].strip().strip('"')
    length = int(headers.get("content-length", "0"))
    delim = b"\r\n--" + boundary.encode()
    body = Body(conn, length, rest)
    body.readline()  # the opening --boundary line
    saved = []
    failed = False
    while True:
        filename = None
        while True:
            line = body.readline()
            if line in (b"\r\n", b"\n", b""):
                break
            text = line.decode()
            if "filename=" in text.lower():
                filename = text.split("filename=", 1)[1].strip()
                if filename.startswith('"'):
                    filename = filename[1:].split('"', 1)[0]
        target = None
        if filename:
            name = safe_name(filename)
            try:
                target = open(SHARE + "/" + name, "wb")
            except OSError:
                failed = True
        try:
            body.stream_to(delim, target)
        except OSError:  # the board's flash is full
            failed = True
            if target:
                target.close()
                target = None
                try:
                    os.remove(SHARE + "/" + name)
                except OSError:
                    pass
            break
        if target:
            target.close()
            saved.append(name)
        sep = body.read_exact(2)  # "--" ends the upload, "\r\n" starts the next part
        if sep != b"\r\n":
            break
    if failed:
        while body._fill():  # read the rest, so the browser gets the answer
            body.buf = b""
        send(conn, "507 Insufficient Storage", "The board is full. Delete some files and try again.",
             "text/plain; charset=utf-8")
        return
    redirect(conn)


def handle(conn):
    conn.settimeout(15)
    data = b""
    while data.find(b"\r\n\r\n") < 0:
        chunk = conn.recv(256)
        if not chunk:
            return
        data += chunk
        if len(data) > 8192:
            send(conn, "431 Too Large", "Headers too large")
            return
    head, _, rest = data.partition(b"\r\n\r\n")
    lines = head.split(b"\r\n")
    parts = lines[0].decode().split(" ")
    if len(parts) < 2:
        return
    method, path = parts[0], parts[1]
    headers = {}
    for line in lines[1:]:
        if b":" in line:
            k, v = line.split(b":", 1)
            headers[k.decode().strip().lower()] = v.decode().strip()

    query = ""
    if "?" in path:
        path, query = path.split("?", 1)

    if method == "GET" and path == "/":
        send(conn, "200 OK", list_page())
    elif method == "GET" and path == "/dl":
        name = ""
        for pair in query.split("&"):
            if pair.startswith("f="):
                name = safe_name(unquote(pair[2:]))
        send_file(conn, name)
    elif method == "POST" and path == "/up":
        handle_upload(conn, headers, rest)
    elif method == "POST" and path == "/rm":
        body = rest
        length = int(headers.get("content-length", "0"))
        while len(body) < length:
            chunk = conn.recv(256)
            if not chunk:
                break
            body += chunk
        name = ""
        for pair in body.decode().split("&"):
            if pair.startswith("f="):
                name = safe_name(unquote(pair[2:]))
        if name:
            try:
                os.remove(SHARE + "/" + name)
            except OSError:
                pass
        redirect(conn)
    else:
        send(conn, "404 Not Found", "Not found")


def main():
    srv = socket.socket()
    srv.bind(("0.0.0.0", PORT))
    srv.listen(2)
    print("Sharing %s on port %d." % (SHARE, PORT))
    print("Open  http://<board-ip>:%d  on your Wi-Fi  (run `wifi` to see the IP)." % PORT)
    print("Ctrl-C to stop.")
    try:
        while True:
            conn, addr = srv.accept()
            try:
                handle(conn)
            except Exception as e:
                try:
                    send(conn, "500 Error", "Server error: %s" % e)
                except Exception:
                    pass
            finally:
                conn.close()
    except KeyboardInterrupt:
        print("\nStopped.")
    finally:
        srv.close()


main()
