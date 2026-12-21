/**
 * @file i18n.h
 * @brief Traducciones en archivos "clave = valor" (lang/es.lang, en.lang, it.lang).
 */
#pragma once

#include <filesystem>
#include <map>
#include <string>

namespace vtv {

class Translator {
public:
    /// Carga un archivo de idioma. Admite \\n y \\t en los valores.
    bool load(const std::filesystem::path& file, const std::string& language);
    /// Texto traducido, o la propia clave si falta.
    std::string tr(const std::string& key) const;
    const std::string& language() const { return language_; }

private:
    std::map<std::string, std::string> texts_;
    std::string language_;
};

namespace i18n {

/// Traductor global de la aplicación.
Translator& global();
inline std::string tr(const std::string& key) { return global().tr(key); }
/// Idioma del sistema reducido a "es", "en" o "it" (inglés si no es ninguno de ellos).
std::string systemLanguage();

} // namespace i18n
} // namespace vtv
