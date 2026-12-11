#!/usr/bin/env python3
"""发布助手：同步版本号、写 CHANGELOG 骨架、提交并打 tag。

用法:
    python tools/release.py 2.7.0 "新增珊瑚礁场景"
    python tools/release.py 2.7.0 --dry-run        # 只看要改什么，不动文件

做四件事:
    1. 改 src/config.h 里的 ProductVersion，保证和 tag 一致
    2. 在 CHANGELOG.md 顶部插入新条目骨架
    3. git commit
    4. git tag -a

不做 push，也不建 GitHub Release——远端操作留给人来做。
"""

import argparse
import datetime
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
CONFIG = ROOT / "src" / "config.h"
CHANGELOG = ROOT / "CHANGELOG.md"
VERSION_RE = re.compile(r'ProductVersion\[\]\s*=\s*"v?([0-9]+\.[0-9]+\.[0-9]+)";')


def git(*args, capture=False):
    """跑一条 git 命令，失败就退出。"""
    result = subprocess.run(
        ["git", *args], cwd=ROOT, text=True,
        capture_output=True if capture else False,
    )
    if result.returncode != 0:
        detail = (result.stderr or result.stdout or "").strip()
        sys.exit(f"git {' '.join(args)} 失败: {detail}")
    return result.stdout.strip() if capture else ""


def fail(message):
    sys.exit(f"中止: {message}")


def main():
    parser = argparse.ArgumentParser(description="准备一次发布")
    parser.add_argument("version", help="新版本号，例如 2.7.0")
    parser.add_argument("title", nargs="?", default="", help="一句话描述本次发布")
    parser.add_argument("--dry-run", action="store_true", help="只打印改动，不落盘不提交")
    args = parser.parse_args()

    version = args.version.lstrip("v")
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        fail(f"版本号格式不对: {args.version}（要 X.Y.Z）")

    # ---- 前置检查 ----
    branch = git("rev-parse", "--abbrev-ref", "HEAD", capture=True)
    if branch != "main":
        fail(f"当前在 {branch} 分支，发布必须在 main 上")

    dirty = git("status", "--porcelain", capture=True)
    if dirty:
        fail("工作区有未提交的改动，先提交或 stash 再看：\n" + dirty)

    if git("tag", "--list", f"v{version}", capture=True):
        fail(f"tag v{version} 已存在")

    # ---- 读取当前版本 ----
    config_text = CONFIG.read_text(encoding="utf-8")
    match = VERSION_RE.search(config_text)
    if not match:
        fail("src/config.h 里找不到 ProductVersion，格式可能变了")
    current = match.group(1)
    print(f"版本: v{current} → v{version}")

    # ---- 改 config.h ----
    new_config = VERSION_RE.sub(f'ProductVersion[] = "v{version}";', config_text)

    # ---- 插 CHANGELOG 骨架 ----
    changelog_text = CHANGELOG.read_text(encoding="utf-8")
    today = datetime.date.today().isoformat()
    title = args.title or "（一句话说清这次发布的核心变化）"
    entry = (
        f"## v{version} — {today}\n\n"
        f"**{title}**\n\n"
        "### 新增\n- \n\n"
        "### 变更\n- \n\n"
        "### 修复\n- \n\n"
    )
    # 插在第一个历史条目之前，保持「新的在上」
    marker = re.search(r"^## v[0-9]", changelog_text, re.MULTILINE)
    if marker:
        new_changelog = changelog_text[:marker.start()] + entry + changelog_text[marker.start():]
    else:
        new_changelog = changelog_text.rstrip() + "\n\n" + entry

    if args.dry_run:
        print("\n--- src/config.h ---")
        print(f'  ProductVersion[] = "v{version}";   (原 v{current})')
        print("\n--- CHANGELOG.md 将插入 ---")
        print(entry)
        print("dry-run，未写入任何文件")
        return

    CONFIG.write_text(new_config, encoding="utf-8")
    CHANGELOG.write_text(new_changelog, encoding="utf-8")

    # ---- 提交并打 tag ----
    git("add", str(CONFIG.relative_to(ROOT)), str(CHANGELOG.relative_to(ROOT)))
    git("commit", "-m", f"chore(release): v{version}")
    git("tag", "-a", f"v{version}", "-m", f"v{version}\n\n{title}")

    print(f"\n已提交并打上 tag v{version}")
    print("接下来手动做：")
    print("  1. 补全 CHANGELOG.md 里的小节（现在是空骨架），然后 git commit --amend 不需要，")
    print("     直接 git add CHANGELOG.md && git commit -m 'docs: 补全 v{} 更新日志'".format(version))
    print("  2. 编译烧录，过一遍 docs/RELEASING.md 的回归清单")
    print("  3. git push origin main && git push origin v{}".format(version))
    print("  4. 在 GitHub 建 Release，附 release/fish-v{}-full.bin".format(version))


if __name__ == "__main__":
    main()
