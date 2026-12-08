#!/bin/bash
set -eu -o pipefail
export LC_ALL=C

# use a temp folder so we don't touch the project's testdata
repo=$(cd "$(dirname "$0")/.." && pwd)
workdir=$(mktemp -d "${TMPDIR:-/tmp}/folder-index-query.XXXXXX")
trap 'rm -rf "$workdir"' EXIT
cd "$workdir"

# try repeated words, punctuation and file names with spaces
mkdir -p 'samples/sub dir' empty
printf '%s' 'Systems, THREADS! threads. kernel' > samples/b.txt
printf '%s\n' 'Operating SYSTEMS threads, THREADS. C11' > 'samples/sub dir/a file.txt'
printf '%s\n' 'systems-only' > 'samples/sub dir/other.txt'
printf '%s\n' 'systems threads skippedword' > samples/skipped.md

# what we should get back
printf 'c11\t1\tsamples/sub dir/a file.txt\n' > expected-index.txt
printf 'kernel\t1\tsamples/b.txt\n' >> expected-index.txt
printf 'only\t1\tsamples/sub dir/other.txt\n' >> expected-index.txt
printf 'operating\t1\tsamples/sub dir/a file.txt\n' >> expected-index.txt
printf 'systems\t3\tsamples/b.txt\tsamples/sub dir/a file.txt\tsamples/sub dir/other.txt\n' >> expected-index.txt
printf 'threads\t2\tsamples/b.txt\tsamples/sub dir/a file.txt\n' >> expected-index.txt

# send the same file twice, out of order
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

# show the scanner log if either program fails
scan_to_index() {
    if ! "$repo/scanner" "$1" -t "$2" 2> scanner.log | "$repo/indexer" "$3"; then
        cat scanner.log >&2
        exit 1
    fi
}

# 1 and 4 threads should give us the same index
for workers in 1 4; do
    scan_to_index samples "$workers" index.txt
    diff -u expected-index.txt index.txt
done

# check which files came back
check_query() {
    "$repo/query" index.txt "$@" > matches.txt
    diff -u expected-matches.txt matches.txt
}

# both words have to be in the same file
printf '%s\n' 'samples/b.txt' 'samples/sub dir/a file.txt' 'samples/sub dir/other.txt' > expected-matches.txt
check_query SyStEmS
printf '%s\n' 'samples/b.txt' 'samples/sub dir/a file.txt' > expected-matches.txt
check_query THREADS systems threads
printf '%s\n' 'samples/sub dir/a file.txt' > expected-matches.txt
check_query operating threads
: > expected-matches.txt
check_query systems absent
check_query operating only

# empty folder = empty index and no matches
scan_to_index empty 4 empty-index.txt
test ! -s empty-index.txt
"$repo/query" empty-index.txt systems > matches.txt
diff -u expected-matches.txt matches.txt

# a bad size or hash shouldn't overwrite the index
check_bad_record() {
    {
        file_record 'samples/b.txt'; printf '\n'
        printf 'FILE\tsamples/b.txt\t%s\t%s\n' "$1" "$2"
    } > bad-records.txt

    if "$repo/indexer" index.txt < bad-records.txt 2> indexer.log; then
        printf 'indexer accepted %s\n' "$3" >&2
        exit 1
    fi
    test -s indexer.log
    diff -u expected-index.txt index.txt
}

check_bad_record not-a-number 0 'an invalid file size'
check_bad_record 33 not-hex 'an invalid file hash'

# says 2 paths but there's only 1
printf 'threads\t2\tsamples/b.txt\n' > bad-index.txt
if "$repo/query" bad-index.txt threads > matches.txt 2> query.log; then
    printf '%s\n' 'query accepted 1 path when the row said 2' >&2
    exit 1
fi
test -s query.log
diff -u expected-matches.txt matches.txt

# no input should still give us an empty file
"$repo/indexer" no-input.txt < /dev/null
test -f no-input.txt
test ! -s no-input.txt

# missing index should give an error and exit 1
status=0
"$repo/query" missing.txt threads > matches.txt 2> query.log || status=$?
test "$status" -eq 1
test ! -s matches.txt
printf '%s\n' 'missing.txt: No such file or directory' > expected-error.txt
diff -u expected-error.txt query.log

# THREADS should find all 3 copies and zebra shouldn't find any
bash "$repo/tests/make_testdata.sh" > /dev/null
scan_to_index testdata 4 index.txt
printf '%s\n' testdata/alpha/a.txt testdata/beta/a.txt testdata/gamma/copy.txt > expected-matches.txt
check_query THREADS
: > expected-matches.txt
check_query zebra
check_query operating zebra

# we should still get a.txt even if gone.txt was deleted
{
    file_record testdata/alpha/a.txt; printf '\n'
    printf 'FILE\ttestdata/gone.txt\t0\t0\n'
} > vanished.txt
"$repo/indexer" recovered.txt < vanished.txt 2> indexer.log
grep -Fq 'testdata/gone.txt: No such file or directory' indexer.log
printf '%s\n' testdata/alpha/a.txt > expected-matches.txt
"$repo/query" recovered.txt operating systems use threads > matches.txt
diff -u expected-matches.txt matches.txt

printf '%s\n' 'Indexer and query checks passed.'
