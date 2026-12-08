#!/bin/bash
# Stop if a command fails, a variable is missing or either side of a pipe fails.
set -euo pipefail

# Find the repo from the script location so the commands can use relative paths.
repo=$(cd "$(dirname "$0")/.." && pwd)

cd "$repo"      # run from the project folder so testdata and ./scanner work from anywhere.
# Make temporary directories for an empty scan and a scan with tricky files.
tmpdir=$(mktemp -d)
edge="$tmpdir/edge"
empty="$tmpdir/empty"

# Restore access to the locked folder before removing our temporary files.
cleanup() {
    chmod 700 "$edge/locked" 2>/dev/null || true
    rm -rf "$tmpdir"
}
# Run cleanup on exit even if a test fails.
trap cleanup EXIT

# Set up the empty folders and a folder with a space in its name.
mkdir -p "$empty"
mkdir -p "$edge/empty" "$edge/space dir" "$edge/locked"

# The space in the path should stay part of one file name.
echo "space test" > "$edge/space dir/file.txt"

# Build 50 nested folders and put one text file at the bottom.
deep="$edge/deep"
for i in $(seq 1 50); do
    deep="$deep/level$i"
    mkdir -p "$deep"
done
echo "deep test" > "$deep/deep.txt"

# Remove all permissions so a normal user gets a folder error.
echo "restricted test" > "$edge/locked/locked.txt"
chmod 000 "$edge/locked"

# Point a link back to the parent tree to test that the scanner skips loops.
ln -s "$edge" "$edge/loop"

# An empty folder should finish with zero files examined and processed.
echo "--- empty folder"
# Send the summary from stderr into grep and discard the normal FILE output.
"./scanner" "$empty" -t 4 2>&1 >/dev/null |
    grep -E '^Files (examined|processed):'

# The two readable files pass, the link is skipped and the locked directory gives a folder error.
echo "--- edge folder (expect 3 examined, 2 processed, 1 skipped, 1 folder error)"
./scanner "$edge" -t 4 2>&1 >/dev/null |
    grep -E '^Files (examined|processed|skipped|failed):|^Folder errors:'

# Running without a folder should print usage and exit with a nonzero code.
echo "--- no folder argument"
if ./scanner 2>&1; then
    code=0
else
    # The shell stores the previous command's exit code in $?.
    code=$?
fi
echo "exit code $code"

# A path that doesn't exist should also fail cleanly.
echo "--- folder that doesn't exist"
if ./scanner /no/such/place -t 4 2>&1; then
    code=0
else
    code=$?
fi
echo "exit code $code"

# Repeat the scan to catch workers that sometimes hang or fail.
echo "--- 20 runs at 16 threads"
for i in $(seq 1 20); do
    # Stop a run after 15 seconds and fail the script if the scanner fails or times out.
    if ! timeout 15s ./scanner testdata -t 16 >/dev/null 2>&1; then
        echo "run $i failed or timed out" >&2
        exit 1
    fi
done

# The earlier counts and exit codes need a visual check, while the loop fails automatically.
echo "done" # reflect regardless of the threads