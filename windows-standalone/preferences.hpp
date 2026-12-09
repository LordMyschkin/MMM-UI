#pragma once

namespace preferences {
constexpr wchar_t key[] = L"Software\\LordMyschkin\\MMM-UI Standalone";

inline std::vector<wchar_t> read(const wchar_t* name, DWORD flags) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, flags, nullptr, nullptr, &bytes) ||
        bytes > 16 * 1024 * 1024 || bytes % sizeof(wchar_t)) return {};
    std::vector<wchar_t> result(bytes / sizeof(wchar_t) + 2, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, flags, nullptr, result.data(), &bytes)) return {};
    return result;
}

inline std::wstring string(const wchar_t* name) {
    auto value = read(name, RRF_RT_REG_SZ);
    return value.empty() ? L"" : std::wstring(value.data());
}

inline int integer(const wchar_t* name, int fallback) {
    DWORD value = 0, bytes = sizeof value;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &value, &bytes)
        ? fallback : static_cast<int>(value);
}

inline std::vector<std::wstring> list(const wchar_t* name) {
    auto raw = read(name, RRF_RT_REG_MULTI_SZ);
    std::vector<std::wstring> entries;
    for (const wchar_t* current = raw.data(); !raw.empty() && *current;) {
        auto& entry = entries.emplace_back(current);
        current += entry.size() + 1;
    }
    return entries;
}

class Writer {
public:
    Writer() { RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key_, nullptr); }
    ~Writer() { if (key_) RegCloseKey(key_); }
    void string(const wchar_t* name, const std::wstring& value) {
        write(name, REG_SZ, value.c_str(), (value.size() + 1) * sizeof(wchar_t));
    }
    void integer(const wchar_t* name, int value) {
        DWORD data = static_cast<DWORD>(value);
        write(name, REG_DWORD, &data, sizeof data);
    }
    void list(const wchar_t* name, const std::vector<std::wstring>& values) {
        std::wstring data;
        for (const auto& value : values) {
            if (value.empty()) continue;
            data.append(value);
            data.push_back(L'\0');
        }
        data.push_back(L'\0');
        if (data.size() == 1) data.push_back(L'\0');
        write(name, REG_MULTI_SZ, data.data(), data.size() * sizeof(wchar_t));
    }
private:
    void write(const wchar_t* name, DWORD type, const void* value, size_t bytes) {
        if (key_) RegSetValueExW(key_, name, 0, type, reinterpret_cast<const BYTE*>(value), static_cast<DWORD>(bytes));
    }
    HKEY key_ = nullptr;
};
}
