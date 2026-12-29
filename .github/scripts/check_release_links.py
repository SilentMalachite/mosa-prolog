#!/usr/bin/env python3
"""リリースノート本文からコードスパン・コードブロックを除いて未変換の相対リンクを検出する。"""

import re
import sys
from pathlib import Path

RELATIVE_LINK_RE = re.compile(r"\]\((?!(?:https?://|#|mailto:))")


def fence_run(line: str, ch: str) -> int:
    """CommonMark のフェンス開始記号の長さを返す（開始でなければ 0）。"""
    i = 0
    limit = min(len(line), 4)
    while i < limit and line[i] == " ":
        i += 1
    if i >= 4:
        return 0
    k = 0
    while i + k < len(line) and line[i + k] == ch:
        k += 1
    if k < 3:
        return 0
    # 情報文字列に ` を含む行（1 行の ```code``` 等）はフェンス開始ではなくコードスパンとして扱う。
    if ch == "`" and "`" in line[i + k :]:
        return 0
    return k


def is_fence_close(line: str, ch: str, min_len: int) -> bool:
    """CommonMark のフェンス終了行か判定する。"""
    i = 0
    limit = min(len(line), 4)
    while i < limit and line[i] == " ":
        i += 1
    if i >= 4:
        return False
    k = 0
    while i + k < len(line) and line[i + k] == ch:
        k += 1
    if k < min_len:
        return False
    return line[i + k :].strip(" \t\r") == ""


def strip_code_spans(line: str) -> str:
    """同じ個数のバッククォートで囲まれた同一行内のコードスパンを除く。"""
    out: list[str] = []
    pos = 0
    length = len(line)
    while pos < length:
        if line[pos] != "`":
            out.append(line[pos])
            pos += 1
            continue
        k = 0
        while pos + k < length and line[pos + k] == "`":
            k += 1
        close_at = -1
        j = pos + k
        while j < length:
            if line[j] != "`":
                j += 1
                continue
            r = 0
            while j + r < length and line[j + r] == "`":
                r += 1
            if r == k:
                close_at = j
                break
            j += r
        if close_at >= 0:
            # コードスパンの前後が誤って ]( に結合しないよう空白 1 つに置換する。
            out.append(" ")
            pos = close_at + k
        else:
            out.append(line[pos : pos + k])
            pos += k
    return "".join(out)


def find_relative_links(text: str) -> list[tuple[int, str]]:
    """相対リンクの残る (1始まりの行番号, 元の行) を返す。"""
    bad: list[tuple[int, str]] = []
    fence_ch = ""
    fence_len = 0
    for lineno, raw_line in enumerate(text.splitlines(), start=1):
        line = raw_line.rstrip("\r")
        if fence_ch:
            if is_fence_close(line, fence_ch, fence_len):
                fence_ch = ""
                fence_len = 0
            continue
        n = fence_run(line, "`")
        if n > 0:
            fence_ch = "`"
            fence_len = n
            continue
        n = fence_run(line, "~")
        if n > 0:
            fence_ch = "~"
            fence_len = n
            continue
        if RELATIVE_LINK_RE.search(strip_code_spans(line)):
            bad.append((lineno, line))
    return bad


def main(argv: list[str]) -> int:
    if len(argv) > 2:
        sys.stderr.write(f"usage: {argv[0]} [file]\n")
        return 2
    if len(argv) == 2 and argv[1] != "-":
        text = Path(argv[1]).read_text(encoding="utf-8")
    else:
        text = sys.stdin.read()
    bad = find_relative_links(text)
    for lineno, line in bad:
        print(f"{lineno}: {line}")
    return 1 if bad else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
