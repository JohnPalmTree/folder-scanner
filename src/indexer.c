// The indexer and query share the same word rules and memory helpers.
#include "index.h"

// These give us error codes, number conversion and the signed length from getline.
#include <errno.h>
#include <inttypes.h>
#include <sys/types.h>

// We have 8192 buckets, and each one can hold several words.
#define WORD_BUCKETS 8192

// each word has a list of files it showed up in

typedef struct Word {
    // text points to the word and paths points to its list of file names.
    char *text;
    char **paths;
    // count is how many paths we stored and capacity is how many fit.
    size_t count, capacity;
    struct Word *next;  // next word in the same bucket
} Word;

// Each slot points to the first word in a linked list or starts out NULL.
static Word *words[WORD_BUCKETS];
// This counts different words across all files.
static size_t word_count;

// look up the word and add the file if we need to
static void add_word(const char *text, const char *path) {
    // Start at zero and mix in each character in order, so cat and act can hash differently.
    unsigned long hash = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        hash = hash * 31 + *p;
    // The remainder gives a valid array position from 0 through 8191.
    size_t bucket = hash % WORD_BUCKETS;

    // Two words can land in the same bucket, so check the actual spelling.
    Word *word = words[bucket];
    // strcmp returns zero for a match, otherwise follow next until we run out of words.
    while (word && strcmp(word->text, text) != 0)
        word = word->next;
    if (!word) {  // first time seeing this word
        // Allocate one Word and link it in front of the old list so we keep both entries.
        word = resize(NULL, 1, sizeof(*word));
        *word = (Word){.text = copy_string(text), .next = words[bucket]};
        words[bucket] = word;
        // Only a new word increases the total.
        word_count++;
    }

    // Check the last path first since repeated words in one file are common.
    if (word->count && strcmp(word->paths[word->count - 1], path) == 0)  // already added this file
        return;
    // Start with room for four paths and double the space whenever it fills up.
    if (word->count == word->capacity) {
        word->capacity = word->capacity ? word->capacity * 2 : 4;
        word->paths = resize(word->paths, word->capacity, sizeof(*word->paths));
    }
    // Save our own copy before the scanner line gets reused, then increase the count.
    word->paths[word->count++] = copy_string(path);
}

// read the whole file first so we don't keep half a file if the read fails

static void index_file(const char *path) {
    // Open the path from the scanner in read mode.
    FILE *in = fopen(path, "r");
    if (!in) {  // the file might be gone by now
        // Print the file name and the operating system's error, then skip just this file.
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return;
    }

    // Start with 4096 bytes of RAM and use len to track how much we filled.
    size_t len = 0, capacity = 4096;
    char *text = resize(NULL, capacity, 1);
    // Use an int so fgetc can return any byte or the special EOF value.
    int ch;
    // Read one character per loop until we reach the end or hit an error.
    while ((ch = fgetc(in)) != EOF) {
        // Double the buffer before we run out of room for the final zero byte.
        if (len + 1 == capacity) {
            capacity *= 2;
            text = resize(text, capacity, 1);
        }
        // Keep letters and digits in lowercase and put a zero byte between words.
        text[len++] = word_char(ch) ? (char)lower_char(ch) : '\0';  // split the words here
    }

    // Check whether EOF was caused by a read error before closing the file.
    int failed = ferror(in);
    fclose(in);
    if (failed) {
        fprintf(stderr, "%s: read failed\n", path);
    } else {
        // End the last word even if the file had no newline.
        text[len] = '\0';
        // Skip the length of this word plus the zero byte that ends it.
        for (char *word = text; word < text + len; word += strlen(word) + 1) {
            // Ignore empty words from back-to-back spaces or punctuation.
            if (*word)
                add_word(word, path);
        }
    }
    // The table has its own copies so we can give back the file buffer.
    free(text);
}

// check the size and hash we got from the scanner

static int valid_size(const char *size) {  // size in bytes, base 10
    // A missing size, a sign or a non-digit at the start makes the size invalid.
    if (!size || *size < '0' || *size > '9')
        return 0;

    // end points to the first character the conversion couldn't use.
    char *end;
    // Clear the old error before converting decimal text to an unsigned number.
    errno = 0;
    uintmax_t bytes = strtoumax(size, &end, 10);
    // Require a clean conversion with no extra characters and a value that fits in 64 bits.
    return !errno && *end == '\0' && bytes <= UINT64_MAX;
}

static int valid_hash(const char *hash) {  // 1 to 16 hex digits
    if (!hash)
        return 0;
    // Count the hex digits at the start and check that they cover the whole field.
    size_t digits = strspn(hash, "0123456789abcdefABCDEF");
    return digits > 0 && digits <= 16 && hash[digits] == '\0';
}

