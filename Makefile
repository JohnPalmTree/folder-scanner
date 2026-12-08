CC = gcc
CFLAGS = -Wall -Wextra -g -O2 -pthread

all: scanner indexer query

scanner: src/scanner.c src/queue.c src/dupes.c src/common.h src/queue.h src/dupes.h
	$(CC) $(CFLAGS) -o $@ src/scanner.c src/queue.c src/dupes.c

# Rebuild the indexer if its C file or the shared header changes.
indexer: src/indexer.c src/index.h
	$(CC) $(CFLAGS) -o $@ src/indexer.c

# Query also depends on index.h because it uses the same word rules.
query: src/query.c src/index.h
	$(CC) $(CFLAGS) -o $@ src/query.c

run: all
	[ -d testdata ] || bash tests/make_testdata.sh
# Send file records to the indexer and fail the demo if either command fails.
	bash -o pipefail -c './scanner testdata -t 4 | ./indexer index.txt'
	./query index.txt operating systems threads

# Build the programs first so the tests use the current code.
test: all
	bash tests/index_query.sh

clean:
	rm -f scanner indexer query index.txt dupes.txt

# Run these targets even if a file has the same name.
.PHONY: all run test clean
