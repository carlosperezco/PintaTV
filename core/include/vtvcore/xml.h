/**
 * @file xml.h
 * @brief Lector XML mínimo, suficiente para SOAP, GENA y DIDL-Lite.
 *
 * No procesa DTD ni entidades externas (no hay riesgo XXE). Los nombres se
 * guardan sin el prefijo de espacio de nombres en @c name y completos en @c qname.
 */
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vtv {

struct XmlNode {
    std::string name;   ///< Nombre local ("Body" para "s:Body").
    std::string qname;  ///< Nombre completo.
    std::vector<std::pair<std::string, std::string>> attributes; ///< Nombres completos.
    std::string text;   ///< Texto directo del elemento (entidades ya resueltas).
    std::vector<XmlNode> children;

    /// Primer hijo directo con ese nombre local (o nullptr).
    const XmlNode* child(std::string_view localName) const;
    /// Primer hijo elemento (o nullptr).
    const XmlNode* firstChild() const;
    /// Texto (sin espacios a los lados) del primer hijo con ese nombre, o vacío.
    std::string childText(std::string_view localName) const;
    /// Atributo por nombre local (o nullptr).
    const std::string* attribute(std::string_view localName) const;
    /// Búsqueda en profundidad por nombre local, incluyendo este nodo.
    const XmlNode* find(std::string_view localName) const;
};

/// Analiza un documento. Devuelve false (y el motivo en @p error) si no es válido.
bool parseXml(std::string_view doc, XmlNode& root, std::string* error = nullptr);

} // namespace vtv
