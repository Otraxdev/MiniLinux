# PlatformIO pre-build script: keeps builds working on Windows PCs where
# Smart App Control / Device Guard blocks unsigned files. Windows security
# settings are left untouched; we only route around the blocked files.
#
# 1. littlefs-python and fatfs-python ship unsigned DLLs. The ESP32 platform
#    imports them at startup but only needs them to build filesystem images
#    (`-t buildfs` / `-t uploadfs`). If Windows blocks them, a stand-in module
#    takes their place and raises a clear error only if an image is built.
# 2. pip's esptool.exe launcher is unsigned. If Windows blocks it, a tiny
#    esptool.cmd runs the same tool as `python -m esptool`.
#
# On PCs where nothing is blocked, this script changes nothing.
Import("env")  # noqa: F821  (provided by SCons)

import glob
import os
import sys
import types

core_dir = env.GetProjectConfig().get("platformio", "core_dir")  # noqa: F821
for pattern in ("penv/Lib/site-packages", "penv/lib/python*/site-packages"):
    for path in glob.glob(os.path.join(core_dir, pattern)):
        if path not in sys.path:
            sys.path.append(path)


import importlib.abc
import importlib.machinery

_BLOCKED = set()


def _fail(*_args, **_kwargs):
    raise RuntimeError(
        "MiniLinux: a filesystem-image tool can't load on this PC because Windows "
        "blocked its DLL. Firmware builds work; buildfs/uploadfs don't."
    )


class _Stub:
    def __init__(self, *a, **k):
        _fail()


class _StubLoader(importlib.abc.Loader):
    def create_module(self, spec):
        mod = types.ModuleType(spec.name)
        mod.__path__ = []  # behave like a package so submodules import

        def __getattr__(attr):
            if attr.startswith("__"):
                raise AttributeError(attr)
            # Classes (LittleFS, Partition, ...) become _Stub, functions _fail.
            return _Stub if attr[:1].isupper() else _fail

        mod.__getattr__ = __getattr__
        return mod

    def exec_module(self, module):
        pass


class _StubFinder(importlib.abc.MetaPathFinder):
    def find_spec(self, fullname, path=None, target=None):
        if fullname.split(".")[0] in _BLOCKED:
            return importlib.machinery.ModuleSpec(fullname, _StubLoader(), is_package=True)
        return None


for name in ("littlefs", "fatfs"):
    try:
        __import__(name)
    except ImportError as e:
        if "DLL load failed" not in str(e):
            continue  # genuinely missing: let the platform report it normally
        for key in [k for k in sys.modules if k == name or k.startswith(name + ".")]:
            del sys.modules[key]
        _BLOCKED.add(name)
        print(f"MiniLinux: {name} DLL blocked by Windows; using a stand-in (filesystem images disabled).")

if _BLOCKED:
    sys.meta_path.insert(0, _StubFinder())


# ---------------------------------------------------------------- esptool.exe
import subprocess

platform = env.PioPlatform()  # noqa: F821
esptool_exe = getattr(platform, "_esptool_path", None)
penv_python = getattr(platform, "_penv_python", None)
if os.name == "nt" and esptool_exe and penv_python and esptool_exe.lower().endswith(".exe"):
    try:
        blocked = subprocess.run([esptool_exe, "version"], capture_output=True).returncode != 0
    except OSError:
        blocked = True
    if blocked:
        build_dir = env.subst("$PROJECT_BUILD_DIR")  # noqa: F821
        os.makedirs(build_dir, exist_ok=True)
        wrapper = os.path.join(build_dir, "esptool.cmd")
        with open(wrapper, "w") as f:
            f.write(f'@"{penv_python}" -m esptool %*\r\n')
        platform._esptool_path = wrapper
        print("MiniLinux: esptool.exe blocked by Windows; using 'python -m esptool' instead.")
