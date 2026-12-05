#!/usr/bin/env bash
# Mosa Prolog（mosac / mosa）と SWI-Prolog（swipl -O）のベンチマーク比較を実行し、
# docs/bench.md にそのまま貼れる Markdown 表を標準出力へ出力する。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

MOSA_BIN="${MOSA_BIN:-$REPO_ROOT/build/mosa}"
MOSAC_BIN="${MOSAC_BIN:-$REPO_ROOT/build/mosac}"
SWIPL_BIN="${SWIPL_BIN:-swipl}"
WORK_DIR="${WORK_DIR:-$REPO_ROOT/tests/tmp/bench_compare}"
export MOSA_LIB="${MOSA_LIB:-$REPO_ROOT/lib}"

# 必要な実行ファイル・コマンドが揃っているか確認する。
check_command() {
  local target="$1"
  local label="$2"
  if ! command -v "$target" >/dev/null 2>&1; then
    echo "エラー: ${label} が見つかりません (${target})" >&2
    exit 1
  fi
}

# 実行環境の CPU 名を OS ごとに取得する。
detect_cpu() {
  if [[ "$(uname -s)" == "Darwin" ]]; then
    sysctl -n machdep.cpu.brand_string 2>/dev/null || uname -m
  elif [[ -r /proc/cpuinfo ]]; then
    awk -F: '/^model name[[:space:]]*:/ { gsub(/^[[:space:]]+/, "", $2); print $2; exit }' /proc/cpuinfo || uname -m
  else
    uname -m
  fi
}

# 実行環境の OS 文字列を取得する。
detect_os() {
  if [[ "$(uname -s)" == "Darwin" ]]; then
    echo "macOS $(sw_vers -productVersion) ($(uname -m))"
  else
    uname -srm
  fi
}

# C++ コンパイラの先頭行バージョンを取得する（SIGPIPE 回避のため awk で全行消費する）。
detect_compiler() {
  local candidate
  for candidate in "${MOSA_CXX:-}" "${CXX:-}" clang++ g++ c++; do
    [[ -n "$candidate" ]] || continue
    if command -v "$candidate" >/dev/null 2>&1; then
      "$candidate" --version | awk 'NR == 1 { print }'
      return 0
    fi
  done
  echo "unknown"
}

# 比較対象のベンチマーク 7 本を mosac で事前に Release ビルドする。
build_benchmarks() {
  local name
  rm -rf "$WORK_DIR"
  mkdir -p "$WORK_DIR"
  for name in nrev queens zebra tak deriv crypt bigint; do
    echo "[bench_compare] building ${name}..." >&2
    local build_log
    if ! build_log=$("$MOSAC_BIN" build "$REPO_ROOT/bench/${name}.pl" -o "$WORK_DIR/${name}" 2>&1); then
      echo "$build_log" >&2
      echo "エラー: mosac build に失敗しました (${name}.pl)" >&2
      exit 1
    fi
  done
}

