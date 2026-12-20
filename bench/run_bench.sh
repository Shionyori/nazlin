#!/usr/bin/env bash
#
# 性能基准入口：构建 Release 版本并运行指定 suite
#
# 用法:
#   bench/run_bench.sh [http|tcp|micro] [选项]
#
# 选项:
#   --runs N              每个场景重复次数，取中位数（默认 3）
#   --duration-ms N       测量时长（HTTP/TCP 默认 2000，micro 默认 300）
#   --warmup-ms N         预热时长（HTTP/TCP 默认 500）
#   --record NAME         保存到 bench/results/<suite>/NAME.md 和 NAME.tsv
#   --compare NAME|PATH   与同一 suite 目录下的结果对比，或直接传文件路径
#   --port N              服务端端口（默认 18080）
#   -h, --help
#
# 环境变量:
#   BUILD_DIR, SERVER_CPUS, CLIENT_CPUS

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ORIGINAL_ARGS="$*"
BUILD_DIR="${BUILD_DIR:-$ROOT/build-bench}"
SERVER_CPUS="${SERVER_CPUS:-0-7}"
CLIENT_CPUS="${CLIENT_CPUS:-8-23}"
RESULTS_DIR="$ROOT/bench/results"

SUITE=""
RUNS=3
DURATION_MS=""
WARMUP_MS=500
PORT="${PORT:-18080}"
RECORD_NAME=""
COMPARE_TARGET=""

WORK_DIR=""
srv_pid=""
CASE_INDEX=0
CASE_TOTAL=0

die() {
    printf 'error: %s\n' "$*" >&2
    exit 2
}

usage() {
    awk 'NR == 1 { next } /^#/ { sub(/^# ?/, ""); print; next } { exit }' "${BASH_SOURCE[0]}"
}

need_value() {
    [[ $# -ge 2 && -n "$2" ]] || die "missing value for $1"
}

parse_args() {
    while [[ $# -gt 0 ]]; do
        case "$1" in
            http|tcp|micro)
                [[ -z "$SUITE" ]] || die "suite specified more than once"
                SUITE="$1"
                shift
                ;;
            --runs)
                need_value "$@"
                RUNS="$2"
                shift 2
                ;;
            --duration-ms)
                need_value "$@"
                DURATION_MS="$2"
                shift 2
                ;;
            --warmup-ms)
                need_value "$@"
                WARMUP_MS="$2"
                shift 2
                ;;
            --port)
                need_value "$@"
                PORT="$2"
                shift 2
                ;;
            --record)
                need_value "$@"
                RECORD_NAME="$2"
                shift 2
                ;;
            --compare)
                need_value "$@"
                COMPARE_TARGET="$2"
                shift 2
                ;;
            -h|--help)
                usage
                exit 0
                ;;
            *)
                die "unknown argument: $1"
                ;;
        esac
    done
}

validate_args() {
    if [[ -z "$SUITE" ]]; then
        printf 'error: missing suite: expected http, tcp, or micro\n\n' >&2
        usage >&2
        exit 2
    fi
    [[ "$RUNS" =~ ^[1-9][0-9]*$ ]] || die "--runs must be a positive integer"
    [[ "$WARMUP_MS" =~ ^[0-9]+$ ]] || die "--warmup-ms must be a non-negative integer"
    if ! [[ "$PORT" =~ ^[0-9]+$ ]] || (( PORT < 1 || PORT > 65535 )); then
        die "--port must be between 1 and 65535"
    fi

    if [[ -z "$DURATION_MS" ]]; then
        if [[ "$SUITE" == "micro" ]]; then
            DURATION_MS=300
        else
            DURATION_MS=2000
        fi
    fi
    [[ "$DURATION_MS" =~ ^[1-9][0-9]*$ ]] || die "--duration-ms must be a positive integer"
}

