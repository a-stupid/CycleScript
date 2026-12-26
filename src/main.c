#include "cyclescript.h"
#include "lexer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char* read_file(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f == nullptr) {
        fprintf(stderr, "error: could not open file '%s'\n", path);
        return nullptr;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 0) {
        fclose(f);
        return nullptr;
    }
    char* buf = (char*)malloc((size_t)sz + 1u);
    if (buf == nullptr) {
        fclose(f);
        return nullptr;
    }
    size_t read_n = fread(buf, 1, (size_t)sz, f);
    buf[read_n] = '\0';
    fclose(f);
    return buf;
}

static int run_repl(void) {
    CyVM* vm = cy_vm_new();
    printf("CycleScript v%s Interactive REPL (type :gc for GC stats, :quit to exit)\n",
           CY_VERSION_STRING);

    char line[1024];
    for (;;) {
        printf("cy> ");
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == nullptr) {
            putchar('\n');
            break;
        }
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) continue;

        if (strcmp(line, ":quit") == 0 || strcmp(line, ":exit") == 0) {
            break;
        }
        if (strcmp(line, ":gc") == 0) {
            CyGCStats st = cy_gc_get_stats(vm);
            printf("GC: %zu bytes, %zu objects, %zu cycles, %zu steps\n",
                   st.bytes_allocated, st.total_objects,
                   st.gc_cycles_completed, st.gc_steps_executed);
            continue;
        }

        enum CyStatus st = cy_vm_eval(vm, line, "<repl>");
        if (st != CY_OK) {
            fprintf(stderr, "%s\n", cy_vm_last_error(vm));
        }
    }

    cy_vm_free(vm);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "--repl") == 0)) {
        return run_repl();
    }

    if (argc == 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0)) {
        printf("CycleScript v%s\n", CY_VERSION_STRING);
        return 0;
    }

    if (argc == 3 && strcmp(argv[1], "check") == 0) {
        char* src = read_file(argv[2]);
        if (src == nullptr) return 1;

        size_t warnings = 0;
        enum CyStatus st = cy_check_source(src, stderr, &warnings);
        free(src);
        if (st != CY_OK) return 1;
        if (warnings == 0) {
            printf("cy check: %s OK (0 warnings)\n", argv[2]);
        } else {
            printf("cy check: %s finished with %zu warning(s)\n", argv[2], warnings);
        }
        return 0;
    }

    if (argc == 3 && strcmp(argv[1], "--tokens") == 0) {
        char* src = read_file(argv[2]);
        if (src == nullptr) return 1;

        CyLexer lexer;
        cy_lexer_init(&lexer, src);
        for (;;) {
            CyToken tok = cy_lexer_next(&lexer);
            printf("%u:%u %-10s '%.*s'\n",
                   tok.line, tok.column, cy_token_type_name(tok.type),
                   (int)tok.length, tok.start);
            if (tok.type == TOK_EOF || tok.type == TOK_ERROR) break;
        }
        free(src);
        return 0;
    }

    if (argc == 2) {
        char* src = read_file(argv[1]);
        if (src == nullptr) return 1;

        CyVM* vm = cy_vm_new();

        /* Set module search dir to the directory containing the entry script */
        const char* last_slash = strrchr(argv[1], '/');
        if (last_slash != nullptr) {
            char dir[512];
            size_t len = (size_t)(last_slash - argv[1]);
            if (len >= sizeof(dir)) len = sizeof(dir) - 1u;
            memcpy(dir, argv[1], len);
            dir[len] = '\0';
            cy_vm_set_module_dir(vm, len > 0 ? dir : ".");
        }

        enum CyStatus st = cy_vm_eval(vm, src, argv[1]);
        if (st != CY_OK) {
            fprintf(stderr, "%s\n", cy_vm_last_error(vm));
            cy_vm_free(vm);
            free(src);
            return 1;
        }
        cy_vm_free(vm);
        free(src);
        return 0;
    }

    printf("Usage:\n  cy                  (interactive REPL)\n  cy <file.cy>\n  cy --tokens <file.cy>\n  cy --version\n");
    return 0;
}
