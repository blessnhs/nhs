#pragma once
#include "vcruntime_exception.h"
#pragma clang system_header
#pragma pack(push, 8)
class type_info { public:
    type_info(const type_info&) = delete; type_info& operator=(const type_info&) = delete;
    size_t hash_code() const noexcept { return __std_type_info_hash(&_Data); } bool operator==(const type_info& o) const noexcept { return __std_type_info_compare(&_Data, &o._Data) == 0; } bool operator!=(const type_info& o) const noexcept { return __std_type_info_compare(&_Data, &o._Data) != 0; } bool before(const type_info& o) const noexcept { return __std_type_info_compare(&_Data, &o._Data) < 0; }
    const char* name() const noexcept { return __std_type_info_name(&_Data, &__type_info_root_node); } const char* raw_name() const noexcept { return _Data._DecoratedName; } virtual ~type_info() noexcept;
private: mutable __std_type_info_data _Data; };
namespace std { using ::type_info; 
class bad_cast : public exception { public: bad_cast() noexcept : exception("bad cast", 1) {} static bad_cast __construct_from_string_literal(const char* const m) noexcept { return bad_cast(m, 1); } private: bad_cast(const char* const m, int) noexcept : exception(m, 1) {} };
class bad_typeid : public exception { public: bad_typeid() noexcept : exception("bad typeid", 1) {} static bad_typeid __construct_from_string_literal(const char* const m) noexcept { return bad_typeid(m, 1); } private: friend class __non_rtti_object; bad_typeid(const char* const m, int) noexcept : exception(m, 1) {} };
class __non_rtti_object : public bad_typeid { public: static __non_rtti_object __construct_from_string_literal(const char* const m) noexcept { return __non_rtti_object(m, 1); } private: __non_rtti_object(const char* const m, int) noexcept : bad_typeid(m, 1) {} };
}
#pragma pack(pop)
