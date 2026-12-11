#!/usr/bin/env python3
"""在 GitHub 上创建 / 更新 Release，并上传固件附件。

用法:
    export GITHUB_TOKEN=ghp_xxx
    python tools/publish_release.py v2.6.0            # 新建
    python tools/publish_release.py v2.6.0 --update   # 已存在则更新正文

发布正文从 docs/releases/vX.Y.Z.md 读取，附件从 release/fish-vX.Y.Z-*.bin 读取。
仓库地址自动从 git remote origin 解析，不用手填。
"""

import argparse
import json
import os
import pathlib
import re
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
API = "https://api.github.com"
UPLOAD_API = "https://uploads.github.com"


def die(message):
    sys.exit(f"中止: {message}")


def token():
    value = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if not value:
        die("没有找到 GITHUB_TOKEN 或 GH_TOKEN 环境变量")
    return value


def repo_slug():
    """从 git remote 解析出 owner/repo，支持 SSH 和 HTTPS 两种写法。"""
    url = subprocess.run(
        ["git", "remote", "get-url", "origin"], cwd=ROOT,
        capture_output=True, text=True,
    ).stdout.strip()
    match = re.search(r"[:/]([^/:]+)/([^/]+?)(?:\.git)?$", url)
    if not match:
        die(f"解析不出仓库地址: {url}")
    return f"{match.group(1)}/{match.group(2)}"


def call(method, url, headers, payload=None, raw=None):
    """发一个请求，返回 (状态码, 解析后的 JSON 或 None)。"""
    data = None
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["Content-Type"] = "application/json"
    elif raw is not None:
        data = raw
        headers["Content-Type"] = "application/octet-stream"

    request = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(request, timeout=120) as response:
            body = response.read()
            return response.status, (json.loads(body) if body else None)
    except urllib.error.HTTPError as error:
        detail = error.read().decode("utf-8", "replace")
        return error.code, {"raw": detail}
    except urllib.error.URLError as error:
        die(f"网络请求失败: {error.reason}")


def main():
    parser = argparse.ArgumentParser(description="创建或更新 GitHub Release")
    parser.add_argument("tag", help="标签，例如 v2.6.0")
    parser.add_argument("--update", action="store_true", help="Release 已存在时改为更新正文")
    parser.add_argument("--no-assets", action="store_true", help="不传附件，只建 Release")
    args = parser.parse_args()

    tag = args.tag if args.tag.startswith("v") else f"v{args.tag}"
    slug = repo_slug()
    version = tag.lstrip("v")

    notes_path = ROOT / "docs" / "releases" / f"{tag}.md"
    if not notes_path.exists():
        die(f"找不到发布正文 {notes_path.relative_to(ROOT)}，先写它")
    body = notes_path.read_text(encoding="utf-8")

    headers = {
        "Authorization": f"Bearer {token()}",
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "cyber-fish-release",
    }

    print(f"仓库 {slug}  版本 {tag}")

    # ---- 创建或更新 ----
    status, payload = call(
        "POST", f"{API}/repos/{slug}/releases", dict(headers),
        payload={"tag_name": tag, "name": tag, "body": body,
                 "draft": False, "prerelease": False},
    )

    if status == 201:
        release = payload
        print(f"已创建 Release: {release['html_url']}")
    elif status == 422 and args.update:
        print("Release 已存在，改为更新正文")
        status, found = call("GET", f"{API}/repos/{slug}/releases/tags/{tag}", dict(headers))
        if status != 200:
            die(f"查不到 release {tag}: {found}")
        status, release = call(
            "PATCH", f"{API}/repos/{slug}/releases/{found['id']}", dict(headers),
            payload={"body": body, "name": tag},
        )
        if status not in (200, 201):
            die(f"更新失败: {release}")
        print(f"已更新: {release['html_url']}")
    elif status == 422:
        die("Release 已存在。加 --update 可以只更新正文")
    else:
        die(f"创建失败 HTTP {status}\n{payload.get('raw', '')[:500]}")

    # ---- 上传附件 ----
    if args.no_assets:
        print("跳过附件上传")
        return

    assets = sorted((ROOT / "release").glob(f"fish-{tag}-*.bin"))
    if not assets:
        print(f"没找到 release/fish-{tag}-*.bin，跳过附件")
        return

    current = {asset["name"] for asset in release.get("assets", [])}
    for path in assets:
        if path.name in current:
            print(f"  已存在，跳过 {path.name}")
            continue
        data = path.read_bytes()
        status, result = call(
            "POST",
            f"{UPLOAD_API}/repos/{slug}/releases/{release['id']}/assets"
            f"?name={urllib.parse.quote(path.name)}",
            dict(headers),
            raw=data,
        )
        if status == 201:
            print(f"  已上传 {path.name}  ({len(data) / 1024:.0f} KB)")
        else:
            print(f"  上传失败 {path.name}: HTTP {status} {result}")


if __name__ == "__main__":
    main()
