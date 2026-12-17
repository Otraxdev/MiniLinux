"""Builds and signs the MiniLinux online package list.

    python scripts/pkg_publish.py            build docs/packages/ from packages/ and sign it
    python scripts/pkg_publish.py --new-key  create the signing key (once) and print the
                                             public key for src/pkg/apt_keys.h

The private key stays at %USERPROFILE%\\.minilinux\\apt-signing-key (outside the project,
protected by a passphrase). Never copy it into the repository; keep a backup offline.
Signing uses Windows' own ssh-keygen (SSHSIG, ed25519, namespace "minilinux-apt").
"""
import argparse
import base64
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMESPACE = "minilinux-apt"
MAX_FILE = 65536
MAX_INDEX = 32768
NAME_RE = re.compile(r"^[a-z0-9-]{1,32}$")
FILE_RE = re.compile(r"^[A-Za-z0-9_.-]{1,32}$")
VERSION_RE = re.compile(r"^[A-Za-z0-9_.+~-]{1,24}$")  # same rules as the board (src/pkg/index.cpp)
MAX_SUMMARY = 100
MAX_PARTS = 8
DEFAULT_KEY = os.path.join(os.path.expanduser("~"), ".minilinux", "apt-signing-key")
_WIN_KEYGEN = r"C:\Windows\System32\OpenSSH\ssh-keygen.exe"
SSH_KEYGEN = _WIN_KEYGEN if os.path.exists(_WIN_KEYGEN) else "ssh-keygen"


def read_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def valid_name(s):
    return bool(NAME_RE.match(s))


def valid_file(s):
    return bool(FILE_RE.match(s)) and s not in (".", "..")