build_benchmarks() {
    printf 'Building benchmarks ... ' >&2
    cmake -S "$ROOT" -B "$BUILD_DIR" \
        -DCMAKE_BUILD_TYPE=Release \
        -DNL_BUILD_BENCH=ON \
        -DNL_BUILD_TESTS=OFF \
        -G Ninja >/dev/null
    cmake --build "$BUILD_DIR" -j >/dev/null
    printf 'done\n' >&2

    HTTP_SERVER_BIN="$BUILD_DIR/bench/http_server_bench"
    HTTP_LOADGEN_BIN="$BUILD_DIR/bench/http_loadgen_bench"
    TCP_SERVER_BIN="$BUILD_DIR/bench/tcp_echo_server_bench"
    TCP_LOADGEN_BIN="$BUILD_DIR/bench/tcp_loadgen_bench"
    MICRO_BIN="$BUILD_DIR/bench/micro_bench"
}

init_workdir() {
    WORK_DIR="$(mktemp -d)"
    RAW_RESULTS="$WORK_DIR/raw.tsv"
    SUMMARY_RESULTS="$WORK_DIR/summary.tsv"
    GROUP_RESULTS="$WORK_DIR/group.tsv"
    COMPARE_TSV="$WORK_DIR/compare.tsv"
    : >"$RAW_RESULTS"
}

cleanup() {
    if [[ -n "$srv_pid" ]]; then
        kill "$srv_pid" 2>/dev/null || true
        wait "$srv_pid" 2>/dev/null || true
    fi
    if [[ -n "$WORK_DIR" ]]; then
        rm -rf "$WORK_DIR"
    fi
}

median_stream() {
    sort -n | awk '
        { a[NR] = $1 }
        END {
            if (NR == 0) { print 0; exit }
            if (NR % 2 == 1) {
                printf "%.2f\n", a[(NR + 1) / 2]
            } else {
                printf "%.2f\n", (a[NR / 2] + a[NR / 2 + 1]) / 2
            }
        }'
}

median_of_column() {
    local file="$1"
    local col="$2"
    awk -F'\t' -v c="$col" '{print $c}' "$file" | median_stream
}

start_server() {
    local threads="$1"
    local keepalive_ms="$2"

    rm -f "$WORK_DIR/srv.out" "$WORK_DIR/srv.err"
    if [[ "$SUITE" == "tcp" ]]; then
        taskset -c "$SERVER_CPUS" "$TCP_SERVER_BIN" \
            --port "$PORT" \
            --threads "$threads" \
            --idle-ms "$keepalive_ms" \
            >"$WORK_DIR/srv.out" 2>"$WORK_DIR/srv.err" &
    else
        taskset -c "$SERVER_CPUS" "$HTTP_SERVER_BIN" \
            --port "$PORT" \
            --threads "$threads" \
            --keepalive-ms "$keepalive_ms" \
            --request-timeout-ms 10000 \
            >"$WORK_DIR/srv.out" 2>"$WORK_DIR/srv.err" &
    fi
    srv_pid=$!

    for _ in $(seq 1 200); do
        [[ -s "$WORK_DIR/srv.out" ]] && break
        sleep 0.02
    done
    if [[ ! -s "$WORK_DIR/srv.out" ]]; then
        cat "$WORK_DIR/srv.err" >&2 || true
        die "server failed to start"
    fi
}

stop_server() {
    if [[ -n "$srv_pid" ]]; then
        kill "$srv_pid" 2>/dev/null || true
        wait "$srv_pid" 2>/dev/null || true
        srv_pid=""
    fi
}

run_loadgen() {
    local conns="$1"
    local pipeline="$2"
    local payload="$3"

    if [[ "$SUITE" == "tcp" ]]; then
        taskset -c "$CLIENT_CPUS" "$TCP_LOADGEN_BIN" \
            --port "$PORT" \
            --conns "$conns" \
            --pipeline "$pipeline" \
            --payload-bytes "$payload" \
            --duration-ms "$DURATION_MS" \
            --warmup-ms "$WARMUP_MS"
    else
        taskset -c "$CLIENT_CPUS" "$HTTP_LOADGEN_BIN" \
            --port "$PORT" \
            --conns "$conns" \
            --pipeline "$pipeline" \
            --duration-ms "$DURATION_MS" \
            --warmup-ms "$WARMUP_MS"
    fi
}

