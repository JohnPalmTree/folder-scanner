# Folder Scanner

A folder scanner for the Operating Systems class.

## Build and run

Use a POSIX system with a C compiler, make, and Bash.

```sh
make
make run
make test
```

`make run` creates the demo files if needed. The query should return
`testdata/alpha/a.txt`, `testdata/beta/a.txt`, and `testdata/gamma/copy.txt`.
Use `make clean` to remove the executables and reports.

To scan another folder, run these commands from the same directory:

```sh
./scanner folder -t 4 | ./indexer index.txt
./query index.txt operating systems threads
```

The scanner defaults to four workers, a 1 MiB file limit, and the `.txt`
extension. Use `-t 1` for one worker, `-m BYTES` to change the file limit,
and `-e .txt,.md` to choose extensions.

## How the scanner feeds the index

Workers take folders from a shared queue and add any subfolders they find.
The pending count covers folders waiting in the queue and folders a worker
is still scanning. The visited set stores device and inode pairs so the
same folder gets queued once.

For every file it reads, the scanner writes a tab-separated
`FILE  path  size  hash` record to stdout. The size is in bytes and the
hash is 64-bit FNV-1a in hexadecimal. Scan counts and timing go to stderr.
Paths can contain spaces. The record format reserves tabs and line breaks.

The indexer opens the file in each record and groups paths by word. It
lowercases ASCII letters and splits words at characters other than letters
or digits. The index rows are tab-separated `word  count  path1  path2 ...`.
Words and paths are sorted, and each path appears once per word.

Give the query one word per argument. It prints the paths shared by every
requested word. There is no output when no file matches.
