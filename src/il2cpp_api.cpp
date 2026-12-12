#include "il2cpp_api.h"
#include "log.h"
#include <Windows.h>

namespace
{
    HMODULE g_ga = nullptr;

#define IL2_FN(ret, name, ...) using name##_t = ret (*)(__VA_ARGS__); name##_t name = nullptr;
    IL2_FN(void*, il2cpp_domain_get)
    IL2_FN(void**, il2cpp_domain_get_assemblies, void* domain, size_t* count)
    IL2_FN(void*, il2cpp_assembly_get_image, void* assembly)
    IL2_FN(void*, il2cpp_class_from_name, void* image, const char* ns, const char* name)
    IL2_FN(void*, il2cpp_class_get_method_from_name, void* klass, const char* name, int argc)
    IL2_FN(void*, il2cpp_class_get_field_from_name, void* klass, const char* name)
    IL2_FN(void*, il2cpp_class_get_parent, void* klass)
    IL2_FN(void*, il2cpp_class_get_nested_types, void* klass, void** iter)
    IL2_FN(const char*, il2cpp_class_get_name, void* klass)
    IL2_FN(const char*, il2cpp_class_get_namespace, void* klass)
    IL2_FN(int32_t, il2cpp_class_value_size, void* klass, uint32_t* align)
    IL2_FN(void*, il2cpp_class_from_type, const void* type)
    IL2_FN(size_t, il2cpp_field_get_offset, void* field)
    IL2_FN(const void*, il2cpp_field_get_type, void* field)
    IL2_FN(void, il2cpp_field_static_get_value, void* field, void* value)
    IL2_FN(int, il2cpp_type_get_type, const void* type)
    IL2_FN(char*, il2cpp_type_get_name, const void* type)
    IL2_FN(const void*, il2cpp_method_get_return_type, void* method)
    IL2_FN(const void*, il2cpp_method_get_param, void* method, uint32_t index)
    IL2_FN(uint32_t, il2cpp_method_get_flags, void* method, uint32_t* iflags)
    IL2_FN(void*, il2cpp_object_get_class, void* obj)
    IL2_FN(void*, il2cpp_runtime_invoke, void* method, void* obj, void** params, void** exc)
    IL2_FN(void, il2cpp_format_exception, void* ex, char* message, int size)
    IL2_FN(void*, il2cpp_thread_attach, void* domain)
    IL2_FN(void*, il2cpp_class_get_methods, void* klass, void** iter)
    IL2_FN(const char*, il2cpp_method_get_name, void* method)
    IL2_FN(uint32_t, il2cpp_method_get_param_count, void* method)
    IL2_FN(void*, il2cpp_class_get_fields, void* klass, void** iter)
    IL2_FN(const char*, il2cpp_field_get_name, void* field)
    IL2_FN(int, il2cpp_field_get_flags, void* field)
#undef IL2_FN

    template <typename T> bool Resolve(T& fn, const char* name)
    {
        fn = reinterpret_cast<T>(GetProcAddress(g_ga, name));
        if (!fn) logs::Write("il2cpp: export %s missing", name);
        return fn != nullptr;
    }
}

bool il2::Init()
{
    for (int i = 0; i < 600 && !(g_ga = GetModuleHandleW(L"GameAssembly.dll")); ++i)
        Sleep(100);
    if (!g_ga)
    {
        logs::Write("il2cpp: GameAssembly.dll not loaded");
        return false;
    }

    bool ok = true;
#define R(name) ok &= Resolve(name, #name);
    R(il2cpp_domain_get) R(il2cpp_domain_get_assemblies) R(il2cpp_assembly_get_image) R(il2cpp_class_from_name)
    R(il2cpp_class_get_method_from_name) R(il2cpp_class_get_field_from_name) R(il2cpp_class_get_parent)
    R(il2cpp_class_get_nested_types) R(il2cpp_class_get_name) R(il2cpp_class_get_namespace) R(il2cpp_class_value_size)
    R(il2cpp_class_from_type) R(il2cpp_field_get_offset) R(il2cpp_field_get_type) R(il2cpp_field_static_get_value)
    R(il2cpp_type_get_type) R(il2cpp_type_get_name) R(il2cpp_method_get_return_type) R(il2cpp_method_get_param)
    R(il2cpp_method_get_flags) R(il2cpp_object_get_class) R(il2cpp_runtime_invoke) R(il2cpp_format_exception)
    R(il2cpp_thread_attach) R(il2cpp_class_get_methods) R(il2cpp_method_get_name) R(il2cpp_method_get_param_count)
    R(il2cpp_class_get_fields) R(il2cpp_field_get_name) R(il2cpp_field_get_flags)
#undef R
    if (!ok) return false;

    // The domain exists once the runtime has initialised; wait for the game's assembly to show up.
    for (int i = 0; i < 600; ++i)
    {
        if (il2cpp_domain_get() && Class("Game.Core", "Services")) break;
        Sleep(100);
    }
    AttachThisThread();
    return Class("Game.Core", "Services") != nullptr;
}

void il2::AttachThisThread()
{
    if (il2cpp_thread_attach && il2cpp_domain_get)
        il2cpp_thread_attach(il2cpp_domain_get());
}

