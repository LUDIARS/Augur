// Domain: test-lifecycle
#pragma once
// schema を通った台帳・実行記録の項目を読む小さな関数 (ledger の中だけで使う)
#include "support/zod.hpp"

#include <algorithm>
#include <string>

namespace augur {

inline const std::string& text_at(const zod::Json& object, const char* key) {
    return object.at(key).get_ref<const std::string&>();
}

inline bool includes(const zod::Json& list, const std::string& item) {
    return std::any_of(list.begin(), list.end(),
                       [&](const zod::Json& value) { return value == item; });
}

// value?.[key]: object でないとき・無いときは nullptr
inline const zod::Json* member(const zod::Json& value, const char* key) {
    if (!value.is_object()) return nullptr;
    const auto found = value.find(key);
    return found == value.end() ? nullptr : &*found;
}

} // namespace augur
