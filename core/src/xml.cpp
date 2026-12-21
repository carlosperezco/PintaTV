/**
 * @file xml.cpp
 * @brief Lector XML mínimo (descendente recursivo).
 */
#include "vtvcore/xml.h"
#include "vtvcore/util.h"

namespace vtv {

namespace {

std::string_view localName(std::string_view q)
{
    const size_t c = q.find(':');
    return c == std::string_view::npos ? q : q.substr(c + 1);
}

class Parser {
public:
    explicit Parser(std::string_view d) : d_(d) {}

    bool parse(XmlNode& root, std::string* err)
    {
        if (!skipMisc()) return fail(err, "prólogo no válido");
        if (!at('<')) return fail(err, "falta el elemento raíz");
        if (!element(root, 0)) return fail(err, error_.empty() ? "documento no válido" : error_);
        return true;
    }

private:
    bool fail(std::string* err, const std::string& msg)
    {
        if (err) *err = msg + " (posición " + std::to_string(p_) + ")";
        return false;
    }

    bool at(char c) const { return p_ < d_.size() && d_[p_] == c; }
    bool starts(std::string_view s) const { return d_.compare(p_, s.size(), s) == 0; }
    void skipWs()
    {
        while (p_ < d_.size() && (d_[p_] == ' ' || d_[p_] == '\t' || d_[p_] == '\r' || d_[p_] == '\n')) ++p_;
    }
    bool skipPast(std::string_view s)
    {
        const size_t e = d_.find(s, p_);
        if (e == std::string_view::npos) return false;
        p_ = e + s.size();
        return true;
    }

    /// Salta espacios, comentarios, instrucciones de proceso y DOCTYPE (sin subconjunto interno).
    bool skipMisc()
    {
        // Marca de orden de bytes UTF-8.
        if (starts("\xEF\xBB\xBF")) p_ += 3;
        for (;;) {
            skipWs();
            if (starts("<?")) {
                if (!skipPast("?>")) return false;
            } else if (starts("<!--")) {
                if (!skipPast("-->")) return false;
            } else if (starts("<!DOCTYPE")) {
                const size_t gt = d_.find('>', p_);
                const size_t br = d_.find('[', p_);
                if (gt == std::string_view::npos || (br != std::string_view::npos && br < gt)) return false;
                p_ = gt + 1;
            } else {
                return true;
            }
        }
    }

    static bool nameChar(char c)
    {
        return !(c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '/' || c == '>' || c == '=' || c == '<' ||
                 c == '"' || c == '\'');
    }

    std::string_view name()
    {
        const size_t b = p_;
        while (p_ < d_.size() && nameChar(d_[p_])) ++p_;
        return d_.substr(b, p_ - b);
    }

    static void decode(std::string_view s, std::string& out)
    {
        out.reserve(out.size() + s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] != '&') {
                out += s[i];
                continue;
            }
            const size_t semi = s.find(';', i);
            if (semi == std::string_view::npos || semi - i > 12) {
                out += '&';
                continue;
            }
            const std::string_view ent = s.substr(i + 1, semi - i - 1);
            if (ent == "lt") out += '<';
            else if (ent == "gt") out += '>';
            else if (ent == "amp") out += '&';
            else if (ent == "quot") out += '"';
            else if (ent == "apos") out += '\'';
            else if (!ent.empty() && ent[0] == '#') {
                uint32_t cp = 0;
                bool ok = ent.size() > 1;
                if (ok && (ent[1] == 'x' || ent[1] == 'X')) {
                    ok = ent.size() > 2;
                    for (size_t k = 2; k < ent.size() && ok; ++k) {
                        const char c = ent[k];
                        cp <<= 4;
                        if (c >= '0' && c <= '9') cp |= static_cast<uint32_t>(c - '0');
                        else if (c >= 'a' && c <= 'f') cp |= static_cast<uint32_t>(c - 'a' + 10);
                        else if (c >= 'A' && c <= 'F') cp |= static_cast<uint32_t>(c - 'A' + 10);
                        else ok = false;
                    }
                } else {
                    for (size_t k = 1; k < ent.size() && ok; ++k) {
                        if (ent[k] < '0' || ent[k] > '9') ok = false;
                        else cp = cp * 10 + static_cast<uint32_t>(ent[k] - '0');
                    }
                }
                if (!ok || cp > 0x10FFFF) {
                    out.append(s.substr(i, semi - i + 1));
                } else {
                    util::appendUtf8(out, cp);
                }
            } else {
                out.append(s.substr(i, semi - i + 1)); // entidad desconocida: se deja tal cual
            }
            i = semi;
        }
    }

