/* jgold.c - the same functions under their names without _ ; see jgcrt.c */
#include <stddef.h>
typedef struct _iobuf FILE;
char* _strdup(const char* s);
int   _stricmp(const char* a, const char* b), _strnicmp(const char* a, const char* b, size_t n);
char *_strlwr(char* s), *_strupr(char* s), *_strrev(char* s), *_getcwd(char* out, int cap);
int   _unlink(const char* p), _mkdir(const char* p), _rmdir(const char* p), _chdir(const char* p), _access(const char* p, int how);
int   _fileno(FILE* f), _read(int fd, void* p, unsigned n), _write(int fd, const void* p, unsigned n), _close(int fd), _isatty(int fd);
long  _lseek(int fd, long to, int from);
int   _open(const char* p, int flags, int mode);
FILE* _fdopen(int fd, const char* mode);
char* strdup(const char* s) { return _strdup(s); }
int   stricmp(const char* a, const char* b) { return _stricmp(a, b); }
int   strcasecmp(const char* a, const char* b) { return _stricmp(a, b); }
int   strcmpi(const char* a, const char* b) { return _stricmp(a, b); }
int   strnicmp(const char* a, const char* b, size_t n) { return _strnicmp(a, b, n); }
int   strncasecmp(const char* a, const char* b, size_t n) { return _strnicmp(a, b, n); }
char* strlwr(char* s) { return _strlwr(s); }
char* strupr(char* s) { return _strupr(s); }
char* strrev(char* s) { return _strrev(s); }
char* getcwd(char* out, int cap) { return _getcwd(out, cap); }
int   unlink(const char* p) { return _unlink(p); }
int   mkdir(const char* p) { return _mkdir(p); }
int   rmdir(const char* p) { return _rmdir(p); }
int   chdir(const char* p) { return _chdir(p); }
int   access(const char* p, int how) { return _access(p, how); }
int   fileno(FILE* f) { return _fileno(f); }
int   read(int fd, void* p, unsigned n) { return _read(fd, p, n); }
int   write(int fd, const void* p, unsigned n) { return _write(fd, p, n); }
int   close(int fd) { return _close(fd); }
int   isatty(int fd) { return _isatty(fd); }
long  lseek(int fd, long to, int from) { return _lseek(fd, to, from); }
int   open(const char* p, int flags, int mode) { return _open(p, flags, mode); }
FILE* fdopen(int fd, const char* mode) { return _fdopen(fd, mode); }
