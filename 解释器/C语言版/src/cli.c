/*
 * Command-line front end for the pure-C Lattice interpreter.
 * Besides run/eval it provides an interactive, brace-aware REPL.
 */

#define _POSIX_C_SOURCE 200809L

#include "lattice.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} Buffer;

static void oom(void)
{
    fputs("Lattice-fout: geheugen tekort\n", stderr);
    exit(2);
}

static void buf_reserve(Buffer *b, size_t extra)
{
    if (b->len + extra + 1 <= b->cap)
        return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra + 1)
        cap *= 2;
    b->data = realloc(b->data, cap);
    if (!b->data)
        oom();
    b->cap = cap;
}

static void buf_append(Buffer *b, const char *s, size_t n)
{
    buf_reserve(b, n);
    if (n)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_free(Buffer *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static int read_stream(FILE *f, Buffer *out)
{
    char chunk[8192];
    for (;;) {
        size_t n = fread(chunk, 1, sizeof(chunk), f);
        if (n)
            buf_append(out, chunk, n);
        if (n < sizeof(chunk)) {
            if (ferror(f))
                return -1;
            break;
        }
    }
    return 0;
}

static int read_file(const char *path, Buffer *out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "Lattice-fout: kan '%s' niet lezen: %s\n", path,
                strerror(errno));
        return -1;
    }
    int rc = read_stream(f, out);
    if (rc)
        fprintf(stderr, "Lattice-fout: kan '%s' niet lezen: %s\n", path,
                strerror(errno));
    fclose(f);
    return rc;
}

/*
 * Returns 1 when no source-level error occurred for an executed program.
 * Language errors are printed on stderr after stdout has been flushed.
 */
static int execute_source(const char *source, int show_status)
{
    LatticeResult result;
    int rc = lattice_run_source(source, &result);
    if (result.output && result.output_len)
        fwrite(result.output, 1, result.output_len, stdout);
    fflush(stdout);
    if (rc) {
        fprintf(stderr, "%s\n", result.error);
    } else if (show_status && isatty(STDERR_FILENO)) {
        fprintf(stderr, "  [klaar · %lld oplossingen · %llu toewijzingen]\n",
                result.solutions, result.assignments);
    }
    lattice_result_free(&result);
    return rc == 0;
}

static void print_usage(FILE *out)
{
    fputs(
        "Lattice C — algemene programmeertaal met ingebouwde eindige-domeinoplosser\n"
        "Volledig in C geschreven; geen hostbestand of hostscript nodig.\n"
        "\n"
        "Gebruik:\n"
        "  lattice-c                       Start de interactieve REPL (terminal)\n"
        "  lattice-c repl                  Start de interactieve REPL\n"
        "  lattice-c run <bestand.lat>     Voer een Lattice-bronbestand uit\n"
        "  lattice-c eval '<bron>'         Voer broncode vanaf de opdrachtregel uit\n"
        "  lattice-c example N             Voer ingebouwd voorbeeld 1..5 uit\n"
        "  lattice-c examples              Toon de ingebouwde voorbeelden\n"
        "  lattice-c --help                Toon deze hulp\n"
        "  lattice-c --version             Toon de versie\n"
        "\n"
        "REPL-opdrachten: .help, .examples, .example N, .run, .clear, .version, .quit\n"
        "Zonder argumenten leest een niet-interactieve stdin als één programma.\n"
        "Tik in de REPL een programma in en sluit af met een lege regel.\n"
        "Bij open accolades blijft de prompt op invoer wachten.\n"
        "Elke inzending is een nieuw programma.\n",
        out);
}

static int command_examples(void)
{
    printf("Ingebouwde voorbeelden (%d):\n", lattice_example_count());
    for (int i = 0; i < lattice_example_count(); i++)
        printf("  %d  %s\n", i + 1, lattice_example_name(i));
    return 0;
}

static int command_example(const char *arg, int show_status)
{
    char *end = NULL;
    long num = strtol(arg ? arg : "", &end, 10);
    if (!arg || !end || *end != '\0' || num < 1 ||
        num > lattice_example_count()) {
        fprintf(stderr, "Lattice-fout: kies een voorbeeld van 1 tot en met %d\n",
                lattice_example_count());
        return 1;
    }
    const char *src = lattice_example_source((int)num - 1);
    if (isatty(STDERR_FILENO))
        fprintf(stderr, "voorbeeld %ld: %s\n", num,
                lattice_example_name((int)num - 1));
    return execute_source(src, show_status) ? 0 : 1;
}

/*
 * Brace/paren balance outside strings and line comments.  Returns -1 for an
 * unbalanced closing delimiter, otherwise the number of still-open groups.
 */
static int open_group_count(const char *s, size_t n)
{
    int open = 0;
    int in_string = 0;
    int escaped = 0;
    int in_comment = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (in_comment) {
            if (c == '\n')
                in_comment = 0;
            continue;
        }
        if (in_string) {
            if (escaped)
                escaped = 0;
            else if (c == '\\')
                escaped = 1;
            else if (c == '"' || c == '\n')
                in_string = 0;
            continue;
        }
        if (c == '#') {
            in_comment = 1;
        } else if (c == '"') {
            in_string = 1;
        } else if (c == '{' || c == '(' || c == '[') {
            open++;
        } else if (c == '}' || c == ')' || c == ']') {
            open--;
            if (open < 0)
                return -1;
        }
    }
    return open;
}

static int is_blank(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n')
            return 0;
    return 1;
}

