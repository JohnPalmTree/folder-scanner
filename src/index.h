// This guard keeps us from defining the same helpers twice in one C file.
#ifndef INDEX_H
#define INDEX_H

// These headers give us sizes, integer limits, file I/O, memory and string functions.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Both programs use this to get room for count items of size bytes each.
static inline void *resize(void *ptr, size_t count, size_t size) {
    void *result = NULL;
    if (count <= SIZE_MAX / size)  // make sure count * size fits
        // A NULL pointer starts a new block, otherwise realloc resizes the old one.
        result = realloc(ptr, count * size);
    // Stop here if the size overflowed or we couldn't get the memory.
    if (!result) {
        fputs("out of memory\n", stderr);
        exit(EXIT_FAILURE);
    }
    // Use the returned address since realloc can move the block.
    return result;
}

// Make a separate copy so we can reuse or free the original string.
static inline char *copy_string(const char *s) {
    size_t size = strlen(s) + 1;  // +1 for the '\0'
    // Allocate the bytes and copy the text including its ending zero.
    return memcpy(resize(NULL, size, 1), s, size);
}

// grab everything up to the next tab

static inline char *next_field(char **line) {
    // NULL means the previous call already took the last field.
    if (!*line)
        return NULL;
    // Remember where this field starts, then look for the tab that ends it.
    char *field = *line;
    char *tab = strchr(field, '\t');
    if (tab)
        *tab++ = '\0';  // next field starts right after the tab
    // Update the caller's position so the next call starts at the next field.
    *line = tab;
    return field;
}

static inline int word_char(int ch) {  // letters and numbers stay in the word
    // Both programs use the same rule for what counts as a word.
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9');
}

static inline int lower_char(int ch) {  // A-Z to a-z
    // Add the gap between uppercase and lowercase letters, leaving digits alone.
    if (ch >= 'A' && ch <= 'Z')
        return ch + ('a' - 'A');
    return ch;
}

#endif
