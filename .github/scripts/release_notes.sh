#!/usr/bin/env bash
# CHANGELOG.md の「## <版>」の節の本文を標準出力に書く（リリース 0.1.0 Task 10）。本文は見出しの次の行から次の「## 」の
# 見出しの前までで、見出しの行は Release の題名と重なるので入れない。release.yml の release ジョブが下書きの Release の
# 本文にし、linux ジョブがタグの実行の最初に同じ取り出しを試す。1 つのファイルにするのは、早い確かめと本文の取り出しが
# 同じ規則で節を探すようにするため（3 つのビルドの後で初めて節が無いと分かることがないように）。
# 節が無いか、空白しか無ければ 1 で終わる。本文の無い Release を作らないため。
# 節の中の相対のリンク（docs/manual/… など）は、そのタグの木の GitHub の URL に書き換える（リリース 0.1.0 Task 11 修正 1）。
# Release のページでは相対のリンクが開けないため。CHANGELOG.md そのものは、パッケージの中でリンクが通るよう相対のままにする。
# 使い方: bash .github/scripts/release_notes.sh <版> [CHANGELOG のパス（既定は CHANGELOG.md）]
set -euo pipefail

if [ "$#" -lt 1 ] || [ "$#" -gt 2 ] || [ -z "$1" ]; then
  echo "usage: $0 <version> [CHANGELOG.md]" >&2
  exit 2
fi
version=$1
changelog=${2:-CHANGELOG.md}
if [ ! -f "$changelog" ]; then
  echo "release_notes: $changelog does not exist" >&2
  exit 1
fi

# 見出しは「## 0.1.0 (2026-11-10)」の形なので、欄で比べる（正規表現にすると版の . が任意の 1 字になる）。
if ! section=$(awk -v version="$version" '
    $1 == "##" && $2 == version { found = 1; next }
    found && /^## / { exit }
    found { print }
    END { if (!found) exit 1 }
  ' "$changelog"); then
  echo "release_notes: $changelog has no '## $version' section" >&2
  exit 1
fi
if [[ ! $section =~ [^[:space:]] ]]; then
  echo "release_notes: the '## $version' section of $changelog is empty" >&2
  exit 1
fi

# 「](先)」の先が http://、https://、#、mailto: のどれでもなければ、タグの木の URL を前に付ける。] ( ) を角括弧で
# 書くのは、\] や \( の意味が awk の実装で違いうるため（ランナーは mawk、手元の macOS は BSD awk）。
# コードスパン（同じ個数のバッククォートで囲まれた区間）とフェンスコードブロック内は書き換えない。
base="https://github.com/SilentMalachite/mosa-prolog/blob/v${version}/"
section=$(printf '%s\n' "$section" | awk -v base="$base" '
  function fence_run(line, ch,    i, len, k, rest) {
    len = length(line)
    i = 1
    while (i <= len && i <= 4 && substr(line, i, 1) == " ") i++
    if (i > 4) return 0
    k = 0
    while (i + k <= len && substr(line, i + k, 1) == ch) k++
    if (k < 3) return 0
    # 情報文字列に ` を含む行（1 行の ```code``` 等）はフェンス開始ではなくインラインコードスパンへ回す。
    if (ch == "`") {
      rest = substr(line, i + k)
      if (index(rest, "`") > 0) return 0
    }
    return k
  }
  function is_fence_close(line, ch, min_len,    i, len, k, rest) {
    len = length(line)
    i = 1
    while (i <= len && i <= 4 && substr(line, i, 1) == " ") i++
    if (i > 4) return 0
    k = 0
    while (i + k <= len && substr(line, i + k, 1) == ch) k++
    if (k < min_len) return 0
    rest = substr(line, i + k)
    return rest ~ /^[ \t\r]*$/
  }
  function rewrite_links(seg,    out, target) {
    out = ""
    while (match(seg, /[]][(][^)]*[)]/)) {
      target = substr(seg, RSTART + 2, RLENGTH - 3)
      if (target !~ /^(http:\/\/|https:\/\/|#|mailto:)/) target = base target
      out = out substr(seg, 1, RSTART - 1) "](" target ")"
      seg = substr(seg, RSTART + RLENGTH)
    }
    return out seg
  }
  function find_closing_ticks(line, start, tick_len,    len, j, r) {
    len = length(line)
    j = start
    while (j <= len) {
      if (substr(line, j, 1) != "`") {
        j++
        continue
      }
      r = 0
      while (j + r <= len && substr(line, j + r, 1) == "`") r++
      if (r == tick_len) return j
      j += r
    }
    return 0
  }
  function rewrite_line(line,    len, pos, plain, out, k, close_at) {
    len = length(line)
    pos = 1
    plain = ""
    out = ""
    while (pos <= len) {
      if (substr(line, pos, 1) != "`") {
        plain = plain substr(line, pos, 1)
        pos++
        continue
      }
      k = 0
      while (pos + k <= len && substr(line, pos + k, 1) == "`") k++
      close_at = find_closing_ticks(line, pos + k, k)
      if (close_at > 0) {
        out = out rewrite_links(plain) substr(line, pos, close_at + k - pos)
        plain = ""
        pos = close_at + k
      } else {
        plain = plain substr(line, pos, k)
        pos += k
      }
    }
    return out rewrite_links(plain)
  }
  {
    if (fence_ch != "") {
      print $0
      if (is_fence_close($0, fence_ch, fence_len)) {
        fence_ch = ""
        fence_len = 0
      }
      next
    }
    n = fence_run($0, "`")
    if (n > 0) {
      fence_ch = "`"
      fence_len = n
      print $0
      next
    }
    n = fence_run($0, "~")
    if (n > 0) {
      fence_ch = "~"
      fence_len = n
      print $0
      next
    }
    print rewrite_line($0)
  }
')
printf '%s\n' "$section"