parse_loadgen_output() {
    local out="$1"
    if ! [[ "$out" =~ errors=([0-9]+).*rps=([0-9.]+)\ MB/s=([0-9.]+).*p50=([0-9]+)\ p90=([0-9]+)\ p99=([0-9]+)\ max=([0-9]+).*client_cpu=([0-9.]+)s ]]; then
        die "failed to parse loadgen output: $out"
    fi

    PARSED_ERRORS="${BASH_REMATCH[1]}"
    PARSED_RPS="${BASH_REMATCH[2]}"
    PARSED_MBPS="${BASH_REMATCH[3]}"
    PARSED_P50="${BASH_REMATCH[4]}"
    PARSED_P90="${BASH_REMATCH[5]}"
    PARSED_P99="${BASH_REMATCH[6]}"
    PARSED_MAX="${BASH_REMATCH[7]}"
    PARSED_CLIENT_CPU="${BASH_REMATCH[8]}"

    [[ "$PARSED_ERRORS" == "0" ]] || die "loadgen reported $PARSED_ERRORS errors"
}

run_net_sample() {
    local scenario="$1"
    local threads="$2"
    local keepalive_ms="$3"
    local pipeline="$4"
    local conns="$5"
    local payload="$6"

    start_server "$threads" "$keepalive_ms"

    local t0 t1
    t0="$(awk '{print $14+$15}' "/proc/$srv_pid/stat")"
    local out
    if ! out="$(run_loadgen "$conns" "$pipeline" "$payload")"; then
        stop_server
        die "loadgen failed for $scenario"
    fi
    t1="$(awk '{print $14+$15}' "/proc/$srv_pid/stat")"
    stop_server

    parse_loadgen_output "$out"

    local wall scpu
    wall="$(awk -v w="$WARMUP_MS" -v d="$DURATION_MS" 'BEGIN { print (w + d) / 1000 }')"
    scpu="$(awk -v a="$t0" -v b="$t1" -v hz="$HZ" -v w="$wall" \
        'BEGIN { printf "%.0f", (b - a) / hz / w * 100 }')"

    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$scenario" "$threads" "$keepalive_ms" "$pipeline" "$conns" \
        "$PARSED_RPS" "$PARSED_P50" "$PARSED_P90" "$PARSED_P99" \
        "$PARSED_MAX" "$PARSED_MBPS" "$scpu" "$PARSED_CLIENT_CPU" \
        >>"$RAW_RESULTS"
}

scenario_name() {
    local threads="$1"
    local keepalive_ms="$2"
    local pipeline="$3"
    local conns="$4"
    local payload="$5"

    if [[ "$SUITE" == "tcp" ]]; then
        printf 'T%s_IDLE%s_P%s_C%s_B%s' "$threads" "$keepalive_ms" "$pipeline" "$conns" "$payload"
    else
        printf 'T%s_KA%s_P%s_C%s' "$threads" "$keepalive_ms" "$pipeline" "$conns"
    fi
}

