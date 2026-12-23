/*
 * Lattice C interpreter — public C API.
 *
 * The interpreter core is pure C11.  Both the command-line executable and
 * the macOS application link against this same core.
 */
#ifndef LATTICE_C_H
#define LATTICE_C_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int ok;                       /* 1 when no language error occurred */
    int line;                     /* error line, or 0 */
    char error[768];              /* "Lattice-fout [regel N]: ..." text */
    char *output;                 /* stdout produced before the error */
    size_t output_len;
    long long solutions;          /* solutions found by the last solve */
    unsigned long long assignments; /* assignments examined by all solves */
    char **lines;                 /* print lines captured inside solve blocks */
    size_t line_count;            /* number of captured line pointers */
    int lines_truncated;          /* 1 when more than 800 lines were printed */
} LatticeResult;

/*
 * Run one complete Lattice source program.
 * The result must be released with lattice_result_free().
 * Returns 0 on success, 1 on a language/OS error.  It never longjmps and
 * never calls exit() for language errors.
 */
int lattice_run_source(const char *source, LatticeResult *result);

void lattice_result_free(LatticeResult *result);

const char *lattice_version(void);

/* Embedded examples: index 0..lattice_example_count()-1. */
int lattice_example_count(void);
const char *lattice_example_name(int index);
const char *lattice_example_source(int index);

/* Short, self-contained reference text shown by the GUI and REPL. */
const char *lattice_syntax_help(void);

#ifdef __cplusplus
}
#endif

#endif
