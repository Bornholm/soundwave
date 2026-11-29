#include "core/json.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

namespace core {

namespace {

const Json kNull;
const std::string kEmpty;

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

} // namespace

struct JsonParser {
    const char* p;
    const char* end;
    int depth = 0;
    bool ok = true;

    void space() {
        while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
    }
    bool literal(const char* word) {
        const char* q = p;
        for (; *word; word++, q++)
            if (q >= end || *q != *word) return false;
        p = q;
        return true;
    }
    uint32_t hex4() {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            if (p >= end) {
                ok = false;
                return 0;
            }
            const char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<uint32_t>(c - 'A' + 10);
            else ok = false;
        }
        return v;
    }
    std::string string() {
        std::string out;
        p++; // guillemet ouvrant
        while (p < end && *p != '"') {
            if (*p != '\\') {
                out += *p++;
                continue;
            }
            if (++p >= end) break;
            const char c = *p++;
            switch (c) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t cp = hex4();
                if (cp >= 0xD800 && cp < 0xDC00 && p + 1 < end && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    const uint32_t low = hex4();
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                appendUtf8(out, cp);
                break;
            }
            default: ok = false;
            }
        }
        if (p >= end) ok = false;
        else p++; // guillemet fermant
        return out;
    }
    Json value() {
        Json v;
        space();
        if (p >= end || ++depth > 64) {
            ok = false;
            return v;
        }
        if (*p == '{') {
            v.type_ = Json::Type::Object;
            p++;
            space();
            if (p < end && *p == '}') p++;
            else
                while (ok) {
                    space();
                    if (p >= end || *p != '"') {
                        ok = false;
                        break;
                    }
                    std::string key = string();
                    space();
                    if (p >= end || *p++ != ':') {
                        ok = false;
                        break;
                    }
                    v.object_[key] = value();
                    space();
                    if (p < end && *p == ',') {
                        p++;
                        continue;
                    }
                    if (p < end && *p == '}') {
                        p++;
                        break;
                    }
                    ok = false;
                }
        } else if (*p == '[') {
            v.type_ = Json::Type::Array;
            p++;
            space();
            if (p < end && *p == ']') p++;
            else
                while (ok) {
                    v.array_.push_back(value());
                    space();
                    if (p < end && *p == ',') {
                        p++;
                        continue;
                    }
                    if (p < end && *p == ']') {
                        p++;
                        break;
                    }
                    ok = false;
                }
        } else if (*p == '"') {
            v.type_ = Json::Type::String;
            v.string_ = string();
        } else if (literal("true")) {
            v.type_ = Json::Type::Bool;
            v.bool_ = true;
        } else if (literal("false")) {
            v.type_ = Json::Type::Bool;
        } else if (literal("null")) {
        } else {
            char* stop = nullptr;
            const std::string number(p, static_cast<size_t>(std::min<ptrdiff_t>(end - p, 64)));
            v.number_ = std::strtod(number.c_str(), &stop);
            if (stop == number.c_str()) ok = false;
            else {
                v.type_ = Json::Type::Number;
                p += stop - number.c_str();
            }
        }
        depth--;
        return v;
    }
};

Json Json::parse(const std::string& text, bool* ok) {
    JsonParser parser{text.data(), text.data() + text.size()};
    Json v = parser.value();
    parser.space();
    const bool good = parser.ok && parser.p == parser.end;
    if (ok) *ok = good;
    return good ? v : Json();
}

const Json& Json::operator[](const char* key) const {
    if (type_ != Type::Object) return kNull;
    const auto it = object_.find(key);
    return it == object_.end() ? kNull : it->second;
}

const Json& Json::operator[](size_t index) const {
    return type_ == Type::Array && index < array_.size() ? array_[index] : kNull;
}

size_t Json::size() const {
    return type_ == Type::Array ? array_.size() : type_ == Type::Object ? object_.size() : 0;
}

bool Json::has(const char* key) const { return type_ == Type::Object && object_.count(key) > 0; }

const std::string& Json::asString() const { return type_ == Type::String ? string_ : kEmpty; }

std::string Json::quote(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

} // namespace core