run_net_case() {
    local threads="$1"
    local keepalive_ms="$2"
    local pipeline="$3"
    local conns="$4"
    local payload="${5:-64}"
    local scenario
    scenario="$(scenario_name "$threads" "$keepalive_ms" "$pipeline" "$conns" "$payload")"

    CASE_INDEX=$((CASE_INDEX + 1))
    printf '  [%d/%d] %s\n' "$CASE_INDEX" "$CASE_TOTAL" "$scenario" >&2

    local i
    for ((i = 1; i <= RUNS; ++i)); do
        run_net_sample "$scenario" "$threads" "$keepalive_ms" "$pipeline" "$conns" "$payload"
    done

    awk -F'\t' -v s="$scenario" '$1 == s' "$RAW_RESULTS" >"$GROUP_RESULTS"

    local rps p50 p90 p99 maxv mbps scpu ccpu
    rps="$(median_of_column "$GROUP_RESULTS" 6)"
    p50="$(median_of_column "$GROUP_RESULTS" 7)"
    p90="$(median_of_column "$GROUP_RESULTS" 8)"
    p99="$(median_of_column "$GROUP_RESULTS" 9)"
    maxv="$(median_of_column "$GROUP_RESULTS" 10)"
    mbps="$(median_of_column "$GROUP_RESULTS" 11)"
    scpu="$(median_of_column "$GROUP_RESULTS" 12)"
    ccpu="$(median_of_column "$GROUP_RESULTS" 13)"

    printf -v rps '%.0f' "$rps"
    printf -v p50 '%.0f' "$p50"
    printf -v p90 '%.0f' "$p90"
    printf -v p99 '%.0f' "$p99"
    printf -v maxv '%.0f' "$maxv"
    printf -v mbps '%.2f' "$mbps"
    printf -v scpu '%.0f' "$scpu"
    printf -v ccpu '%.2f' "$ccpu"

    printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
        "$scenario" "$threads" "$keepalive_ms" "$pipeline" "$conns" \
        "$rps" "$p50" "$p90" "$p99" "$maxv" "$mbps" "$scpu" "$ccpu" \
        >>"$SUMMARY_RESULTS"
}

run_http_suite() {
    CASE_TOTAL=5
    CASE_INDEX=0
    printf '[http] running %d scenarios, %d runs each\n' "$CASE_TOTAL" "$RUNS" >&2
    run_net_case 0 60000 1 32
    run_net_case 0 60000 8 32
    run_net_case 0 60000 64 32
    run_net_case 4 60000 64 32
    run_net_case 0 0 1 32
}

run_tcp_suite() {
    CASE_TOTAL=5
    CASE_INDEX=0
    printf '[tcp] running %d scenarios, %d runs each\n' "$CASE_TOTAL" "$RUNS" >&2
    run_net_case 0 60000 1 1 64
    run_net_case 0 60000 1 32 64
    run_net_case 0 60000 1 32 1024
    run_net_case 4 60000 1 32 1024
    run_net_case 0 0 1 32 1024
}

run_micro_suite() {
    printf '[micro] running suite, %d runs\n' "$RUNS" >&2
    local i
    for ((i = 1; i <= RUNS; ++i)); do
        "$MICRO_BIN" --duration-ms "$DURATION_MS" >>"$RAW_RESULTS"
    done

    local names name ns mops
    names="$(awk -F'\t' '!seen[$1]++ {print $1}' "$RAW_RESULTS")"
    while IFS= read -r name; do
        [[ -z "$name" ]] && continue
        ns="$(awk -F'\t' -v n="$name" '$1 == n {print $2}' "$RAW_RESULTS" | median_stream)"
        mops="$(awk -F'\t' -v n="$name" '$1 == n {print $3}' "$RAW_RESULTS" | median_stream)"
        printf -v ns '%.2f' "$ns"
        printf -v mops '%.2f' "$mops"
        printf '%s\t%s\t%s\n' "$name" "$ns" "$mops" >>"$SUMMARY_RESULTS"
    done <<<"$names"
}

format_table_net_md() {
    awk -F'\t' '
        BEGIN {
            print "| scenario | req/s | p50(us) | p90(us) | p99(us) | max(us) | MB/s | server_cpu | client_cpu(s) |"
            print "|---|---:|---:|---:|---:|---:|---:|---:|---:|"
        }
        {
            printf "| %s | %s | %s | %s | %s | %s | %s | %s%% | %s |\n",
                $1, $6, $7, $8, $9, $10, $11, $12, $13
        }' "$SUMMARY_RESULTS"
}

format_table_micro_md() {
    awk -F'\t' '
        BEGIN {
            print "| benchmark | ns/op | Mops/s |"
            print "|---|---:|---:|"
        }
        {
            printf "| %s | %s | %s |\n", $1, $2, $3
        }' "$SUMMARY_RESULTS"
}

format_table_md() {
    if [[ "$SUITE" == "micro" ]]; then
        format_table_micro_md
    else
        format_table_net_md
    fi
}