# ウォームアップ 1 回 + 本計測 5 回を回し、環境ヘッダと Markdown 表を出力する。
run_measurements() {
  local cpu_info os_info compiler_info mosa_ver swipl_ver
  cpu_info="$(detect_cpu)"
  os_info="$(detect_os)"
  compiler_info="$(detect_compiler)"
  mosa_ver="$("$MOSA_BIN" --version | awk 'NR == 1 { print }')"
  swipl_ver="$("$SWIPL_BIN" --version | awk 'NR == 1 { print }')"

  REPO_ROOT="$REPO_ROOT" \
  MOSA_BIN="$MOSA_BIN" \
  SWIPL_BIN="$SWIPL_BIN" \
  WORK_DIR="$WORK_DIR" \
  CPU_INFO="$cpu_info" \
  OS_INFO="$os_info" \
  COMPILER_INFO="$compiler_info" \
  MOSA_VER="$mosa_ver" \
  SWIPL_VER="$swipl_ver" \
  python3 - <<'PY'
import os
import subprocess
import sys
import time

# ベンチマーク一覧（表示名, ファイル名基底, 反復回数 N）
BENCHMARKS = [
    ("`nrev`", "nrev", 20000),
    ("`queens`", "queens", 80),
    ("`zebra`", "zebra", 120),
    ("`tak`", "tak", 100),
    ("`deriv`", "deriv", 30000),
    ("`crypt`", "crypt", 300),
    ("`bigint`", "bigint", 12),
    ("`nrev` (startup + `check`)", "nrev", 1),
]


def measure_median_us(cmd, cwd):
    """ウォームアップ 1 回と本計測 5 回を実行し、壁時計時間（マイクロ秒）の中央値を返す。"""
    res = subprocess.run(cmd, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    if res.returncode != 0:
        err = res.stderr.decode("utf-8", errors="replace").strip()
        raise RuntimeError(f"command failed ({res.returncode}): {' '.join(cmd)}\n{err}")

    samples = []
    for _ in range(5):
        t0 = time.perf_counter_ns()
        res = subprocess.run(cmd, cwd=cwd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        t1 = time.perf_counter_ns()
        if res.returncode != 0:
            err = res.stderr.decode("utf-8", errors="replace").strip()
            raise RuntimeError(f"command failed ({res.returncode}): {' '.join(cmd)}\n{err}")
        samples.append((t1 - t0 + 500) // 1000)

    samples.sort()
    return samples[len(samples) // 2]


def round_ms(micros):
    """src/machine/bench.cpp と同じ規則でマイクロ秒をミリ秒に丸める。"""
    return (micros + 500) // 1000


def format_ratio(numer_us, denom_us):
    """小数 1 桁の倍率表記を返す（ゼロ除算回避のため分母は最低 1 us）。"""
    divisor = max(denom_us, 1)
    tenths = (numer_us * 10 + divisor // 2) // divisor
    return f"{tenths // 10}.{tenths % 10}×"


def main():
    repo_root = os.environ["REPO_ROOT"]
    mosa_bin = os.environ["MOSA_BIN"]
    swipl_bin = os.environ["SWIPL_BIN"]
    work_dir = os.environ["WORK_DIR"]

    rows = []
    for label, name, count in BENCHMARKS:
        pl_path = os.path.join(repo_root, "bench", f"{name}.pl")
        mosac_exe = os.path.join(work_dir, name)
        count_str = str(count)

        print(f"[bench_compare] measuring {name} (N={count})...", file=sys.stderr, flush=True)
        mosac_us = measure_median_us([mosac_exe, count_str], repo_root)
        swipl_us = measure_median_us([swipl_bin, "-q", "-O", pl_path, "--", count_str], repo_root)
        mosa_us = measure_median_us([mosa_bin, pl_path, "--", count_str], repo_root)

        ratio = format_ratio(swipl_us, mosac_us)
        rows.append(
            f"| {label} | {count} | {round_ms(mosac_us)} | {round_ms(swipl_us)} | {round_ms(mosa_us)} | {ratio} |"
        )

    print(f"- **Environment:** {os.environ['CPU_INFO']}, {os.environ['OS_INFO']}, {os.environ['COMPILER_INFO']}")
    print(f"- **Versions:** `{os.environ['MOSA_VER']}` / `{os.environ['SWIPL_VER']}` (`swipl -q -O`)")
    print(
        "- **Protocol:** warmup 1 + median of 5 runs (wall-clock ms; pre-built Release binary for `mosac`, excluding compile time)"
    )
    print()
    print("| Program | N | `mosac` (ms) | `swipl -O` (ms) | `mosa` (ms) | `swipl -O` / `mosac` |")
    print("| --- | ---: | ---: | ---: | ---: | ---: |")
    for row in rows:
        print(row)


if __name__ == "__main__":
    main()
PY
}

main() {
  check_command "$MOSA_BIN" "mosa"
  check_command "$MOSAC_BIN" "mosac"
  check_command "$SWIPL_BIN" "swipl"
  check_command "python3" "python3"

  build_benchmarks
  run_measurements
}

main "$@"
