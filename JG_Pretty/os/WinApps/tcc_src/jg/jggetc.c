/* jggetc.c - reading characters; see jgcrt.c. The ones of jgrt.dll read one byte at a time and so never see that a \r
 * belongs to a \n; in a file opened as text these here return only the \n */
#include <stddef.h>
typedef struct _iobuf FILE;
size_t fread(void* p, size_t size, size_t n, FILE* f);
int    ungetc(int c, FILE* f);
int    _fileno(FILE* f);
int    _setmode(int fd, int mode);
FILE*  __acrt_iob_func(unsigned i);
#define BINARY 0x8000
int fgetc(FILE* f)
{
    unsigned char c, n;
    int old;
    if (fread(&c, 1, 1, f) != 1) return -1;
    if (c != '\r') return c;
    old = _setmode(_fileno(f), BINARY);
    if (old != -1) _setmode(_fileno(f), old);
    if (old == BINARY || fread(&n, 1, 1, f) != 1) return c;
    if (n == '\n') return n;
    ungetc(n, f);
    return c;
}
int getc(FILE* f) { return fgetc(f); }
int getchar(void) { return fgetc(__acrt_iob_func(0)); }
char* fgets(char* s, int cap, FILE* f)
{
    int n = 0, c;
    while (n < cap - 1 && (c = fgetc(f)) != -1) { s[n++] = (char)c; if (c == '\n') break; }
    if (!n) return 0;
    s[n] = 0;
    return s;
}