format_table_net_text() {
    awk -F'\t' '
        {
            n++
            scenario[n] = $1
            rps[n] = $6
            p50[n] = $7
            p90[n] = $8
            p99[n] = $9
            maxv[n] = $10
            mbps[n] = $11
            scpu[n] = $12 "%"
            ccpu[n] = $13 "s"

            w1 = (length($1) > w1) ? length($1) : w1
            w2 = (length($6) > w2) ? length($6) : w2
            w7 = (length($11) > w7) ? length($11) : w7
            w8 = (length($12 "%") > w8) ? length($12 "%") : w8
            w9 = (length($13 "s") > w9) ? length($13 "s") : w9
        }
        END {
            h1 = "SCENARIO"; h2 = "REQ/S"; h3 = "P50(us)"; h4 = "P90(us)"
            h5 = "P99(us)"; h6 = "MAX(us)"; h7 = "MB/S"; h8 = "SERVER_CPU"; h9 = "CLIENT_CPU(s)"
            w1 = (length(h1) > w1) ? length(h1) : w1
            w2 = (length(h2) > w2) ? length(h2) : w2
            w3 = length(h3); w4 = length(h4); w5 = length(h5); w6 = length(h6)
            w7 = (length(h7) > w7) ? length(h7) : w7
            w8 = (length(h8) > w8) ? length(h8) : w8
            w9 = (length(h9) > w9) ? length(h9) : w9

            printf "%-*s  %*s  %*s  %*s  %*s  %*s  %*s  %*s  %*s\n",
                w1, h1, w2, h2, w3, h3, w4, h4, w5, h5, w6, h6, w7, h7, w8, h8, w9, h9
            for (i = 1; i <= n; ++i) {
                printf "%-*s  %*s  %*s  %*s  %*s  %*s  %*s  %*s  %*s\n",
                    w1, scenario[i], w2, rps[i], w3, p50[i], w4, p90[i],
                    w5, p99[i], w6, maxv[i], w7, mbps[i], w8, scpu[i], w9, ccpu[i]
            }
        }' "$SUMMARY_RESULTS"
}

format_table_micro_text() {
    awk -F'\t' '
        {
            n++
            name[n] = $1
            ns[n] = $2
            mops[n] = $3
            w1 = (length($1) > w1) ? length($1) : w1
        }
        END {
            h1 = "BENCHMARK"; h2 = "NS/OP"; h3 = "MOPS/S"
            w1 = (length(h1) > w1) ? length(h1) : w1
            w2 = (length(h2) > length(ns[1])) ? length(h2) : length(ns[1])
            w3 = (length(h3) > length(mops[1])) ? length(h3) : length(mops[1])
            printf "%-*s  %*s  %*s\n", w1, h1, w2, h2, w3, h3
            for (i = 1; i <= n; ++i) {
                printf "%-*s  %*s  %*s\n", w1, name[i], w2, ns[i], w3, mops[i]
            }
        }' "$SUMMARY_RESULTS"
}

format_table_text() {
    if [[ "$SUITE" == "micro" ]]; then
        format_table_micro_text
    else
        format_table_net_text
    fi
}

resolve_baseline() {
    local target="$1"
    if [[ -f "$target" ]]; then
        printf '%s\n' "$target"
    elif [[ -f "$RESULTS_DIR/$SUITE/$target.tsv" ]]; then
        printf '%s\n' "$RESULTS_DIR/$SUITE/$target.tsv"
    elif [[ -f "$RESULTS_DIR/$SUITE/$target.md" ]]; then
        printf '%s\n' "$RESULTS_DIR/$SUITE/$target.md"
    else
        return 1
    fi
}

