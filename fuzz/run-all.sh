#!/bin/bash
# Runs every target for SECONDS_EACH seconds (default 120) on the seeds make-corpus.sh and make-images.sh made. A crash stops the
# run; its input is under artifacts/<target>/.
set -euo pipefail
cd "$(dirname "$0")"
seconds=${SECONDS_EACH:-120}
export CARGO_TARGET_DIR=${CARGO_TARGET_DIR:-target}
# What a target may take: the longest input, the largest single allocation and all of the process, in MB (docs/FUZZING.md says
# where they come from).
limits() {
    case $1 in
    props) echo "-max_len=1048576 -malloc_limit_mb=16 -rss_limit_mb=512" ;;
    metadata) echo "-max_len=1048576 -malloc_limit_mb=8 -rss_limit_mb=512" ;;
    filelist) echo "-max_len=262144 -malloc_limit_mb=16 -rss_limit_mb=512" ;;
    protocol) echo "-max_len=131072 -malloc_limit_mb=4 -rss_limit_mb=384" ;;
    http) echo "-max_len=16384 -malloc_limit_mb=8 -rss_limit_mb=384" ;;
    etp) echo "-max_len=65536 -malloc_limit_mb=8 -rss_limit_mb=384" ;;
    ntfs | btrfs | ext4 | xfs | fat | exfat) echo "-max_len=1048576 -malloc_limit_mb=16 -rss_limit_mb=512" ;;
    *) echo "-max_len=1048576 -rss_limit_mb=2048" ;;
    esac
}
run() {
    # shellcheck disable=SC2046 # several switches
    cargo +nightly fuzz run "$1" "$2" -- "$3" -timeout=10 $(limits "$1") -print_final_stats=1 2>&1 |
        grep -E "^(stat::number_of_executed_units|stat::peak_rss_mb|==[0-9]+==|SUMMARY|Done [0-9]+ runs|Test unit written|thread .* panicked)"
}
# The sanitizer keeps what was freed for a while, 256 MB of it by default, which would hide what an input takes.
export ASAN_OPTIONS=quarantine_size_mb=8${ASAN_OPTIONS:+:$ASAN_OPTIONS}
for target in ${TARGETS:-query protocol http etp props metadata filelist ntfs btrfs ext4 xfs fat exfat}; do
    echo "== $target"
    # The seeds with thousands of repeats once each, then the session on the others.
    if [ -d "corpus/repeats/$target" ]; then
        run "$target" "corpus/repeats/$target" -runs=0
    fi
    run "$target" "corpus/$target" -max_total_time="$seconds"
done
