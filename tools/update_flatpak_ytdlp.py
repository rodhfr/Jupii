#!/usr/bin/env python3
"""Refresh the Flatpak's pinned yt-dlp and JavaScript dependencies."""
import argparse
import json
import re
from pathlib import Path
from urllib.request import urlopen


def metadata(url):
    with urlopen(url, timeout=20) as response:
        return json.load(response)


def wheel(release):
    artifact, = [
        item for item in release["urls"]
        if item["filename"].endswith("-py3-none-any.whl") and not item["yanked"]
    ]
    return (
        f'  - type: file\n    url: {artifact["url"]}\n'
        f'    sha256: {artifact["digests"]["sha256"]}\n'
    )


def replace_module(manifest, name, module):
    pattern = rf"(?ms)^- name: {re.escape(name)}\n.*?(?=^- name: |\Z)"
    result, count = re.subn(pattern, lambda _: module, manifest)
    if count != 1:
        raise ValueError(f"Expected exactly one Flatpak module named {name}")
    return result


def refresh(manifest):
    release = metadata("https://api.github.com/repos/yt-dlp/yt-dlp/releases/latest")
    version = release["tag_name"]
    ytdlp = metadata(f"https://pypi.org/pypi/yt-dlp/{version}/json")
    requirements = ytdlp["info"]["requires_dist"]
    ejs, = {
        match[1] for requirement in requirements
        if (match := re.match(r"^yt-dlp-ejs==([\d.]+)(?:;|$)", requirement))
    }
    deno, = {
        match[1] for requirement in requirements
        if (match := re.match(r"^deno==([\d.]+)(?:;|$)", requirement))
    }
    ejs_release = metadata(f"https://pypi.org/pypi/yt-dlp-ejs/{ejs}/json")
    ytdlp_module = (
        "- name: python3-yt_dlp\n"
        "  buildsystem: simple\n"
        "  build-commands:\n"
        '  - pip3 install --verbose --exists-action=i --no-index --find-links="file://${PWD}"\n'
        f'    --prefix=${{FLATPAK_DEST}} "yt_dlp=={version}" "yt-dlp-ejs=={ejs}" --no-build-isolation\n'
        "  sources:\n" + wheel(ytdlp) + wheel(ejs_release) + "\n"
    )

    release = metadata(f"https://api.github.com/repos/denoland/deno/releases/tags/v{deno}")
    deno_module = (
        "- name: deno\n"
        "  buildsystem: simple\n"
        "  build-commands:\n"
        "    - install -Dt /app/bin deno\n"
        "  sources:\n"
    )
    for arch in ("x86_64", "aarch64"):
        asset, = [item for item in release["assets"] if item["name"] == f"deno-{arch}-unknown-linux-gnu.zip"]
        digest = asset["digest"]
        if not re.fullmatch(r"sha256:[0-9a-f]{64}", digest or ""):
            raise ValueError(f"Invalid Deno checksum for {arch}")
        deno_module += (
            f'    - type: archive\n      url: {asset["browser_download_url"]}\n'
            f"      sha256: {digest[7:]}\n      only-arches:\n        - {arch}\n"
        )
    print(f"yt-dlp {version}, yt-dlp-ejs {ejs}, Deno {deno}")
    return replace_module(replace_module(manifest, "python3-yt_dlp", ytdlp_module), "deno", deno_module)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Check for updates without editing the manifest")
    args = parser.parse_args()
    path = Path(__file__).resolve().parents[1] / "flatpak" / "python3-modules.yaml"
    current = path.read_text()
    updated = refresh(current)
    if updated == current:
        print("Flatpak dependencies are up to date.")
    elif args.check:
        print("Flatpak dependencies need updating.")
        return 1
    else:
        temporary = path.with_suffix(".yaml.tmp")
        temporary.write_text(updated)
        temporary.replace(path)
        print("Updated Flatpak dependency pins.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