build_compare_net() {
    local base_tsv="$1"
    if [[ "$base_tsv" == *.md ]]; then
        awk -F'|' '
            /^\| T[0-9]+_/ {
                for (i = 1; i <= NF; ++i) {
                    gsub(/^ +| +$/, "", $i)
                }
                gsub(/%$/, "", $9)
                gsub(/s$/, "", $10)
                scenario = $2
                split(scenario, parts, "_")
                printf "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n",
                    scenario, "", "", "", "",
                    $3, $4, $5, $6, $7, $8, $9, $10
            }' "$base_tsv" >"$WORK_DIR/base_full.tsv"
        base_tsv="$WORK_DIR/base_full.tsv"
    fi

    awk -F'\t' '
        NR == FNR {
            base[$1] = $0
            next
        }
        ($1 in base) {
            split(base[$1], b, "\t")
            brps = b[6]; bp50 = b[7]; bp99 = b[9]; bcpu = b[12]
            crps = $6; cp50 = $7; cp99 = $9; ccpu = $12
            drps = (brps > 0) ? (crps - brps) / brps * 100 : 0
            dp50 = (bp50 > 0) ? (cp50 - bp50) / bp50 * 100 : 0
            dp99 = (bp99 > 0) ? (cp99 - bp99) / bp99 * 100 : 0
            dcpu = (bcpu > 0) ? (ccpu - bcpu) / bcpu * 100 : 0
            printf "%s\t%s\t%s\t%.1f\t%.1f\t%.1f\t%.1f\n",
                $1, brps, crps, drps, dp50, dp99, dcpu
        }' "$base_tsv" "$SUMMARY_RESULTS" >"$COMPARE_TSV"
}

build_compare_micro() {
    local base_tsv="$1"
    if [[ "$base_tsv" == *.md ]]; then
        awk -F'|' '
            /^\| [a-z0-9_]+ \|/ {
                for (i = 1; i <= NF; ++i) {
                    gsub(/^ +| +$/, "", $i)
                }
                if ($2 == "benchmark") next
                printf "%s\t%s\t%s\n", $2, $3, $4
            }' "$base_tsv" >"$WORK_DIR/base_micro.tsv"
        base_tsv="$WORK_DIR/base_micro.tsv"
    elif awk -F'\t' 'NF >= 6 { found = 1 } END { exit(found ? 0 : 1) }' "$base_tsv"; then
        die "baseline is not a micro result: $COMPARE_TARGET"
    fi

    awk -F'\t' '
        NR == FNR {
            base[$1] = $0
            next
        }
        ($1 in base) {
            split(base[$1], b, "\t")
            bns = b[2] + 0; bmops = b[3] + 0
            cns = $2 + 0; cmops = $3 + 0
            dns = (bns > 0) ? (cns - bns) / bns * 100 : 0
            dmops = (bmops > 0) ? (cmops - bmops) / bmops * 100 : 0
            printf "%s\t%s\t%s\t%.1f\t%.1f\n",
                $1, b[2], $2, dns, dmops
        }' "$base_tsv" "$SUMMARY_RESULTS" >"$COMPARE_TSV"
}

format_compare_net_md() {
    printf '\n## 与基线对比: %s\n\n' "$COMPARE_TARGET"
    echo "| scenario | req/s (base -> cur) | req/s Δ | p50 Δ | p99 Δ | server_cpu Δ |"
    echo "|---|---:|---:|---:|---:|---:|"
    awk -F'\t' '{
        printf "| %s | %s -> %s | %+.1f%% | %+.1f%% | %+.1f%% | %+.1f%% |\n",
            $1, $2, $3, $4, $5, $6, $7
    }' "$COMPARE_TSV"
}

format_compare_micro_md() {
    printf '\n## 与基线对比: %s\n\n' "$COMPARE_TARGET"
    echo "| benchmark | ns/op (base -> cur) | ns/op Δ | Mops/s Δ |"
    echo "|---|---:|---:|---:|"
    awk -F'\t' '{
        printf "| %s | %s -> %s | %+.1f%% | %+.1f%% |\n",
            $1, $2, $3, $4, $5
    }' "$COMPARE_TSV"
}

