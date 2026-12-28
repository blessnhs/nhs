/* jgtcc.c - only for tcc.exe: starting another compiler (-m32) is not possible on JG OS */
int _spawnvp(int mode, const char* name, char* const* argv) { return -1; }
int _cwait(int* status, long long process, int action) { return -1; }
unsigned SearchPathA(const char* p, const char* f, const char* e, unsigned n, char* out, char** part) { return 0; }
