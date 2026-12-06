#!/usr/bin/env bash
# Usage: scripts/bench-revisions.sh OUTPUT_DIR [REV ...]
# WORKTREE includes uncommitted changes. Every revision uses the current stress suite.
# COUNT=8 BENCHTIME=150ms BENCH='^BenchmarkStress$' are the defaults.
set -euo pipefail

if (( $# < 1 )); then
    echo "Usage: $0 OUTPUT_DIR [REV ...]" >&2
    exit 2
fi
mkdir -p -- "$1"
out=$(cd "$1" && pwd -P)
shift
if (( $# == 0 )); then
    set -- ef4ea44 19c6c97 23c9449 WORKTREE
fi
refs=("$@")
count=${COUNT:-8}
benchtime=${BENCHTIME:-150ms}
bench=${BENCH:-^BenchmarkStress$}
if ! [[ $count =~ ^[1-9][0-9]*$ ]]; then
    echo 'COUNT must be a positive integer' >&2
    exit 2
fi
if [[ -e "$out/revisions.tsv" ]]; then
    echo "Results already exist in $out; choose a fresh output directory" >&2
    exit 2
fi

cd "$(dirname "$0")/.."
harness=(stress*_test.go)
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
mkdir "$scratch/harness"
cp -- "${harness[@]}" "$scratch/harness/"
export GOWORK=off GOTOOLCHAIN=local
printf 'log\tref\tcommit\n' > "$scratch/revisions.tsv"

for i in "${!refs[@]}"; do
    ref=${refs[i]}
    src="$scratch/src-$i"
    mkdir "$src"
    if [[ $ref == WORKTREE ]]; then
        commit=$(git rev-parse HEAD)
        # Include edited and untracked source files, and respect working tree deletions.
        git ls-files --cached --others --exclude-standard -z |
            while IFS= read -r -d '' path; do
                if [[ -f $path || -L $path ]]; then
                    printf '%s\0' "$path"
                fi
            done | tar -cf - --null -T - | tar -xf - -C "$src"
    else
        commit=$(git rev-parse --verify --end-of-options "$ref^{commit}")
        git archive "$commit" | tar -xf - -C "$src"
    fi
    # Replace even historical copies of the suite with exactly this version.
    rm -f -- "$src"/stress*_test.go
    cp -- "$scratch/harness/"*.go "$src/"
    printf -v log '%02d.txt' "$((i + 1))"
    if [[ -e "$out/$log" ]]; then
        echo "Output file already exists: $out/$log" >&2
        exit 2
    fi
    printf '%s\t%s\t%s\n' "$log" "$ref" "$commit" >> "$scratch/revisions.tsv"
    echo "Compiling $ref" >&2
    (cd "$src" && go test -c -o "$scratch/bench-$i" .)
done

cp "$scratch/revisions.tsv" "$out/"
{
    go version
    printf 'count=%s benchtime=%s bench=%s cpu=1\n' "$count" "$benchtime" "$bench"
    for file in "${harness[@]}"; do
        printf '%s %s\n' "$(git hash-object "$scratch/harness/$file")" "$file"
    done
} > "$out/run-info.txt"

# One sample per process. Rotate the first revision in each round.
for ((round=0; round<count; round++)); do
    for offset in "${!refs[@]}"; do
        i=$(((round + offset) % ${#refs[@]}))
        printf -v log '%02d.txt' "$((i + 1))"
        echo "Round $((round + 1))/$count: ${refs[i]}" >&2
        (cd "$scratch/src-$i" && "$scratch/bench-$i" -test.run='^$' \
            -test.bench="$bench" -test.benchtime="$benchtime" -test.benchmem -test.cpu=1) |
            tee -a "$out/$log"
    done
done
