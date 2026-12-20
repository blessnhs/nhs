#ifndef JG_QJS_ERRNO_H
#define JG_QJS_ERRNO_H
extern int jg_qjs_errno;
#define errno jg_qjs_errno
#define ENOMEM 12
#define EINVAL 22
#define ERANGE 34
#define EOVERFLOW 75
#define EAGAIN 11
#define ETIMEDOUT 110
#endif
