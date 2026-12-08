#include "index.h"

#include <errno.h>
#include <inttypes.h>
#include <sys/types.h>

static int compare_strings(const void *a, const void *b) {  // qsort uses this for words and paths
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// THREADS and threads count as the same search word
static size_t prepare_words(char **words, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (!*words[i])
            return 0;
        for (char *ch = words[i]; *ch; ch++) {
            if (!word_char((unsigned char)*ch))
                return 0;
            *ch = (char)lower_char(*ch);
        }
    }
    qsort(words, count, sizeof(*words), compare_strings);

    size_t unique = 0;
    for (size_t i = 0; i < count; i++) {
        if (unique == 0 || strcmp(words[unique - 1], words[i]) != 0)
            words[unique++] = words[i];
    }
    return unique;
}

// read the paths and check that the count matches

static int read_paths(char *fields, char ***result, size_t *count) {
    const char *number = next_field(&fields);
    if (!number || *number < '0' || *number > '9')
        return 0;

    char *end;
    errno = 0;
    uintmax_t expected = strtoumax(number, &end, 10);
    if (errno || *end || expected > SIZE_MAX)
        return 0;

    char **paths = NULL;
    size_t used = 0, capacity = 0;
    char *path;
    while ((path = next_field(&fields)) != NULL) {
        if (!*path || used == expected) {
            free(paths);
            return 0;
        }
        if (used == capacity) {
            capacity = capacity ? capacity * 2 : 16;
            paths = resize(paths, capacity, sizeof(*paths));
        }
        paths[used++] = path;
    }
    if (used != expected) {  // wrong # of paths on this line
        free(paths);
        return 0;
    }
    if (used)
        qsort(paths, used, sizeof(*paths), compare_strings);

    *result = paths;
    *count = used;
    return 1;
}

// keep a file only if it also has the next word
static void intersect_paths(char **paths, size_t path_count, char **matches, size_t *count) {
    size_t j = 0;
    size_t kept = 0;
    for (size_t i = 0; i < *count; i++) {
        while (j < path_count && strcmp(paths[j], matches[i]) < 0)
            j++;
        if (j < path_count && strcmp(paths[j], matches[i]) == 0)
            matches[kept++] = matches[i];
        else
            free(matches[i]);
    }
    *count = kept;
}

// the words are sorted so we only go through the index once

static int search(FILE *index, const char *index_path, char **words, size_t word_count) {
    char **matches = NULL;
    size_t match_count = 0, term = 0;
    char *line = NULL;
    size_t capacity = 0, line_number = 0;
    int failed = 0;
    ssize_t len;
    while (term < word_count && (len = getline(&line, &capacity, index)) != -1) {
        line_number++;
        if (len && line[len - 1] == '\n')
            line[--len] = '\0';

        if (memchr(line, '\0', (size_t)len)) {
            failed = 1;
            break;
        }
        char *fields = line;
        const char *word = next_field(&fields);
        int cmp = strcmp(word, words[term]);
        if (cmp > 0)  // already passed the word we needed
            break;
        if (cmp < 0)  // keep looking
            continue;

        char **paths;
        size_t path_count;
        if (!read_paths(fields, &paths, &path_count)) {
            failed = 1;
            break;
        }

        if (term == 0 && path_count) {
            // copy these now since getline reuses the buffer
            matches = resize(NULL, path_count, sizeof(*matches));
            for (size_t i = 0; i < path_count; i++) {
                if (i == 0 || strcmp(paths[i - 1], paths[i]) != 0)
                    matches[match_count++] = copy_string(paths[i]);
            }
        } else {
            intersect_paths(paths, path_count, matches, &match_count);
        }
        free(paths);

        term++;
        if (match_count == 0)  // no files left to check
            break;
    }

    if (failed)
        fprintf(stderr, "%s: invalid index record on line %zu\n", index_path, line_number);
    if (ferror(index)) {
        fprintf(stderr, "%s: could not read index\n", index_path);
        failed = 1;
    }
    if (!failed && term == word_count) {  // all words matched, print the files
        for (size_t i = 0; i < match_count; i++)
            puts(matches[i]);
        if (fflush(stdout) == EOF || ferror(stdout))
            failed = 1;
    }

    for (size_t i = 0; i < match_count; i++)
        free(matches[i]);
    free(matches);
    free(line);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

int main(int argc, char **argv) {
    size_t word_count = argc >= 3 ? prepare_words(argv + 2, (size_t)(argc - 2)) : 0;
    if (word_count == 0) {
        fputs("usage: query index.txt word [word ...]\n", stderr);
        return EXIT_FAILURE;
    }

    FILE *index = fopen(argv[1], "r");  // index file first, then the words
    if (!index) {
        fprintf(stderr, "%s: %s\n", argv[1], strerror(errno));
        return EXIT_FAILURE;
    }
    int status = search(index, argv[1], argv + 2, word_count);
    fclose(index);
    return status;
}
