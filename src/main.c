#include "mibicc.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
TargetOS target_os = TARGET_WINDOWS;
#else
TargetOS target_os = TARGET_LINUX;
#endif

#define MAX_SOURCE_BYTES (32 * 1024 * 1024)

static char *read_file(const char *path) {
    FILE *fp = (strcmp(path, "-") == 0) ? stdin : fopen(path, "rb");
    if (!fp)
        error("cannot open %s: %s", path, strerror(errno));

    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf)
        error("out of memory");

    for (;;) {
        if (cap - len < 2048) {
            if (cap >= MAX_SOURCE_BYTES)
                error("input file %s exceeds maximum size", path);
            size_t new_cap = cap * 2;
            if (new_cap > MAX_SOURCE_BYTES)
                new_cap = MAX_SOURCE_BYTES;
            char *next = realloc(buf, new_cap);
            if (!next)
                error("out of memory");
            buf = next;
            cap = new_cap;
        }

        size_t n = fread(buf + len, 1, cap - len - 2, fp);
        len += n;
        if (n == 0) {
            if (ferror(fp))
                error("failed while reading %s: %s", path, strerror(errno));
            break;
        }
    }

    if (fp != stdin)
        fclose(fp);

    if (len == 0 || buf[len - 1] != '\n')
        buf[len++] = '\n';
    buf[len] = '\0';
    return buf;
}

Token *tokenize_file(const char *path) {
    char *source = read_file(path);
    return tokenize((char *)path, source);
}

static FILE *open_output(const char *path) {
    if (!path || strcmp(path, "-") == 0)
        return stdout;

    FILE *fp = fopen(path, "w");
    if (!fp)
        error("cannot open output file %s: %s", path, strerror(errno));
    return fp;
}

static void print_usage(const char *prog) {
    printf("Usage: %s [options] <file.c | ->\n", prog);
    printf("       %s [options] -e \"<code>\"\n", prog);
    printf("Options:\n");
    printf("  --target=linux    Emit assembly for x86-64 Linux (System V AMD64 ABI)\n");
    printf("  --target=windows  Emit assembly for x86-64 Windows (Microsoft x64 ABI)\n");
    printf("  -o <path>         Write assembly output to <path> instead of stdout\n");
    printf("  -e <code>         Compile inline C source string\n");
    printf("  -h, --help        Show this help message\n");
}

int main(int argc, char **argv) {
    const char *opt_o = NULL;
    const char *opt_e = NULL;
    const char *input_path = NULL;
    bool parse_flags = true;

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (parse_flags && strcmp(arg, "--") == 0) {
            parse_flags = false;
            continue;
        }

        if (parse_flags && (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0)) {
            print_usage(argv[0]);
            return 0;
        }

        if (parse_flags && strncmp(arg, "--target=", 9) == 0) {
            const char *target = arg + 9;
            if (strcmp(target, "linux") == 0)
                target_os = TARGET_LINUX;
            else if (strcmp(target, "windows") == 0)
                target_os = TARGET_WINDOWS;
            else
                error("unknown target: %s (supported: linux, windows)", target);
            continue;
        }

        if (parse_flags && strcmp(arg, "-o") == 0) {
            if (++i >= argc)
                error("missing filename after '-o'");
            opt_o = argv[i];
            continue;
        }

        if (parse_flags && strncmp(arg, "-o", 2) == 0 && arg[2] != '\0') {
            opt_o = arg + 2;
            continue;
        }

        if (parse_flags && strcmp(arg, "-e") == 0) {
            if (++i >= argc)
                error("missing program string after '-e'");
            opt_e = argv[i];
            continue;
        }

        if (parse_flags && arg[0] == '-' && arg[1] != '\0') {
            error("unknown option: %s", arg);
        }

        if (input_path)
            error("unexpected extra input: %s", arg);
        input_path = arg;
    }

    if (opt_e && input_path)
        error("cannot combine '-e' with input file '%s'", input_path);
    if (!opt_e && !input_path)
        error("usage: %s [options] <file.c | - | -e code>", argv[0]);

    char *filename = opt_e ? "<cli>" : (strcmp(input_path, "-") == 0 ? "<stdin>" : (char *)input_path);
    char *source = opt_e ? strndup_len(opt_e, (int)strlen(opt_e)) : read_file(input_path);

    Token *tok = tokenize(filename, source);
    tok = preprocess(tok);
    Program *prog = parse(tok);

    FILE *out = open_output(opt_o);
    codegen(prog, out);

    if (out != stdout) {
        if (fclose(out) != 0)
            error("failed writing output file %s", opt_o);
    }

    return 0;
}
