#include <iostream>
#include <string>
#include <stdexcept>
#include <sstream>
#include <fstream>
#include <memory>
#include <vector>
#include <map>
#include <thread>
#include <mutex>
#include <condition_variable>
#include "Windows.h"
struct A { int n; A(int x) : n(x) { printf("A%d ", n); } ~A() { printf("~A%d ", n); } };
struct B1 { virtual ~B1() {} int b = 1; }; struct B2 { virtual ~B2() {} int c = 2; }; struct DD : B1, virtual B2 { int d = 3; };
struct My : std::runtime_error { std::string s; My(const char* w) : std::runtime_error(w), s("payload that is long enough to live on the heap") {} };
int deep(int n) { A a(n); if (!n) throw My("deep"); return deep(n - 1) + 1; }
void re() { A a(50); try { A b(51); deep(1); } catch (std::exception& e) { A c(52); printf("[mid %s] ", e.what()); throw; } }
void nested() { try { try { throw 1; } catch (int i) { A a(60); try { throw std::string("two"); } catch (std::string& s) { printf("[in %s with %d] ", s.c_str(), i); } throw 3.5; } } catch (double d) { printf("[double %g] ", d); } }
struct Bad { ~Bad() noexcept(false) { try { throw 7; } catch (int x) { printf("[dtor %d %d] ", x, (int)std::uncaught_exceptions()); } } };
std::mutex g_m; std::condition_variable g_c; int g_n; thread_local int g_t = 5;
int main()
{
    setvbuf(stdout,0,_IONBF,0);
    printf("start %d %s %5.2f %-6s| %08x %lld %e %g\n", 42, "text", 3.14159, "ab", 0xBEEF, -1234567890123LL, 12345.678, 0.0001);
    try { deep(3); } catch (My& e) { printf("\ncaught %s / %s\n", e.what(), e.s.c_str()); }
    try { re(); } catch (My e) { printf("\nouter %s %s\n", e.what(), e.s.c_str()); }
    nested(); puts(""); try { Bad b; throw 1; } catch (...) { puts("[any]"); }
    for (int i = 0; i < 3; ++i) try { if (i == 1) continue; throw i; } catch (int k) { printf("loop %d ", k); }
    puts(""); DD d; B1* p = &d; B2* q = dynamic_cast<B2*>(p); DD* r = dynamic_cast<DD*>(q); printf("cast %d %d %d\n", q ? q->c : -1, r ? r->d : -1, dynamic_cast<A*>((A*)0) == 0); try { B2 z; B2& y = z; (void)dynamic_cast<DD&>(y); } catch (std::bad_cast& e) { puts(e.what()); }
    std::exception_ptr ep; try { throw My("kept"); } catch (...) { ep = std::current_exception(); } try { std::rethrow_exception(ep); } catch (std::exception& e) { printf("again %s\n", e.what()); }
    std::ostringstream o; o << "stream " << 12 << ' ' << 3.5 << ' ' << std::hex << 255 << std::boolalpha << true; std::cout << o.str() << std::endl; std::istringstream in("17 2.25 word"); int a; double b; std::string w; in >> a >> b >> w; std::cout << a + 1 << ' ' << b * 2 << ' ' << w << "\n";
    { std::ofstream f("jgtest.txt"); f << "line one\nline two\n"; } { std::ifstream f("jgtest.txt"); std::string l; while (std::getline(f, l)) std::cout << "<" << l << ">"; std::cout << "\n"; } remove("jgtest.txt");
    std::vector<std::thread> t; for (int i = 0; i < 8; ++i) t.emplace_back([i] { ++g_t; std::unique_lock<std::mutex> l(g_m); g_n += i + g_t; g_c.notify_all(); try { throw i; } catch (int x) { g_n += x; } }); { std::unique_lock<std::mutex> l(g_m); g_c.wait(l, [] { return g_n >= 28 * 2 + 48; }); } for (auto& x : t) x.join(); printf("threads %d %d\n", g_n, g_t);
    std::map<std::string, int> m; for (int i = 0; i < 1000; ++i) m["k" + std::to_string(i * 7919 % 1000)] = i; printf("map %zu %d\n", m.size(), m["k7"]);
    try { std::string().at(3); } catch (std::out_of_range& e) { puts(e.what()); }
    return 7;
}
