#pragma once
// Thin wrapper over the il2cpp runtime exports of GameAssembly.dll.
// Everything is looked up by name at runtime, so a game update that only moves
// fields around keeps working; renamed classes/fields show up in trainer.log.
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

struct Vec3  { float x, y, z; };
struct Vec3i { int x, y, z; };

namespace il2
{
    // IL2CPP_TYPE_* values from il2cpp-blob.h
    enum TypeEnum : int
    {
        T_VOID = 0x01, T_BOOLEAN = 0x02, T_CHAR = 0x03, T_I1 = 0x04, T_U1 = 0x05, T_I2 = 0x06, T_U2 = 0x07,
        T_I4 = 0x08, T_U4 = 0x09, T_I8 = 0x0a, T_U8 = 0x0b, T_R4 = 0x0c, T_R8 = 0x0d, T_STRING = 0x0e,
        T_VALUETYPE = 0x11, T_CLASS = 0x12, T_GENERICINST = 0x15, T_OBJECT = 0x1c, T_SZARRAY = 0x1d,
    };
    constexpr uint32_t METHOD_STATIC = 0x0010;

    bool Init();                // resolves exports + attaches this thread
    void AttachThisThread();

    void*       Class(const char* ns, const char* name);                 // searches every loaded assembly
    void*       Nested(void* outer, const char* name);
    void*       Method(void* klass, const char* name, int argc);         // walks parents too
    void*       Field(void* klass, const char* name);
    int         FieldOffset(void* klass, const char* name);              // -1 if missing
    int         FieldTypeEnum(void* field);
    bool        StaticGet(void* klass, const char* name, void* out);     // also reads consts
    int         ReturnTypeEnum(void* method);
    int         ParamTypeEnum(void* method, int index);
    const char* ParamTypeName(void* method, int index);
    bool        IsStatic(void* method);
    const char* ClassName(void* klass);
    const char* ClassNs(void* klass);
    void*       ObjClass(void* obj);
    int         ValueSize(void* klass);                                  // size of a value type's data
    void*       ClassFromFieldType(void* field);
    // Overload picker: the method whose parameter `paramIndex` has this IL2CPP_TYPE_* (e.g. T_CLASS vs T_STRING).
    void*       MethodByParam(void* klass, const char* name, int argc, int paramIndex, int typeEnum);
    std::vector<std::pair<std::string, int>> EnumValues(void* enumClass);   // literal fields, declaration order
    std::string Utf8(void* il2cppString);                                    // System.String -> UTF-8

    inline void* Ptr(void* method) { return method ? *reinterpret_cast<void**>(method) : nullptr; }

    // runtime_invoke. Reference results are returned as-is, value-type results come back boxed:
    // use Unbox<T>(). ok=false when the method threw (the exception is logged).
    void* Invoke(void* method, void* obj, void** args, bool* ok = nullptr);

    template <typename T> T Unbox(void* boxed, T fallback = T{})
    {
        if (!boxed) return fallback;
        T v;
        std::memcpy(&v, static_cast<char*>(boxed) + 0x10, sizeof(T));
        return v;
    }

    template <typename T> T Get(void* obj, int offset, T fallback = T{})
    {
        if (!obj || offset < 0) return fallback;
        return *reinterpret_cast<T*>(static_cast<char*>(obj) + offset);
    }

    // Il2CppArray: klass, monitor, bounds, max_length, then the data.
    inline uint64_t ArrayLength(void* arr) { return arr ? *reinterpret_cast<uint64_t*>(static_cast<char*>(arr) + 0x18) : 0; }
    template <typename T> T* ArrayData(void* arr) { return reinterpret_cast<T*>(static_cast<char*>(arr) + 0x20); }

    // System.Collections.Generic.List<T>: _items at 0x10, _size at 0x18
    inline void* ListItems(void* list) { return list ? *reinterpret_cast<void**>(static_cast<char*>(list) + 0x10) : nullptr; }
    inline int   ListSize(void* list)  { return list ? *reinterpret_cast<int*>(static_cast<char*>(list) + 0x18) : 0; }
}