static int repl_command(Buffer *acc, const char *line, int interactive,
                        int *quit)
{
    /* Only an exact leading dot is a REPL command; names like a.b are not
       part of Lattice syntax anyway. */
    const char *cmd = line;
    while (*cmd == ' ' || *cmd == '\t')
        cmd++;
    if (*cmd != '.')
        return 0;
    cmd++;
    if (strcmp(cmd, "help") == 0) {
        fputs(lattice_syntax_help(), stdout);
    } else if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0 ||
               strcmp(cmd, "q") == 0) {
        *quit = 1;
    } else if (strcmp(cmd, "examples") == 0) {
        command_examples();
    } else if (strcmp(cmd, "example") == 0) {
        fputs("Gebruik: .example N (N is 1..5)\n", stderr);
    } else if (strncmp(cmd, "example ", 8) == 0) {
        if (acc->len > 0) {
            fputs("Lattice C: eerst de open inzending afronden of .clear gebruiken\n",
                  stderr);
        } else {
            command_example(cmd + 8, 0);
        }
    } else if (strcmp(cmd, "clear") == 0) {
        acc->len = 0;
        if (acc->data)
            acc->data[0] = '\0';
    } else if (strcmp(cmd, "run") == 0) {
        if (acc->len == 0) {
            fputs("Lattice C: nog geen bron ingevoerd\n", stderr);
        } else if (open_group_count(acc->data, acc->len) > 0) {
            fputs("Lattice C: er staan nog open accolades\n", stderr);
        } else {
            execute_source(acc->data, interactive);
            acc->len = 0;
            acc->data[0] = '\0';
        }
    } else if (strcmp(cmd, "version") == 0) {
        puts(lattice_version());
    } else {
        fprintf(stderr, "onbekende REPL-opdracht '%s' — gebruik .help\n", cmd);
    }
    return 1;
}

static int run_repl(void)
{
    int interactive = isatty(STDIN_FILENO);
    if (interactive) {
        puts("Lattice C — interactieve interpreter (getallen, tekst, functies, eindige domeinen)");
        puts("Tik broncode in en druk op een lege regel om het uit te voeren.");
        puts("Typ .help voor de opdrachten, .run om anders uit te voeren, .quit om te stoppen.");
    }
    Buffer acc = {0};
    char *line = NULL;
    size_t linecap = 0;
    int quit = 0;
    while (!quit) {
        if (interactive) {
            fputs(acc.len == 0 ? "lattice› " : "      ...› ", stdout);
            fflush(stdout);
        }
        ssize_t got = getline(&line, &linecap, stdin);
        if (got < 0)
            break;
        size_t n = (size_t)got;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            n--;
        line[n] = '\0';
        if (acc.len == 0 && n == 0)
            continue;
        if (repl_command(&acc, line, interactive, &quit)) {
            if (quit)
                break;
            continue;
        }
        if (n == 0 && acc.len > 0) {
            int opening = open_group_count(acc.data, acc.len);
            if (opening > 0)
                continue;
            if (!is_blank(acc.data, acc.len))
                execute_source(acc.data, interactive);
            acc.len = 0;
            acc.data[0] = '\0';
            continue;
        }
        buf_append(&acc, line, n);
        buf_append(&acc, "\n", 1);
    }
    /*
     * EOF flushes a pending submission (a complete one still runs; an
     * incomplete one shows its syntax error).  ".quit" is an explicit abort,
     * so it must never execute the unsubmitted buffer.
     */
    if (!quit && acc.len > 0 && !is_blank(acc.data, acc.len))
        execute_source(acc.data, interactive);
    free(line);
    buf_free(&acc);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1) {
        if (isatty(STDIN_FILENO))
            return run_repl();
        Buffer src = {0};
        if (read_stream(stdin, &src)) {
            fputs("Lattice-fout: kan stdin niet lezen\n", stderr);
            buf_free(&src);
            return 1;
        }
        int ok = execute_source(src.data ? src.data : "", 0);
        buf_free(&src);
        return ok ? 0 : 1;
    }
    if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0 ||
        strcmp(argv[1], "help") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-V") == 0) {
        puts(lattice_version());
        return 0;
    }
    if (strcmp(argv[1], "repl") == 0) {
        if (argc != 2) {
            fputs("Lattice-fout: 'repl' verwacht geen argumenten\n", stderr);
            return 1;
        }
        return run_repl();
    }
    if (strcmp(argv[1], "examples") == 0) {
        return command_examples();
    }
    if (strcmp(argv[1], "example") == 0) {
        if (argc != 3) {
            fputs("Lattice-fout: 'example' verwacht een nummer van 1 tot en met 5\n",
                  stderr);
            return 1;
        }
        return command_example(argv[2], 0);
    }
    if (strcmp(argv[1], "eval") == 0) {
        if (argc != 3) {
            fputs("Lattice-fout: 'eval' verwacht precies één bronargument\n",
                  stderr);
            print_usage(stderr);
            return 1;
        }
        return execute_source(argv[2], 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "run") == 0) {
        if (argc != 3) {
            fputs("Lattice-fout: 'run' verwacht precies één bestandspad\n",
                  stderr);
            print_usage(stderr);
            return 1;
        }
        Buffer src = {0};
        if (read_file(argv[2], &src)) {
            buf_free(&src);
            return 1;
        }
        if (memchr(src.data ? src.data : "", '\0',
                   src.len ? src.len : 0) ||
            (src.data && memchr(src.data, '\0', src.len))) {
            fprintf(stderr,
                    "Lattice-fout: kan '%s' niet lezen: broncode bevat een NUL-teken\n",
                    argv[2]);
            buf_free(&src);
            return 1;
        }
        int ok = execute_source(src.data ? src.data : "", 0);
        buf_free(&src);
        return ok ? 0 : 1;
    }
    fprintf(stderr, "Lattice-fout: onbekend commando '%s'\n", argv[1]);
    print_usage(stderr);
    return 1;
}