static int read_records(void) {  // one line per file (FILE, path, size, hash)
    // getline manages the line buffer and number tracks which record we are on.
    char *line = NULL;
    size_t capacity = 0, number = 0;
    int failed = 0;
    ssize_t len;
    // The pipe connects the scanner's stdout to stdin, one FILE line at a time.
    while ((len = getline(&line, &capacity, stdin)) != -1) {
        number++;
        // Remove the newline and any carriage return that came right before it.
        if (len && line[len - 1] == '\n') {
            line[--len] = '\0';
            if (len && line[len - 1] == '\r')
                line[--len] = '\0';
        }

        // A zero byte inside the line could make a C string look shorter than it is.
        int embedded_nul = memchr(line, '\0', (size_t)len) != NULL;
        // Each next_field call takes one tab-separated value and moves to the next.
        char *fields = line;
        const char *type = next_field(&fields);
        const char *path = next_field(&fields);
        const char *size = next_field(&fields);
        const char *hash = next_field(&fields);
        // Require exactly four fields, a usable path, a valid byte count and a hex hash.
        if (embedded_nul || strcmp(type, "FILE") != 0 || !path || !*path ||
            strpbrk(path, "\r\n") || !valid_size(size) || !valid_hash(hash) || fields) {
            fprintf(stderr, "invalid scanner record on line %zu\n", number);
            // Remember the error so main won't save a bad index, then check the next line.
            failed = 1;
            continue;
        }

        // The pipe gave us a path, so open the file itself to get the words.
        index_file(path);
    }
    // A broken input stream is an error even if the earlier lines were valid.
    if (ferror(stdin)) {
        fputs("could not read scanner output\n", stderr);
        failed = 1;
    }

    // Release the line buffer and return zero for success or minus one for failure.
    free(line);
    return failed ? -1 : 0;
}

// sort the words and paths so thread order doesn't matter

static int by_word(const void *a, const void *b) {  // sort the rows by word
    // qsort gives us the addresses of two array entries, so follow each pointer to its Word.
    const Word *left = *(Word *const *)a;
    const Word *right = *(Word *const *)b;
    return strcmp(left->text, right->text);
}

static int by_path(const void *a, const void *b) {  // sort the paths on each row
    // Compare the two path strings to decide which comes first.
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// Write one row for this word with each path listed only once.
static void write_word(FILE *out, Word *word) {
    qsort(word->paths, word->count, sizeof(*word->paths), by_path);  // same paths end up together
    // Keep the first path and compare each later path with the last one we kept.
    size_t unique = 1;
    for (size_t i = 1; i < word->count; i++) {
        if (strcmp(word->paths[unique - 1], word->paths[i]) == 0)
            // Free the repeated copy so it doesn't take up memory.
            free(word->paths[i]);
        else
            // Move each new path into the next free slot at the front of the list.
            word->paths[unique++] = word->paths[i];
    }

    // Print the word and file count, then a tab before each path and a newline at the end.
    fprintf(out, "%s\t%zu", word->text, unique);
    for (size_t i = 0; i < unique; i++)
        fprintf(out, "\t%s", word->paths[i]);
    fputc('\n', out);
    // Remember the smaller count so cleanup only frees paths we still own.
    word->count = unique;
}

// get all the words in one array for qsort
static int save_index(const char *path) {
    // Write mode creates the index or replaces the contents of an existing one.
    FILE *out = fopen(path, "w");
    if (!out) {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return -1;
    }

    // With no words we still leave a valid empty index file.
    if (word_count) {
        // The temporary array holds pointers, so we don't have to copy the word data.
        Word **ordered = resize(NULL, word_count, sizeof(*ordered));
        size_t count = 0;
        // Visit every bucket and follow its chain to collect all the words.
        for (size_t i = 0; i < WORD_BUCKETS; i++) {
            for (Word *word = words[i]; word; word = word->next)
                ordered[count++] = word;
        }
        // Sort the rows by word before writing them so query can search in order.
        qsort(ordered, count, sizeof(*ordered), by_word);
        for (size_t i = 0; i < count; i++)
            write_word(out, ordered[i]);
        // Only free the temporary array here since the table still owns the words.
        free(ordered);
    }

    // Check both writing and closing because the last bytes may still be buffered.
    int failed = ferror(out);
    if (fclose(out) == EOF)
        failed = 1;
    if (failed)
        fprintf(stderr, "%s: write failed\n", path);
    return failed ? -1 : 0;
}

// free each word and its paths
static void free_index(void) {
    // Walk each bucket until its linked list is empty.
    for (size_t i = 0; i < WORD_BUCKETS; i++) {
        while (words[i]) {
            Word *word = words[i];
            // Move the head to the next entry before freeing the current one.
            words[i] = word->next;
            // Free the individual strings first, then the array, word text and struct.
            for (size_t j = 0; j < word->count; j++)
                free(word->paths[j]);
            free(word->paths);
            free(word->text);
            free(word);
        }
    }
}

// Execution starts here when we run ./indexer index.txt.
int main(int argc, char **argv) {
    // argc counts the program name and the output filename, so we expect two.
    if (argc != 2) {
        fputs("usage: indexer index.txt\n", stderr);
        return EXIT_FAILURE;
    }

    // Read the scanner messages and build the table in RAM.
    int status = read_records();
    if (status == 0)  // only write the index if the FILE lines were good
        // argv[1] is the filename the user picked for the saved index.
        status = save_index(argv[1]);
    // Release the table in RAM even on failure, leaving any saved file on disk.
    free_index();
    // Tell the shell whether the command succeeded.
    return status == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
