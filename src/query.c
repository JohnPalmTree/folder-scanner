// Use the same rules as the indexer so words match on both sides.
#include "index.h"

// These headers help us check errors, convert counts and read lines.
#include <errno.h>
#include <inttypes.h>
#include <sys/types.h>

static int compare_strings(const void *a, const void *b) {  // qsort uses this for words and paths
    // Follow each pointer to the string and return zero if the two strings match.
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// THREADS and threads count as the same search word
static size_t prepare_words(char **words, size_t count) {
    // Check each argument separately because each one should be a single word.
    for (size_t i = 0; i < count; i++) {
        // Reject an empty search term.
        if (!*words[i])
            return 0;
        // Walk the characters, reject separators and lowercase the letters.
        for (char *ch = words[i]; *ch; ch++) {
            if (!word_char((unsigned char)*ch))
                return 0;
            *ch = (char)lower_char(*ch);
        }
    }
    // Sort in the same order as the index so repeated search words sit together.
    qsort(words, count, sizeof(*words), compare_strings);

    // Keep the first copy of each word and return the number of distinct terms.
    size_t unique = 0;
    for (size_t i = 0; i < count; i++) {
        if (unique == 0 || strcmp(words[unique - 1], words[i]) != 0)
            words[unique++] = words[i];
    }
    return unique;
}

// read the paths and check that the count matches

static int read_paths(char *fields, char ***result, size_t *count) {
    // We already took the word off the row, so the next field is its file count.
    const char *number = next_field(&fields);
    if (!number || *number < '0' || *number > '9')
        return 0;

    // Convert the count from decimal text and reject overflow or leftover characters.
    char *end;
    errno = 0;
    uintmax_t expected = strtoumax(number, &end, 10);
    if (errno || *end || expected > SIZE_MAX)
        return 0;

    // used tracks the paths we found and capacity tracks how many fit.
    char **paths = NULL;
    size_t used = 0, capacity = 0;
    char *path;
    // Take one path at a time until we run out of tab-separated fields.
    while ((path = next_field(&fields)) != NULL) {
        // An empty path or an extra path makes this row invalid.
        if (!*path || used == expected) {
            free(paths);
            return 0;
        }
        // Start with 16 slots and double the list when it fills up.
        if (used == capacity) {
            capacity = capacity ? capacity * 2 : 16;
            paths = resize(paths, capacity, sizeof(*paths));
        }
        // Each pointer refers to part of the current line.
        paths[used++] = path;
    }
    if (used != expected) {  // wrong # of paths on this line
        free(paths);
        return 0;
    }
    // Put the paths in order so we can compare two lists in one pass.
    if (used)
        qsort(paths, used, sizeof(*paths), compare_strings);

    // Write the list and its length back to the caller and return one for success.
    *result = paths;
    *count = used;
    return 1;
}

// keep a file only if it also has the next word
static void intersect_paths(char **paths, size_t path_count, char **matches, size_t *count) {
    // j tracks the next word's paths and kept counts the matches we still have.
    size_t j = 0;
    size_t kept = 0;
    // Look at each file that matched the earlier words.
    for (size_t i = 0; i < *count; i++) {
        // Skip paths that come before this file since both lists are sorted.
        while (j < path_count && strcmp(paths[j], matches[i]) < 0)
            j++;
        // A zero from strcmp means the same path is in both lists.
        if (j < path_count && strcmp(paths[j], matches[i]) == 0)
            matches[kept++] = matches[i];
        else
            // Drop a file as soon as it misses one of the search words.
            free(matches[i]);
    }
    // Give the caller the number of files left after this intersection.
    *count = kept;
}

// the words are sorted so we only go through the index once

static int search(FILE *index, const char *index_path, char **words, size_t word_count) {
    // matches holds the files still in the running and term tells us which word we need.
    char **matches = NULL;
    size_t match_count = 0, term = 0;
    // getline reuses this line and line_number helps us report bad rows.
    char *line = NULL;
    size_t capacity = 0, line_number = 0;
    int failed = 0;
    ssize_t len;
    // Stop when we find all the words or run out of index rows.
    while (term < word_count && (len = getline(&line, &capacity, index)) != -1) {
        line_number++;
        // Remove the newline so it doesn't become part of the last path.
        if (len && line[len - 1] == '\n')
            line[--len] = '\0';

        // Reject an embedded zero because it would cut the row short.
        if (memchr(line, '\0', (size_t)len)) {
            failed = 1;
            break;
        }
        // Compare the first field in this row to the next word we need.
        char *fields = line;
        const char *word = next_field(&fields);
        int cmp = strcmp(word, words[term]);
        if (cmp > 0)  // already passed the word we needed
            break;
        if (cmp < 0)  // keep looking
            continue;

        // Reaching here means the words matched, so read and check the path list.
        char **paths;
        size_t path_count;
        if (!read_paths(fields, &paths, &path_count)) {
            failed = 1;
            break;
        }

        // Start with the first word's files and keep one copy of each path.
        if (term == 0 && path_count) {
            // copy these now since getline reuses the buffer
            matches = resize(NULL, path_count, sizeof(*matches));
            for (size_t i = 0; i < path_count; i++) {
                if (i == 0 || strcmp(paths[i - 1], paths[i]) != 0)
                    matches[match_count++] = copy_string(paths[i]);
            }
        } else {
            // For every later word keep only paths shared with our previous matches.
            intersect_paths(paths, path_count, matches, &match_count);
        }
        // Free the temporary list of pointers after using this row.
        free(paths);

        // Move on to the next search word.
        term++;
        if (match_count == 0)  // no files left to check
            break;
    }

    // Report a malformed row separately from a problem reading the file.
    if (failed)
        fprintf(stderr, "%s: invalid index record on line %zu\n", index_path, line_number);
    if (ferror(index)) {
        fprintf(stderr, "%s: could not read index\n", index_path);
        failed = 1;
    }
    // If even one word was missing, print nothing.
    if (!failed && term == word_count) {  // all words matched, print the files
        for (size_t i = 0; i < match_count; i++)
            puts(matches[i]);
        // Flush the output so a write error gets reported before we exit.
        if (fflush(stdout) == EOF || ferror(stdout))
            failed = 1;
    }

    // Free each copied path, the list itself and the line buffer.
    for (size_t i = 0; i < match_count; i++)
        free(matches[i]);
    free(matches);
    free(line);
    // A search with no matches still succeeds if the index was read correctly.
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

// Execution starts here when we run ./query index.txt operating systems.
int main(int argc, char **argv) {
    // We need at least three arguments including the program name, and argv + 2 skips to the words.
    size_t word_count = argc >= 3 ? prepare_words(argv + 2, (size_t)(argc - 2)) : 0;
    // Show the command format if the words were missing or invalid.
    if (word_count == 0) {
        fputs("usage: query index.txt word [word ...]\n", stderr);
        return EXIT_FAILURE;
    }

    FILE *index = fopen(argv[1], "r");  // index file first, then the words
    // A missing index gives an error on stderr and a failure exit code.
    if (!index) {
        fprintf(stderr, "%s: %s\n", argv[1], strerror(errno));
        return EXIT_FAILURE;
    }
    // Run the search, close the index and pass the result back to the shell.
    int status = search(index, argv[1], argv + 2, word_count);
    fclose(index);
    return status;
}
