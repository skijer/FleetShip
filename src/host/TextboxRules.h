#pragma once

#include <array>
#include <string>
#include <string_view>

// The placeholders the games print when a hint, a translation or a substitution went missing.
inline std::string FindForbiddenTextboxText(const std::string& text) {
    static constexpr std::array<std::string_view, 7> kForbidden = {
        "No Hint", "Unknown Location", "ERROR", "TranslateThis", "{{", "}}", "NO HINTKEY",
    };
    for (std::string_view forbidden : kForbidden) {
        if (text.find(forbidden) != std::string::npos) {
            return std::string(forbidden);
        }
    }
    return "";
}
