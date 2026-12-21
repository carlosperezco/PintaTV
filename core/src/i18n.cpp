/**
 * @file i18n.cpp
 * @brief Traducciones.
 */
#include "vtvcore/i18n.h"
#include "vtvcore/util.h"

#include <cstdlib>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace vtv {

bool Translator::load(const std::filesystem::path& file, const std::string& language)
{
    std::string data;
    if (!util::readFile(file, data)) return false;
    texts_.clear();
    for (std::string_view line : util::split(data, '\n')) {
        line = util::trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key(util::trim(line.substr(0, eq)));
        const std::string_view raw = util::trim(line.substr(eq + 1));
        std::string val;
        val.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size()) {
                const char n = raw[i + 1];
                if (n == 'n') { val += '\n'; ++i; continue; }
                if (n == 't') { val += '\t'; ++i; continue; }
                if (n == '\\') { val += '\\'; ++i; continue; }
            }
            val += raw[i];
        }
        texts_[key] = std::move(val);
    }
    language_ = language;
    return true;
}

std::string Translator::tr(const std::string& key) const
{
    auto it = texts_.find(key);
    return it == texts_.end() ? key : it->second;
}

namespace i18n {

Translator& global()
{
    static Translator t;
    return t;
}

std::string systemLanguage()
{
#ifdef _WIN32
    const LANGID id = GetUserDefaultUILanguage();
    switch (PRIMARYLANGID(id)) {
    case LANG_SPANISH: return "es";
    case LANG_ITALIAN: return "it";
    default: return "en";
    }
#else
    for (const char* var : {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* v = std::getenv(var);
        if (!v || !*v) continue;
        const std::string s = util::toLower(v);
        if (util::startsWith(s, "es")) return "es";
        if (util::startsWith(s, "it")) return "it";
        if (s != "c" && s != "posix") return "en";
    }
    return "en";
#endif
}

} // namespace i18n
} // namespace vtv
