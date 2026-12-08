#!/bin/bash
# Stop on failures or unset variables, including failures on either side of a pipe.
set -eu -o pipefail
# Use consistent sorting and English error messages for the comparisons.
export LC_ALL=C

# use a temp folder so we don't touch the project's testdata
# Find the project from the script location so we can run it from any folder.
repo=$(cd "$(dirname "$0")/.." && pwd)
# Make a fresh test folder and have Bash remove it on exit, even if a test fails.
workdir=$(mktemp -d "${TMPDIR:-/tmp}/folder-index-query.XXXXXX")
trap 'rm -rf "$workdir"' EXIT
cd "$workdir"

# try repeated words, punctuation and file names with spaces
mkdir -p 'samples/sub dir' empty
# Leave off the final newline to check we still get the last word.
printf '%s' 'Systems, THREADS! threads. kernel' > samples/b.txt
printf '%s\n' 'Operating SYSTEMS threads, THREADS. C11' > 'samples/sub dir/a file.txt'
# The hyphen should split systems-only into two words.
printf '%s\n' 'systems-only' > 'samples/sub dir/other.txt'
# The scanner should skip this .md file with its default .txt filter.
printf '%s\n' 'systems threads skippedword' > samples/skipped.md

# what we should get back
# The first > creates the expected index and each >> adds another row.
printf 'c11\t1\tsamples/sub dir/a file.txt\n' > expected-index.txt
printf 'kernel\t1\tsamples/b.txt\n' >> expected-index.txt
printf 'only\t1\tsamples/sub dir/other.txt\n' >> expected-index.txt
printf 'operating\t1\tsamples/sub dir/a file.txt\n' >> expected-index.txt
# Count distinct paths even when a word shows up several times in one file.
printf 'systems\t3\tsamples/b.txt\tsamples/sub dir/a file.txt\tsamples/sub dir/other.txt\n' >> expected-index.txt
printf 'threads\t2\tsamples/b.txt\tsamples/sub dir/a file.txt\n' >> expected-index.txt

# send the same file twice, out of order
file_record() {
    # Use the byte count from wc and a dummy hash since we're testing the indexer alone.
    printf 'FILE\t%s\t%d\t0' "$1" "$(wc -c < "$1")"
}

# Mix normal and Windows line endings and leave the last record without a newline.
{
    file_record 'samples/sub dir/a file.txt'; printf '\n'
    file_record 'samples/b.txt'; printf '\r\n'
    file_record 'samples/sub dir/a file.txt'; printf '\n'
    file_record 'samples/sub dir/other.txt'
} > records.txt

# Feed the saved records into stdin and let diff fail the test if any row differs.
"$repo/indexer" standalone-index.txt < records.txt
diff -u expected-index.txt standalone-index.txt

# show the scanner log if either program fails
scan_to_index() {
    # The pipe passes file records to the indexer while 2> saves scanner warnings separately.
    if ! "$repo/scanner" "$1" -t "$2" 2> scanner.log | "$repo/indexer" "$3"; then
        # Show the saved warnings on stderr before exiting with a failure.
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
    # Quoted $@ passes each search word separately and > saves the matching paths.
    "$repo/query" index.txt "$@" > matches.txt
    diff -u expected-matches.txt matches.txt
}

# both words have to be in the same file
printf '%s\n' 'samples/b.txt' 'samples/sub dir/a file.txt' 'samples/sub dir/other.txt' > expected-matches.txt
# Mixed case should still find all three files with systems.
check_query SyStEmS
printf '%s\n' 'samples/b.txt' 'samples/sub dir/a file.txt' > expected-matches.txt
# Searching for threads twice should give the same two files as searching once with systems.
check_query THREADS systems threads
printf '%s\n' 'samples/sub dir/a file.txt' > expected-matches.txt
# Only one file contains both operating and threads.
check_query operating threads
# Clear the expected results for the next two searches.
: > expected-matches.txt
# One word doesn't exist anywhere, so we expect no matches.
check_query systems absent
# Both words exist but they're in different files, so we still expect no matches.
check_query operating only

# empty folder = empty index and no matches
scan_to_index empty 4 empty-index.txt
# Check that the index has no data, then open it and expect no matching paths.
test ! -s empty-index.txt
"$repo/query" empty-index.txt systems > matches.txt
diff -u expected-matches.txt matches.txt

# a bad size or hash shouldn't overwrite the index
check_bad_record() {
    # Send a good line first so a bad second line tests whether we save partial results.
    {
        file_record 'samples/b.txt'; printf '\n'
        printf 'FILE\tsamples/b.txt\t%s\t%s\n' "$1" "$2"
    } > bad-records.txt

    # If the command succeeds on bad input, the test itself has to fail.
    if "$repo/indexer" index.txt < bad-records.txt 2> indexer.log; then
        printf 'indexer accepted %s\n' "$3" >&2
        exit 1
    fi
    # Require an error message and compare the old index to make sure it survived.
    test -s indexer.log
    diff -u expected-index.txt index.txt
}

# Try a nonnumeric size and then a hash with invalid hex characters.
check_bad_record not-a-number 0 'an invalid file size'
check_bad_record 33 not-hex 'an invalid file hash'

# says 2 paths but there's only 1
printf 'threads\t2\tsamples/b.txt\n' > bad-index.txt
# A bad count should give a failure exit code, an error message and no paths.
if "$repo/query" bad-index.txt threads > matches.txt 2> query.log; then
    printf '%s\n' 'query accepted 1 path when the row said 2' >&2
    exit 1
fi
test -s query.log
diff -u expected-matches.txt matches.txt

# no input should still give us an empty file
# Reading from /dev/null gives the indexer an immediate end of input.
"$repo/indexer" no-input.txt < /dev/null
# Check that the file exists first because a missing file also passes the empty check.
test -f no-input.txt
test ! -s no-input.txt

# missing index should give an error and exit 1
status=0
# Save the exit code with $? so we can tell a normal error from a crash.
"$repo/query" missing.txt threads > matches.txt 2> query.log || status=$?
test "$status" -eq 1
# Check for empty stdout and compare the exact error on stderr.
test ! -s matches.txt
printf '%s\n' 'missing.txt: No such file or directory' > expected-error.txt
diff -u expected-error.txt query.log

# THREADS should find all 3 copies and zebra shouldn't find any
# Build the demo files in our temporary folder and scan them with four threads.
bash "$repo/tests/make_testdata.sh" > /dev/null
scan_to_index testdata 4 index.txt
# Compare the uppercase search against exactly these three paths in this order.
printf '%s\n' testdata/alpha/a.txt testdata/beta/a.txt testdata/gamma/copy.txt > expected-matches.txt
check_query THREADS
# Expect no output for zebra alone or paired with a word that does exist.
: > expected-matches.txt
check_query zebra
check_query operating zebra

# we should still get a.txt even if gone.txt was deleted
# Pretend the scanner found two files but one was deleted before the indexer opened it.
{
    file_record testdata/alpha/a.txt; printf '\n'
    printf 'FILE\ttestdata/gone.txt\t0\t0\n'
} > vanished.txt
# The indexer must succeed and name the missing file in the warning.
"$repo/indexer" recovered.txt < vanished.txt 2> indexer.log
grep -Fq 'testdata/gone.txt: No such file or directory' indexer.log
# Search all four words to prove the readable file still made it into the index.
printf '%s\n' testdata/alpha/a.txt > expected-matches.txt
"$repo/query" recovered.txt operating systems use threads > matches.txt
diff -u expected-matches.txt matches.txt

# We only get here if all the checks passed.
printf '%s\n' 'Indexer and query checks passed.'
