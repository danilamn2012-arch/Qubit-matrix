#pragma once
#include "cJSON.h"
#include <memory>
#include <string>

namespace qubit {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
inline Json object() { return {cJSON_CreateObject(), cJSON_Delete}; }
inline Json array() { return {cJSON_CreateArray(), cJSON_Delete}; }
inline Json parse(const std::string &text) {
    int depth = 0;
    bool quoted = false, escaped = false;
    for (char ch : text) {
        if (ch == '\0') return {nullptr, cJSON_Delete};
        if (quoted) {
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') quoted = false;
        } else if (ch == '"') quoted = true;
        else if ((ch == '{' || ch == '[') && ++depth > 32) return {nullptr, cJSON_Delete};
        else if ((ch == '}' || ch == ']') && --depth < 0) return {nullptr, cJSON_Delete};
    }
    if (depth || quoted) return {nullptr, cJSON_Delete};
    return {cJSON_ParseWithLengthOpts(text.c_str(), text.size() + 1, nullptr, true), cJSON_Delete};
}
inline const cJSON *get(const cJSON *object, const char *name) { return cJSON_GetObjectItemCaseSensitive(object, name); }
inline std::string stringOf(const cJSON *value) {
    return cJSON_IsString(value) && value->valuestring ? std::string(value->valuestring) : std::string{};
}
inline std::string field(const cJSON *object, const char *name) { return stringOf(get(object, name)); }
inline int number(const cJSON *object, const char *name, int fallback = 0) {
    auto *item = get(object, name);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}
inline void put(cJSON *object, const char *name, const std::string &value) {
    cJSON_AddStringToObject(object, name, value.c_str());
}
inline std::string stringify(const cJSON *root) {
    auto *text = cJSON_PrintUnformatted(root);
    std::string encoded = text ? text : "";
    cJSON_free(text);
    return encoded;
}
} // namespace qubit
