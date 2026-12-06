#!/bin/bash
set -eu -o pipefail

repo=$(cd "$(dirname "$0")/.." && pwd)
workdir=$(mktemp -d "${TMPDIR:-/tmp}/folder-index-query.XXXXXX")
trap 'rm -rf "$workdir"' EXIT
cd "$workdir"

mkdir -p 'samples/sub dir' empty
printf '%s' 'Systems, THREADS! threads. kernel' > samples/b.txt
printf '%s\n' 'Operating SYSTEMS threads, THREADS. C11' > 'samples/sub dir/a file.txt'
printf '%s\n' 'systems-only' > 'samples/sub dir/other.txt'
printf '%s\n' 'systems threads skippedword' > samples/skipped.md

printf 'c11\t1\tsamples/sub dir/a file.txt\n' > expected-index.txt
printf 'kernel\t1\tsamples/b.txt\n' >> expected-index.txt
printf 'only\t1\tsamples/sub dir/other.txt\n' >> expected-index.txt
printf 'operating\t1\tsamples/sub dir/a file.txt\n' >> expected-index.txt
printf 'systems\t3\tsamples/b.txt\tsamples/sub dir/a file.txt\tsamples/sub dir/other.txt\n' >> expected-index.txt
printf 'threads\t2\tsamples/b.txt\tsamples/sub dir/a file.txt\n' >> expected-index.txt

# Standalone records can arrive out of order. A repeated path still appears once per word.
file_record() {
    printf 'FILE\t%s\t%d\t0' "$1" "$(wc -c < "$1")"
}

{
    file_record 'samples/sub dir/a file.txt'; printf '\n'
    file_record 'samples/b.txt'; printf '\r\n'
    file_record 'samples/sub dir/a file.txt'; printf '\n'
    file_record 'samples/sub dir/other.txt'
} > records.txt

"$repo/indexer" standalone-index.txt < records.txt
diff -u expected-index.txt standalone-index.txt

scan_to_index() {
    if ! "$repo/scanner" "$1" -t "$2" 2> scanner.log | "$repo/indexer" "$3"; then
        cat scanner.log >&2
        exit 1
    fi
}

for workers in 1 4; do
    scan_to_index samples "$workers" index.txt
    diff -u expected-index.txt index.txt
done

check_query() {
    "$repo/query" index.txt "$@" > matches.txt
    diff -u expected-matches.txt matches.txt
}

printf '%s\n' 'samples/b.txt' 'samples/sub dir/a file.txt' 'samples/sub dir/other.txt' > expected-matches.txt
check_query SyStEmS
printf '%s\n' 'samples/b.txt' 'samples/sub dir/a file.txt' > expected-matches.txt
check_query THREADS systems threads
printf '%s\n' 'samples/sub dir/a file.txt' > expected-matches.txt
check_query operating threads
: > expected-matches.txt
check_query systems absent
check_query operating only

scan_to_index empty 4 empty-index.txt
test ! -s empty-index.txt
"$repo/query" empty-index.txt systems > matches.txt
diff -u expected-matches.txt matches.txt

check_bad_record() {
    {
        file_record 'samples/b.txt'; printf '\n'
        printf 'FILE\tsamples/b.txt\t%s\t%s\n' "$1" "$2"
    } > bad-records.txt

    if "$repo/indexer" index.txt < bad-records.txt 2> indexer.log; then
        printf 'Expected indexer to reject %s\n' "$3" >&2
        exit 1
    fi
    test -s indexer.log
    diff -u expected-index.txt index.txt
}

check_bad_record not-a-number 0 'an invalid file size'
check_bad_record 33 not-hex 'an invalid file hash'

printf 'threads\t2\tsamples/b.txt\n' > bad-index.txt
if "$repo/query" bad-index.txt threads > matches.txt 2> query.log; then
    printf '%s\n' 'Expected query to reject a mismatched path count' >&2
    exit 1
fi
test -s query.log
diff -u expected-matches.txt matches.txt

printf '%s\n' 'Indexer and query checks passed.'
