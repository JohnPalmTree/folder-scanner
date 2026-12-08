#ifndef INDEX_H
#define INDEX_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline void *resize(void *ptr, size_t count, size_t size) {
    void *result = NULL;
    if (count <= SIZE_MAX / size)  // make sure count * size fits
        result = realloc(ptr, count * size);
    if (!result) {
        fputs("out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    return result;
}

static inline char *copy_string(const char *s) {
    size_t size = strlen(s) + 1;  // +1 for the '\0'
    return memcpy(resize(NULL, size, 1), s, size);
}

// grab everything up to the next tab

static inline char *next_field(char **line) {
    if (!*line)
        return NULL;
    char *field = *line;
    char *tab = strchr(field, '\t');
    if (tab)
        *tab++ = '\0';  // next field starts right after the tab
    *line = tab;
    return field;
}

static inline int word_char(int ch) {  // letters and numbers stay in the word
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9');
}

static inline int lower_char(int ch) {  // A-Z to a-z
    if (ch >= 'A' && ch <= 'Z')
        return ch + ('a' - 'A');
    return ch;
}

#endif