def read_packages(src):
    """Reads packages/<name>/package.ini + files. Raises ValueError on anything unsafe."""
    pkgs = []
    for name in sorted(os.listdir(src)):
        d = os.path.join(src, name)
        if not os.path.isdir(d):
            continue
        if not valid_name(name):
            raise ValueError("bad package name: %r" % name)
        meta, commands = {}, []
        with open(os.path.join(d, "package.ini"), encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#"):
                    continue
                k, _, v = line.partition("=")
                k, v = k.strip(), v.strip()
                if k == "command":
                    parts = v.split()
                    if len(parts) != 2:
                        raise ValueError("%s: command needs NAME FILE" % name)
                    commands.append(parts)
                else:
                    meta[k] = v
        files = []
        for fname in sorted(os.listdir(d)):
            if fname == "package.ini" or os.path.isdir(os.path.join(d, fname)):
                continue
            if not valid_file(fname):
                raise ValueError("%s: bad file name %r" % (name, fname))
            data = read_bytes(os.path.join(d, fname))
            if len(data) > MAX_FILE:
                raise ValueError("%s/%s is larger than %d bytes" % (name, fname, MAX_FILE))
            files.append({"name": fname, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(),
                          "path": os.path.join(d, fname)})
        file_names = {f["name"] for f in files}
        for cmd, fname in commands:
            if not valid_name(cmd):
                raise ValueError("%s: bad command name %r" % (name, cmd))
            if not valid_file(fname) or fname not in file_names:
                raise ValueError("%s: command %s uses unknown file %r" % (name, cmd, fname))
        if not commands or not files:
            raise ValueError("%s: needs at least one command and one file" % name)
        for k in ("version", "summary"):
            if not meta.get(k) or "\n" in meta[k]:
                raise ValueError("%s: missing %s" % (name, k))
        if not VERSION_RE.match(meta["version"]):
            raise ValueError("%s: bad version %r" % (name, meta["version"]))
        if len(meta["summary"]) > MAX_SUMMARY:
            raise ValueError("%s: summary longer than %d characters" % (name, MAX_SUMMARY))
        if len(files) > MAX_PARTS or len(commands) > MAX_PARTS:
            raise ValueError("%s: more than %d files or commands" % (name, MAX_PARTS))
        pkgs.append({"name": name, "version": meta["version"], "summary": meta["summary"],
                     "commands": commands, "files": files})
    return pkgs


def read_builtins(apt_cpp):
    """Built-in packages from the firmware catalogue (kPackages in src/pkg/apt.cpp)."""
    text = read_text(apt_cpp)
    table = text[text.index("kPackages[]"):]
    table = table[:table.index("};")]
    out = []
    for m in re.finditer(r'\{"([a-z0-9-]+)",\s*"([^"]+)",\s*"[^"]*",\s*"([^"]*)"', table):
        out.append({"name": m.group(1), "version": m.group(2), "summary": m.group(3)})
    return out


def build_index(pkgs, builtins, serial):
    # The board rejects a whole list with a duplicate package name.
    builtin_names = {b["name"] for b in builtins}
    for p in pkgs:
        if p["name"] in builtin_names:
            raise ValueError("%s: a built-in package already has this name" % p["name"])
    lines = ["minilinux-packages 1", "serial %d" % serial]
    for p in pkgs:
        lines += ["package " + p["name"], "version " + p["version"], "kind python", "summary " + p["summary"]]
        lines += ["command %s %s" % (c, f) for c, f in p["commands"]]
        lines += ["file %s %d %s" % (f["name"], f["size"], f["sha256"]) for f in p["files"]]
        lines.append("end")
    for b in sorted(builtins, key=lambda b: b["name"]):
        lines += ["package " + b["name"], "version " + b["version"], "kind builtin", "summary " + b["summary"], "end"]
    text = "\n".join(lines) + "\n"
    if len(text.encode()) > MAX_INDEX:
        raise ValueError("package list is larger than %d bytes" % MAX_INDEX)
    return text


def next_serial(out_dir):
    try:
        for line in read_text(os.path.join(out_dir, "index.txt")).splitlines():
            if line.startswith("serial "):
                return int(line.split()[1]) + 1
    except FileNotFoundError:
        pass
    return 1


def sign(index_path, key_path):
    sig = index_path + ".sig"
    if os.path.exists(sig):
        os.remove(sig)
    subprocess.run([SSH_KEYGEN, "-q", "-Y", "sign", "-f", key_path, "-n", NAMESPACE, index_path], check=True)


def verify(index_path, pubkey_line):
    with tempfile.TemporaryDirectory() as t:
        allowed = os.path.join(t, "allowed")
        with open(allowed, "w") as f:
            f.write("minilinux " + " ".join(pubkey_line.split()[:2]) + "\n")
        with open(index_path, "rb") as data:
            r = subprocess.run([SSH_KEYGEN, "-Y", "verify", "-f", allowed, "-I", "minilinux", "-n", NAMESPACE,
                                "-s", index_path + ".sig"], stdin=data, capture_output=True)
    return r.returncode == 0


def pubkey_c_array(pubkey_line):
    blob = base64.b64decode(pubkey_line.split()[1])
    raw = blob[-32:]
    assert blob[4:15] == b"ssh-ed25519" and len(raw) == 32
    return "{" + ", ".join("0x%02x" % b for b in raw) + "}"


def new_key(key_path):
    if os.path.exists(key_path):
        sys.exit("A key already exists at %s. Not overwriting it." % key_path)
    os.makedirs(os.path.dirname(key_path), exist_ok=True)
    print("Creating the signing key. Choose a passphrase you will remember.")
    subprocess.run([SSH_KEYGEN, "-t", "ed25519", "-C", "minilinux-packages", "-f", key_path], check=True)
    pub = read_text(key_path + ".pub").strip()
    print("\nPublic key (safe to share):\n  " + pub)
    print("\nC array for src/pkg/apt_keys.h:\n  " + pubkey_c_array(pub))
    print("\nBack up %s to a USB stick. Never put it in the project folder." % key_path)


def publish(src, out, apt_cpp, key_path):
    if os.path.abspath(key_path).startswith(os.path.abspath(ROOT) + os.sep):
        sys.exit("Refusing: the signing key must not be inside the project folder.")
    pkgs = read_packages(src)
    builtins = read_builtins(apt_cpp)
    serial = next_serial(out)
    files_dir = os.path.join(out, "files")
    shutil.rmtree(files_dir, ignore_errors=True)
    for p in pkgs:
        os.makedirs(os.path.join(files_dir, p["name"]))
        for f in p["files"]:
            shutil.copyfile(f["path"], os.path.join(files_dir, p["name"], f["name"]))
    index = os.path.join(out, "index.txt")
    with open(index, "w", encoding="utf-8", newline="\n") as f:
        f.write(build_index(pkgs, builtins, serial))
    sign(index, key_path)
    if not verify(index, read_text(key_path + ".pub")):
        sys.exit("Signature check FAILED. Do not push.")
    print("Signed package list #%d: %d online + %d built-in packages -> %s"
          % (serial, len(pkgs), len(builtins), out))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--new-key", action="store_true")
    ap.add_argument("--key", default=DEFAULT_KEY)
    ap.add_argument("--src", default=os.path.join(ROOT, "packages"))
    ap.add_argument("--out", default=os.path.join(ROOT, "docs", "packages"))
    ap.add_argument("--apt-cpp", default=os.path.join(ROOT, "src", "pkg", "apt.cpp"))
    a = ap.parse_args()
    if a.new_key:
        new_key(a.key)
    else:
        os.makedirs(a.out, exist_ok=True)
        publish(a.src, a.out, a.apt_cpp, a.key)


if __name__ == "__main__":
    main()
