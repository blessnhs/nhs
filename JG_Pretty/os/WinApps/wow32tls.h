// What the C runtime of Windows provides for __declspec(thread) variables: the TLS directory of the image
__asm__(".globl __tls_array\n.set __tls_array, 0x2C");
unsigned int _tls_index;
__attribute__((section(".tls"), used)) char _tls_start;
__attribute__((section(".tls$ZZZ"), used)) char _tls_end;
__attribute__((section(".rdata$T"), used)) const struct { void *start, *end, *index, *callbacks; unsigned int zero, flags; }
    _tls_used = { &_tls_start, &_tls_end, &_tls_index, 0, 0, 0 };
