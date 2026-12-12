"""Fetch a portable build toolchain (no system-wide install).

Downloads into one folder (default D:\\LightPluginTools):
  msvc\\VC\\Tools\\MSVC\\<ver>   MSVC x64 compiler, CRT, PGO/LTO tools
  msvc\\Windows Kits\\10        Windows SDK headers, libs, rc.exe, mt.exe
  cmake\\                     CMake (Kitware official release)
  ninja\\                     Ninja (official release)
  env.ps1 / env.cmd           sets PATH, INCLUDE, LIB for this shell only

Sources: Microsoft's official Visual Studio channel manifest (aka.ms/vs/17/release/channel)
and the official GitHub releases of Kitware/CMake and ninja-build/ninja.
Every Microsoft payload is checked against the sha256 in the manifest; CMake against its
published SHA-256 file. Nothing is registered with Windows: delete the folder to remove it.

Using the MSVC/SDK payloads is subject to Microsoft's Visual Studio license terms.
Written for this project by Claude.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(sys.argv[1] if len(sys.argv) > 1 else r"D:\LightPluginTools")
DL = ROOT / "downloads"
MSVC_OUT = ROOT / "msvc"
CHANNEL_URL = "https://aka.ms/vs/17/release/channel"
UA = {"User-Agent": "toolchain-fetch"}

SDK_MSIS = [
    "Windows SDK for Windows Store Apps Tools-x86_en-us.msi",
    "Windows SDK for Windows Store Apps Headers-x86_en-us.msi",
    "Windows SDK for Windows Store Apps Headers OnecoreUap-x86_en-us.msi",
    "Windows SDK for Windows Store Apps Libs-x86_en-us.msi",
    "Universal CRT Headers Libraries and Sources-x86_en-us.msi",
    "Windows SDK Desktop Headers x64-x86_en-us.msi",
    "Windows SDK Desktop Headers x86-x86_en-us.msi",
    "Windows SDK Desktop Libs x64-x86_en-us.msi",
    "Windows SDK Desktop Tools x64-x86_en-us.msi",
]


def get(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA)) as r:
        return r.read()


def download(url, dest: Path, sha256=None):
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists() and (sha256 is None or sha_of(dest) == sha256.lower()):
        return dest
    tmp = dest.with_suffix(dest.suffix + ".part")
    with urllib.request.urlopen(urllib.request.Request(url, headers=UA)) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f, 1 << 20)
    if sha256 and sha_of(tmp) != sha256.lower():
        tmp.unlink()
        raise RuntimeError(f"sha256 mismatch for {url}")
    tmp.replace(dest)
    return dest


def sha_of(p: Path):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def vs_manifest():
    channel = json.loads(get(CHANNEL_URL))
    item = next(i for i in channel["channelItems"] if i["id"] == "Microsoft.VisualStudio.Manifests.VisualStudio")
    return json.loads(get(item["payloads"][0]["url"]))


def fetch_msvc(packages):
    by_id = {}
    for p in packages:
        by_id.setdefault(p["id"].lower(), []).append(p)
    vers = sorted(
        {m.group(1) for k in by_id if (m := re.fullmatch(r"microsoft\.vc\.(\d+\.\d+\.\d+\.\d+)\.tools\.hostx64\.targetx64\.base", k))},
        key=lambda v: tuple(map(int, v.split("."))),
    )
    ver = vers[-1]
    print(f"MSVC package version {ver}")
    want = [
        f"microsoft.vc.{ver}.tools.hostx64.targetx64.base",
        f"microsoft.vc.{ver}.tools.hostx64.targetx64.res.base",
        f"microsoft.vc.{ver}.crt.headers.base",
        f"microsoft.vc.{ver}.crt.x64.desktop.base",
        f"microsoft.vc.{ver}.crt.x64.store.base",
        f"microsoft.vc.{ver}.premium.tools.hostx64.targetx64.base",
        f"microsoft.vc.{ver}.pgo.x64.base",
        f"microsoft.vc.{ver}.asan.headers.base",
        f"microsoft.vc.{ver}.asan.x64.base",
    ]
    for pid in want:
        if pid not in by_id:
            print(f"  (not in manifest, skipped) {pid}")
            continue
        pkg = next((p for p in by_id[pid] if p.get("language") in (None, "en-US", "neutral")), by_id[pid][0])
        for pl in pkg.get("payloads", []):
            f = download(pl["url"], DL / "msvc" / pl["fileName"], pl.get("sha256"))
            with zipfile.ZipFile(f) as z:
                for n in z.namelist():
                    if not n.startswith("Contents/") or n.endswith("/"):
                        continue
                    out = MSVC_OUT / urllib.parse.unquote(n[len("Contents/"):])
                    out.parent.mkdir(parents=True, exist_ok=True)
                    with z.open(n) as src, open(out, "wb") as dst:
                        shutil.copyfileobj(src, dst)
            print(f"  ok {pid}")
    return ver


def fetch_sdk(packages):
    sdks = [p for p in packages if re.fullmatch(r"win11sdk_10\.0\.\d+", p["id"].lower())]
    sdk = max(sdks, key=lambda p: int(p["id"].split(".")[-1]))
    print(f"Windows SDK {sdk['id']}")
    payloads = {re.split(r"[\\/]", pl["fileName"])[-1]: pl for pl in sdk["payloads"]}
    msis = []
    for name in SDK_MSIS:
        pl = payloads[name]
        msis.append(download(pl["url"], DL / "sdk" / name, pl.get("sha256")))
    cabs = set()
    for m in msis:
        cabs.update(re.findall(rb"[0-9a-f]{32}\.cab", m.read_bytes()))
    for c in sorted(cabs):
        c = c.decode()
        pl = payloads.get(c)
        if pl:
            download(pl["url"], DL / "sdk" / c, pl.get("sha256"))
    for m in msis:
        # Administrative install = extraction only, nothing registered with Windows.
        subprocess.check_call(["msiexec.exe", "/a", str(m), "/quiet", "/qn", f"TARGETDIR={MSVC_OUT}"])
        print(f"  ok {m.name}")
    for leftover in MSVC_OUT.glob("*.msi"):
        leftover.unlink()
    return sdk["id"].split("_")[1]


def gh_latest(repo, pattern):
    rel = json.loads(get(f"https://api.github.com/repos/{repo}/releases/latest"))
    assets = {a["name"]: a["browser_download_url"] for a in rel["assets"]}
    name = next(n for n in assets if re.fullmatch(pattern, n))
    return rel["tag_name"], name, assets


def fetch_cmake():
    tag, name, assets = gh_latest("Kitware/CMake", r"cmake-[\d.]+-windows-x86_64\.zip")
    shafile = next(n for n in assets if n.endswith("-SHA-256.txt"))
    sums = dict(reversed(l.split()) for l in get(assets[shafile]).decode().splitlines() if l.strip())
    f = download(assets[name], DL / name, sums[name])
    out = ROOT / "cmake"
    shutil.rmtree(out, ignore_errors=True)
    with zipfile.ZipFile(f) as z:
        z.extractall(ROOT / "_cmake_tmp")
    next((ROOT / "_cmake_tmp").iterdir()).rename(out)
    (ROOT / "_cmake_tmp").rmdir()
    print(f"CMake {tag}")


def fetch_ninja():
    tag, name, assets = gh_latest("ninja-build/ninja", r"ninja-win\.zip")
    f = download(assets[name], DL / f"ninja-{tag}.zip")
    with zipfile.ZipFile(f) as z:
        z.extractall(ROOT / "ninja")
    print(f"Ninja {tag}")


def write_env(msvc_ver_dir: Path, sdk_ver: str):
    kits = MSVC_OUT / "Windows Kits" / "10"
    sdkv = next(d.name for d in sorted((kits / "Include").iterdir()) if d.name.startswith(sdk_ver))
    inc = [msvc_ver_dir / "include"] + [kits / "Include" / sdkv / s for s in ("ucrt", "shared", "um", "winrt", "cppwinrt")]
    lib = [msvc_ver_dir / "lib" / "x64", kits / "Lib" / sdkv / "ucrt" / "x64", kits / "Lib" / sdkv / "um" / "x64"]
    path = [msvc_ver_dir / "bin" / "Hostx64" / "x64", kits / "bin" / sdkv / "x64", ROOT / "cmake" / "bin", ROOT / "ninja"]
    j = ";".join
    (ROOT / "env.ps1").write_text(
        "# Dot-source this: . D:\\LightPluginTools\\env.ps1  (affects this shell only)\n"
        f"$env:INCLUDE = '{j(map(str, inc))}'\n"
        f"$env:LIB = '{j(map(str, lib))}'\n"
        f"$env:PATH = '{j(map(str, path))};' + $env:PATH\n"
        f"$env:LIGHTPLUGIN_TOOLS = '{ROOT}'\n",
        encoding="utf-8",
    )
    (ROOT / "env.cmd").write_text(
        "@echo off\r\n"
        f"set INCLUDE={j(map(str, inc))}\r\n"
        f"set LIB={j(map(str, lib))}\r\n"
        f"set PATH={j(map(str, path))};%PATH%\r\n",
        encoding="utf-8",
    )


def main():
    ROOT.mkdir(parents=True, exist_ok=True)
    man = vs_manifest()
    pk = man["packages"]
    fetch_msvc(pk)
    sdk_ver = fetch_sdk(pk)
    fetch_cmake()
    fetch_ninja()
    msvc_dir = max((MSVC_OUT / "VC" / "Tools" / "MSVC").iterdir(), key=lambda d: tuple(map(int, d.name.split("."))))
    write_env(msvc_dir, sdk_ver)
    print(f"done: MSVC {msvc_dir.name}, SDK {sdk_ver}. Dot-source {ROOT / 'env.ps1'}")


if __name__ == "__main__":
    main()