format_compare_net_text() {
    printf 'Comparison: %s\n\n' "$COMPARE_TARGET"
    awk -F'\t' '
        {
            n++
            scenario[n] = $1
            change[n] = $2 " -> " $3
            drps[n] = sprintf("%+.1f%%", $4)
            dp50[n] = sprintf("%+.1f%%", $5)
            dp99[n] = sprintf("%+.1f%%", $6)
            dcpu[n] = sprintf("%+.1f%%", $7)

            w1 = (length($1) > w1) ? length($1) : w1
            w2 = (length(change[n]) > w2) ? length(change[n]) : w2
            w3 = (length(drps[n]) > w3) ? length(drps[n]) : w3
            w4 = (length(dp50[n]) > w4) ? length(dp50[n]) : w4
            w5 = (length(dp99[n]) > w5) ? length(dp99[n]) : w5
            w6 = (length(dcpu[n]) > w6) ? length(dcpu[n]) : w6
        }
        END {
            h1 = "SCENARIO"; h2 = "REQ/S (BASE -> CUR)"
            h3 = "REQ/S Δ"; h4 = "P50 Δ"; h5 = "P99 Δ"; h6 = "CPU Δ"
            w1 = (length(h1) > w1) ? length(h1) : w1
            w2 = (length(h2) > w2) ? length(h2) : w2
            w3 = (length(h3) > w3) ? length(h3) : w3
            w4 = (length(h4) > w4) ? length(h4) : w4
            w5 = (length(h5) > w5) ? length(h5) : w5
            w6 = (length(h6) > w6) ? length(h6) : w6
            printf "%-*s  %-*s  %*s  %*s  %*s  %*s\n",
                w1, h1, w2, h2, w3, h3, w4, h4, w5, h5, w6, h6
            for (i = 1; i <= n; ++i) {
                printf "%-*s  %-*s  %*s  %*s  %*s  %*s\n",
                    w1, scenario[i], w2, change[i],
                    w3, drps[i], w4, dp50[i], w5, dp99[i], w6, dcpu[i]
            }
        }' "$COMPARE_TSV"
}

format_compare_micro_text() {
    printf 'Comparison: %s\n\n' "$COMPARE_TARGET"
    awk -F'\t' '
        {
            n++
            name[n] = $1
            change[n] = $2 " -> " $3
            dns[n] = sprintf("%+.1f%%", $4)
            dmops[n] = sprintf("%+.1f%%", $5)
            w1 = (length($1) > w1) ? length($1) : w1
            w2 = (length(change[n]) > w2) ? length(change[n]) : w2
            w3 = (length(dns[n]) > w3) ? length(dns[n]) : w3
            w4 = (length(dmops[n]) > w4) ? length(dmops[n]) : w4
        }
        END {
            h1 = "BENCHMARK"; h2 = "NS/OP (BASE -> CUR)"
            h3 = "NS/OP Δ"; h4 = "MOPS/S Δ"
            w1 = (length(h1) > w1) ? length(h1) : w1
            w2 = (length(h2) > w2) ? length(h2) : w2
            w3 = (length(h3) > w3) ? length(h3) : w3
            w4 = (length(h4) > w4) ? length(h4) : w4
            printf "%-*s  %-*s  %*s  %*s\n",
                w1, h1, w2, h2, w3, h3, w4, h4
            for (i = 1; i <= n; ++i) {
                printf "%-*s  %-*s  %*s  %*s\n",
                    w1, name[i], w2, change[i], w3, dns[i], w4, dmops[i]
            }
        }' "$COMPARE_TSV"
}

collect_env() {
    GIT_COMMIT="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
    if git -C "$ROOT" diff HEAD --quiet 2>/dev/null; then
        GIT_STATE="clean"
    else
        GIT_STATE="dirty"
    fi
    KERNEL="$(uname -sr)"
    CPU_MODEL="$(awk -F': ' '/^model name/ {print $2; exit}' /proc/cpuinfo 2>/dev/null || true)"
    [[ -n "$CPU_MODEL" ]] || CPU_MODEL="unknown"
    COMPILER="$(c++ --version 2>/dev/null | head -n1 || echo unknown)"
    TIMESTAMP="$(date -Iseconds)"
}

