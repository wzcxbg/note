#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct Token {
    const char* name;
    uint32_t line;
    bool active;
} Token;

static uint32_t hash_name(const char* text) {
    uint32_t hash = 2166136261u;
    while (*text != '\0') {
        hash ^= (unsigned char)*text++;
        hash *= 16777619u;
    }
    return hash;
}

int main(void) {
    Token token = {
        .name = "identifier",
        .line = 42,
        .active = true,
    };

    /* Block comment, numbers, strings, structs, and preprocessor lines. */
    printf("%s line=%u hash=%u active=%d\n",
           token.name,
           token.line,
           hash_name(token.name),
           token.active);

    return 0;
}