void* il2::Class(const char* ns, const char* name)
{
    void* domain = il2cpp_domain_get ? il2cpp_domain_get() : nullptr;
    if (!domain) return nullptr;
    size_t count = 0;
    void** assemblies = il2cpp_domain_get_assemblies(domain, &count);
    for (size_t i = 0; i < count; ++i)
    {
        void* image = il2cpp_assembly_get_image(assemblies[i]);
        if (void* k = image ? il2cpp_class_from_name(image, ns, name) : nullptr)
            return k;
    }
    return nullptr;
}

void* il2::Nested(void* outer, const char* name)
{
    if (!outer) return nullptr;
    void* iter = nullptr;
    while (void* k = il2cpp_class_get_nested_types(outer, &iter))
        if (strcmp(il2cpp_class_get_name(k), name) == 0)
            return k;
    return nullptr;
}

void* il2::Method(void* klass, const char* name, int argc)
{
    for (void* k = klass; k; k = il2cpp_class_get_parent(k))
        if (void* m = il2cpp_class_get_method_from_name(k, name, argc))
            return m;
    return nullptr;
}

void* il2::Field(void* klass, const char* name)
{
    for (void* k = klass; k; k = il2cpp_class_get_parent(k))
        if (void* f = il2cpp_class_get_field_from_name(k, name))
            return f;
    return nullptr;
}

int il2::FieldOffset(void* klass, const char* name)
{
    void* f = Field(klass, name);
    return f ? static_cast<int>(il2cpp_field_get_offset(f)) : -1;
}

int il2::FieldTypeEnum(void* field)
{
    return field ? il2cpp_type_get_type(il2cpp_field_get_type(field)) : 0;
}

void* il2::ClassFromFieldType(void* field)
{
    return field ? il2cpp_class_from_type(il2cpp_field_get_type(field)) : nullptr;
}

bool il2::StaticGet(void* klass, const char* name, void* out)
{
    void* f = Field(klass, name);
    if (!f) return false;
    il2cpp_field_static_get_value(f, out);
    return true;
}

int il2::ReturnTypeEnum(void* method)
{
    return method ? il2cpp_type_get_type(il2cpp_method_get_return_type(method)) : 0;
}

int il2::ParamTypeEnum(void* method, int index)
{
    const void* t = method ? il2cpp_method_get_param(method, index) : nullptr;
    return t ? il2cpp_type_get_type(t) : 0;
}

const char* il2::ParamTypeName(void* method, int index)
{
    const void* t = method ? il2cpp_method_get_param(method, index) : nullptr;
    return t ? il2cpp_type_get_name(t) : "?";
}

bool il2::IsStatic(void* method)
{
    uint32_t iflags = 0;
    return method && (il2cpp_method_get_flags(method, &iflags) & METHOD_STATIC);
}

const char* il2::ClassName(void* klass) { return klass ? il2cpp_class_get_name(klass) : "null"; }
const char* il2::ClassNs(void* klass)   { return klass ? il2cpp_class_get_namespace(klass) : ""; }
void*       il2::ObjClass(void* obj)    { return obj ? il2cpp_object_get_class(obj) : nullptr; }

int il2::ValueSize(void* klass)
{
    uint32_t align = 0;
    return klass ? il2cpp_class_value_size(klass, &align) : 0;
}

void* il2::Invoke(void* method, void* obj, void** args, bool* ok)
{
    if (ok) *ok = false;
    if (!method) return nullptr;
    void* exc = nullptr;
    void* result = il2cpp_runtime_invoke(method, obj, args, &exc);
    if (exc)
    {
        char msg[1024] = {};
        il2cpp_format_exception(exc, msg, sizeof(msg));
        logs::Write("il2cpp: exception in invoke: %s", msg);
        return nullptr;
    }
    if (ok) *ok = true;
    return result;
}

void* il2::MethodByParam(void* klass, const char* name, int argc, int paramIndex, int typeEnum)
{
    for (void* k = klass; k; k = il2cpp_class_get_parent(k))
    {
        void* iter = nullptr;
        while (void* m = il2cpp_class_get_methods(k, &iter))
        {
            if ((int)il2cpp_method_get_param_count(m) != argc || strcmp(il2cpp_method_get_name(m), name) != 0) continue;
            if (ParamTypeEnum(m, paramIndex) == typeEnum) return m;
        }
    }
    return nullptr;
}

std::vector<std::pair<std::string, int>> il2::EnumValues(void* enumClass)
{
    std::vector<std::pair<std::string, int>> out;
    if (!enumClass) return out;
    void* iter = nullptr;
    while (void* f = il2cpp_class_get_fields(enumClass, &iter))
    {
        if (!(il2cpp_field_get_flags(f) & 0x40)) continue;   // FIELD_ATTRIBUTE_LITERAL
        int v = 0;
        il2cpp_field_static_get_value(f, &v);
        out.emplace_back(il2cpp_field_get_name(f), v);
    }
    return out;
}

std::string il2::Utf8(void* str)
{
    if (!str) return {};
    int len = *reinterpret_cast<int*>(static_cast<char*>(str) + 0x10);
    if (len <= 0 || len > 4096) return {};
    const wchar_t* chars = reinterpret_cast<const wchar_t*>(static_cast<char*>(str) + 0x14);
    int n = WideCharToMultiByte(CP_UTF8, 0, chars, len, nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, chars, len, out.data(), n, nullptr, nullptr);
    return out;
}