print_header() {
    printf 'Suite: %s\n' "$SUITE"
    if [[ "$SUITE" == "micro" ]]; then
        printf 'Runs: %s (median) | Duration: %sms\n' "$RUNS" "$DURATION_MS"
    else
        printf 'Runs: %s (median) | Warmup: %sms | Duration: %sms\n' \
            "$RUNS" "$WARMUP_MS" "$DURATION_MS"
        printf 'Affinity: server=%s, client=%s | Port: %s\n' \
            "$SERVER_CPUS" "$CLIENT_CPUS" "$PORT"
    fi
    printf '\n'
}

write_record() {
    local safe_name md_file tsv_file
    safe_name="$(sed -E 's/[^A-Za-z0-9._-]+/_/g' <<<"$RECORD_NAME")"
    mkdir -p "$RESULTS_DIR/$SUITE"
    md_file="$RESULTS_DIR/$SUITE/$safe_name.md"
    tsv_file="$RESULTS_DIR/$SUITE/$safe_name.tsv"
    cp "$SUMMARY_RESULTS" "$tsv_file"
    SAVED_MD="${md_file#"$ROOT/"}"
    SAVED_TSV="${tsv_file#"$ROOT/"}"

    {
        printf '# Benchmark: %s/%s\n\n' "$SUITE" "$safe_name"
        printf -- '- Timestamp: %s\n' "$TIMESTAMP"
        printf -- '- Git commit: %s (%s)\n' "$GIT_COMMIT" "$GIT_STATE"
        printf -- '- Kernel: %s\n' "$KERNEL"
        printf -- '- CPU: %s\n' "$CPU_MODEL"
        printf -- '- Compiler: %s\n' "$COMPILER"
        printf -- '- Build: Release (-O3 -DNDEBUG)\n'
        if [[ "$SUITE" == "micro" ]]; then
            printf -- '- Timing: runs=%s (median), duration=%sms\n' "$RUNS" "$DURATION_MS"
        else
            printf -- '- Affinity: server=%s, client=%s\n' "$SERVER_CPUS" "$CLIENT_CPUS"
            printf -- '- Timing: runs=%s (median), warmup=%sms, duration=%sms\n' \
                "$RUNS" "$WARMUP_MS" "$DURATION_MS"
        fi
        printf -- '- Command: %s %s\n\n' "$0" "$ORIGINAL_ARGS"
        echo "## 结果"
        echo ""
        format_table_md
        if [[ -n "$COMPARE_TARGET" ]]; then
            if [[ "$SUITE" == "micro" ]]; then
                format_compare_micro_md
            else
                format_compare_net_md
            fi
        fi
    } >"$md_file"
}

main() {
    parse_args "$@"
    validate_args

    local base_tsv=""
    if [[ -n "$COMPARE_TARGET" ]]; then
        base_tsv="$(resolve_baseline "$COMPARE_TARGET")" || \
            die "baseline not found for suite $SUITE: $COMPARE_TARGET"
    fi

    build_benchmarks
    init_workdir
    trap cleanup EXIT

    HZ="$(getconf CLK_TCK)"

    case "$SUITE" in
        http) run_http_suite ;;
        tcp) run_tcp_suite ;;
        micro) run_micro_suite ;;
    esac

    if [[ -n "$COMPARE_TARGET" ]]; then
        if [[ "$SUITE" == "micro" ]]; then
            build_compare_micro "$base_tsv"
        else
            build_compare_net "$base_tsv"
        fi
    fi

    if [[ -n "$COMPARE_TARGET" ]]; then
        if [[ "$SUITE" == "micro" ]]; then
            format_compare_micro_text
        else
            format_compare_net_text
        fi
    elif [[ -z "$RECORD_NAME" ]]; then
        print_header
        format_table_text
    fi

    if [[ -n "$RECORD_NAME" ]]; then
        collect_env
        write_record
        if [[ -n "$COMPARE_TARGET" ]]; then
            printf '\n'
        fi
        printf 'Benchmark complete.\nSaved:\n  %s\n  %s\n' "$SAVED_MD" "$SAVED_TSV"
    fi
}

main "$@"
