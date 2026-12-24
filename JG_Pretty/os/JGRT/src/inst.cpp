/* inst.cpp - the stream classes for char and wchar_t, all members, to be found by programs */
#include <fstream>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <locale>
namespace std {
#define E __declspec(dllexport)
#define ALL(C) template class E basic_streambuf<C>; template class E basic_ios<C>; template class E basic_istream<C>; template class E basic_ostream<C>; template class E basic_iostream<C>; \
    template class E num_get<C>; template class E num_put<C>; template class E time_get<C>; template class E time_put<C>;
ALL(char) ALL(wchar_t)
template class E codecvt<char, char, mbstate_t>;
}
