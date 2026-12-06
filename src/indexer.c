#include "index.h"

#include <errno.h>
#include <inttypes.h>
#include <sys/types.h>

#define WORD_BUCKETS 8192

typedef struct Word {
    char *text;
    char **paths;
    size_t count, capacity;
    struct Word *next;
} Word;

static Word *words[WORD_BUCKETS];
static size_t word_count;

static void add_word(const char *text, const char *path) {
    unsigned long hash = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        hash = hash * 31 + *p;
    size_t bucket = hash % WORD_BUCKETS;

    Word *word = words[bucket];
    while (word && strcmp(word->text, text) != 0)
        word = word->next;
    if (!word) {
        word = resize(NULL, 1, sizeof(*word));
        *word = (Word){.text = copy_string(text), .next = words[bucket]};
        words[bucket] = word;
        word_count++;
    }

    if (word->count && strcmp(word->paths[word->count - 1], path) == 0)
        return;
    if (word->count == word->capacity) {
        word->capacity = word->capacity ? word->capacity * 2 : 4;
        word->paths = resize(word->paths, word->capacity, sizeof(*word->paths));
    }
    word->paths[word->count++] = copy_string(path);
}

static int index_file(const char *path) {
    FILE *in = fopen(path, "r");
    if (!in) {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return -1;
    }

    size_t len = 0, capacity = 64;
    char *word = resize(NULL, capacity, 1);
    int ch;
    do {
        ch = fgetc(in);
        if (word_char(ch)) {
            if (len + 1 == capacity) {
                capacity *= 2;
                word = resize(word, capacity, 1);
            }
            word[len++] = (char)lower_char(ch);
        } else if (len) {
            word[len] = '\0';
            add_word(word, path);
            len = 0;
        }
    } while (ch != EOF);

    int failed = ferror(in);
    if (failed)
        fprintf(stderr, "%s: read failed\n", path);
    fclose(in);
    free(word);
    return failed ? -1 : 0;
}

static int valid_size(const char *size) {
    if (!size || *size < '0' || *size > '9')
        return 0;

    char *end;
    errno = 0;
    uintmax_t bytes = strtoumax(size, &end, 10);
    return !errno && *end == '\0' && bytes <= UINT64_MAX;
}

static int valid_hash(const char *hash) {
    if (!hash)
        return 0;
    size_t digits = strspn(hash, "0123456789abcdefABCDEF");
    return digits > 0 && digits <= 16 && hash[digits] == '\0';
}

static int read_records(void) {
    char *line = NULL;
    size_t capacity = 0, number = 0;
    int failed = 0;
    ssize_t len;
    while ((len = getline(&line, &capacity, stdin)) != -1) {
        number++;
        if (len && line[len - 1] == '\n') {
            line[--len] = '\0';
            if (len && line[len - 1] == '\r')
                line[--len] = '\0';
        }

        int embedded_nul = memchr(line, '\0', (size_t)len) != NULL;
        char *fields = line;
        const char *type = next_field(&fields);
        const char *path = next_field(&fields);
        const char *size = next_field(&fields);
        const char *hash = next_field(&fields);
        if (embedded_nul || strcmp(type, "FILE") != 0 || !path || !*path ||
            strpbrk(path, "\r\n") || !valid_size(size) || !valid_hash(hash) || fields) {
            fprintf(stderr, "invalid scanner record on line %zu\n", number);
            failed = 1;
            continue;
        }
        
        index_file(path); // Edited this to fix the fact that one bad file breaks the scanner and throws away the info of all the other thousand files. ("bad file" e.g., changed permissions, deleted, moved locations, etc.) - john 🌴 (12/5/26)
    } 
    if (ferror(stdin)) {
        fputs("could not read scanner output\n", stderr);
        failed = 1;
    }
    
    free(line);
    return failed ? -1 : 0;
}

static int by_word(const void *a, const void *b) {
    const Word *left = *(Word *const *)a;
    const Word *right = *(Word *const *)b;
    return strcmp(left->text, right->text);
}

static int by_path(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void write_word(FILE *out, Word *word) {
    // Sort paths so worker order does not change the index.
    qsort(word->paths, word->count, sizeof(*word->paths), by_path);
    size_t unique = 1;
    for (size_t i = 1; i < word->count; i++) {
        if (strcmp(word->paths[unique - 1], word->paths[i]) == 0)
            free(word->paths[i]);
        else
            word->paths[unique++] = word->paths[i];
    }

    fprintf(out, "%s\t%zu", word->text, unique);
    for (size_t i = 0; i < unique; i++)
        fprintf(out, "\t%s", word->paths[i]);
    fputc('\n', out);
    word->count = unique;
}

static int save_index(const char *path) {
    FILE *out = fopen(path, "w");
    if (!out) {
        fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return -1;
    }

    if (word_count) {
        Word **ordered = resize(NULL, word_count, sizeof(*ordered));
        size_t count = 0;
        for (size_t i = 0; i < WORD_BUCKETS; i++) {
            for (Word *word = words[i]; word; word = word->next)
                ordered[count++] = word;
        }
        qsort(ordered, count, sizeof(*ordered), by_word);
        for (size_t i = 0; i < count; i++)
            write_word(out, ordered[i]);
        free(ordered);
    }

    int failed = ferror(out);
    if (fclose(out) == EOF)
        failed = 1;
    if (failed)
        fprintf(stderr, "%s: write failed\n", path);
    return failed ? -1 : 0;
}

static void free_index(void) {
    for (size_t i = 0; i < WORD_BUCKETS; i++) {
        while (words[i]) {
            Word *word = words[i];
            words[i] = word->next;
            for (size_t j = 0; j < word->count; j++)
                free(word->paths[j]);
            free(word->paths);
            free(word->text);
            free(word);
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: indexer index.txt\n", stderr);
        return EXIT_FAILURE;
    }

    int status = read_records();
    if (status == 0)
        status = save_index(argv[1]);
    free_index();
    return status == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