    bool element(XmlNode& node, int depth)
    {
        if (depth > 64) {
            error_ = "anidamiento excesivo";
            return false;
        }
        ++p_; // '<'
        const std::string_view qn = name();
        if (qn.empty()) return false;
        node.qname = std::string(qn);
        node.name = std::string(localName(qn));

        // Atributos
        for (;;) {
            skipWs();
            if (starts("/>")) {
                p_ += 2;
                return true;
            }
            if (at('>')) {
                ++p_;
                break;
            }
            const std::string_view an = name();
            if (an.empty()) return false;
            skipWs();
            if (!at('=')) return false;
            ++p_;
            skipWs();
            if (!at('"') && !at('\'')) return false;
            const char q = d_[p_++];
            const size_t e = d_.find(q, p_);
            if (e == std::string_view::npos) return false;
            std::string val;
            decode(d_.substr(p_, e - p_), val);
            node.attributes.emplace_back(std::string(an), std::move(val));
            p_ = e + 1;
        }

        // Contenido
        for (;;) {
            if (p_ >= d_.size()) return false;
            if (starts("</")) {
                p_ += 2;
                const std::string_view en = name();
                skipWs();
                if (!at('>') || en != qn) {
                    error_ = "etiqueta de cierre no coincide: " + std::string(qn);
                    return false;
                }
                ++p_;
                return true;
            }
            if (starts("<!--")) {
                if (!skipPast("-->")) return false;
                continue;
            }
            if (starts("<![CDATA[")) {
                p_ += 9;
                const size_t e = d_.find("]]>", p_);
                if (e == std::string_view::npos) return false;
                node.text.append(d_.substr(p_, e - p_));
                p_ = e + 3;
                continue;
            }
            if (starts("<?")) {
                if (!skipPast("?>")) return false;
                continue;
            }
            if (at('<')) {
                node.children.emplace_back();
                if (!element(node.children.back(), depth + 1)) return false;
                continue;
            }
            const size_t e = d_.find('<', p_);
            if (e == std::string_view::npos) return false;
            decode(d_.substr(p_, e - p_), node.text);
            p_ = e;
        }
    }

    std::string_view d_;
    size_t p_ = 0;
    std::string error_;
};

} // namespace

const XmlNode* XmlNode::child(std::string_view ln) const
{
    for (const auto& c : children)
        if (c.name == ln) return &c;
    return nullptr;
}

const XmlNode* XmlNode::firstChild() const { return children.empty() ? nullptr : &children.front(); }

std::string XmlNode::childText(std::string_view ln) const
{
    const XmlNode* c = child(ln);
    return c ? std::string(util::trim(c->text)) : std::string();
}

const std::string* XmlNode::attribute(std::string_view ln) const
{
    for (const auto& a : attributes)
        if (localName(a.first) == ln) return &a.second;
    return nullptr;
}

const XmlNode* XmlNode::find(std::string_view ln) const
{
    if (name == ln) return this;
    for (const auto& c : children)
        if (const XmlNode* r = c.find(ln)) return r;
    return nullptr;
}

bool parseXml(std::string_view doc, XmlNode& root, std::string* error)
{
    root = XmlNode();
    Parser p(doc);
    return p.parse(root, error);
}

} // namespace vtv
