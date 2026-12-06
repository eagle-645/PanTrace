// 极简 JSON 解析器（不引第三方，避免用户装 nlohmann）
// 只支持标准 JSON 子集：object / array / string / number / true / false / null
// 不抛异常，解析失败返回 Null
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pt {

class Json {
public:
    enum class T { Null, Bool, Num, Str, Arr, Obj };

    Json() : t_(T::Null), b_(false), n_(0) {}

    T type() const { return t_; }
    bool isNull() const { return t_ == T::Null; }
    bool isObj() const { return t_ == T::Obj; }
    bool isArr() const { return t_ == T::Arr; }

    bool        asBool(bool def = false) const { return t_ == T::Bool ? b_ : def; }
    double      asNum(double def = 0) const { return t_ == T::Num ? n_ : def; }
    int64_t     asInt(int64_t def = 0) const { return t_ == T::Num ? (int64_t)n_ : def; }
    float       asFloat(float def = 0) const { return t_ == T::Num ? (float)n_ : def; }
    const std::string& asStr() const { return str_; }
    std::string asStr(const char* def) const { return t_ == T::Str ? str_ : std::string(def); }

    size_t size() const { return t_ == T::Arr ? arr_.size() : (t_ == T::Obj ? obj_.size() : 0); }

    /// 对象字段遍历（导入配置时需要按 key 遍历，operator[] 只能按名取）
    const std::vector<std::pair<std::string, Json>>& entries() const {
        static const std::vector<std::pair<std::string, Json>> kEmpty;
        return t_ == T::Obj ? obj_ : kEmpty;
    }

    const Json& at(size_t i) const {
        static Json nul;
        return (t_ == T::Arr && i < arr_.size()) ? arr_[i] : nul;
    }

    // 对象取字段（不存在返回 Null 单例）
    const Json& operator[](const char* key) const {
        static Json nul;
        if (t_ != T::Obj) return nul;
        for (auto& kv : obj_)
            if (kv.first == key) return kv.second;
        return nul;
    }
    const Json& operator[](const std::string& key) const { return (*this)[key.c_str()]; }

    // ── 解析
    static Json parse(const std::string& s) {
        Parser p{s, 0};
        Json j = p.value();
        return j;
    }

private:
    T t_;
    bool b_;
    double n_;
    std::string str_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;

    struct Parser {
        const std::string& s;
        size_t i;

        void skip() {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
        }
        bool eat(char c) {
            skip();
            if (i < s.size() && s[i] == c) { i++; return true; }
            return false;
        }
        bool lit(const char* w) {
            skip();
            size_t n = 0;
            while (w[n]) n++;
            if (s.compare(i, n, w) == 0) { i += n; return true; }
            return false;
        }

        Json value() {
            skip();
            if (i >= s.size()) return Json();
            char c = s[i];
            if (c == '{') return object();
            if (c == '[') return array();
            if (c == '"') { Json j; j.t_ = T::Str; j.str_ = string(); return j; }
            if (lit("true")) { Json j; j.t_ = T::Bool; j.b_ = true; return j; }
            if (lit("false")) { Json j; j.t_ = T::Bool; j.b_ = false; return j; }
            if (lit("null")) return Json();
            return number();
        }

        Json object() {
            Json j; j.t_ = T::Obj;
            eat('{');
            skip();
            if (eat('}')) return j;
            while (i < s.size()) {
                skip();
                if (i >= s.size() || s[i] != '"') break;
                std::string k = string();
                if (!eat(':')) break;
                Json v = value();
                j.obj_.emplace_back(std::move(k), std::move(v));
                skip();
                if (eat(',')) continue;
                eat('}');
                break;
            }
            return j;
        }

        Json array() {
            Json j; j.t_ = T::Arr;
            eat('[');
            skip();
            if (eat(']')) return j;
            while (i < s.size()) {
                j.arr_.push_back(value());
                skip();
                if (eat(',')) continue;
                eat(']');
                break;
            }
            return j;
        }

        Json number() {
            Json j; j.t_ = T::Num;
            size_t st = i;
            if (i < s.size() && (s[i] == '-' || s[i] == '+')) i++;
            while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' ||
                                    s[i] == 'E' || s[i] == '-' || s[i] == '+'))
                i++;
            j.n_ = std::strtod(s.substr(st, i - st).c_str(), nullptr);
            return j;
        }

        // 解析带引号的字符串，输出 UTF-8
        std::string string() {
            std::string out;
            if (i >= s.size() || s[i] != '"') return out;
            i++;
            while (i < s.size()) {
                char c = s[i++];
                if (c == '"') break;
                if (c != '\\') { out.push_back(c); continue; }
                if (i >= s.size()) break;
                char e = s[i++];
                switch (e) {
                    case 'n': out.push_back('\n'); break;
                    case 't': out.push_back('\t'); break;
                    case 'r': out.push_back('\r'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'u': {
                        unsigned cp = 0;
                        for (int k = 0; k < 4 && i < s.size(); k++) {
                            char h = s[i++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                        }
                        // 代理对
                        if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= s.size() && s[i] == '\\' &&
                            s[i + 1] == 'u') {
                            i += 2;
                            unsigned lo = 0;
                            for (int k = 0; k < 4 && i < s.size(); k++) {
                                char h = s[i++];
                                lo <<= 4;
                                if (h >= '0' && h <= '9') lo |= (h - '0');
                                else if (h >= 'a' && h <= 'f') lo |= (h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') lo |= (h - 'A' + 10);
                            }
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: out.push_back(e); break;
                }
            }
            return out;
        }

        static void appendUtf8(std::string& o, unsigned cp) {
            if (cp < 0x80) {
                o.push_back((char)cp);
            } else if (cp < 0x800) {
                o.push_back((char)(0xC0 | (cp >> 6)));
                o.push_back((char)(0x80 | (cp & 0x3F)));
            } else if (cp < 0x10000) {
                o.push_back((char)(0xE0 | (cp >> 12)));
                o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                o.push_back((char)(0x80 | (cp & 0x3F)));
            } else {
                o.push_back((char)(0xF0 | (cp >> 18)));
                o.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                o.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                o.push_back((char)(0x80 | (cp & 0x3F)));
            }
        }
    };
};

// ── UTF-8 工具

// 返回下一个码点长度（1-4）
inline size_t utf8Len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

inline std::u16string utf8To16(const std::string& s) {
    std::u16string out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = 0;
        size_t n = utf8Len(c);
        if (n == 1) cp = c;
        else if (n == 2) cp = ((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
        else if (n == 3)
            cp = ((c & 0x0F) << 12) | (((unsigned char)s[i + 1] & 0x3F) << 6) |
                 ((unsigned char)s[i + 2] & 0x3F);
        else
            cp = ((c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3F) << 12) |
                 (((unsigned char)s[i + 2] & 0x3F) << 6) | ((unsigned char)s[i + 3] & 0x3F);
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back((char16_t)(0xD800 + (cp >> 10)));
            out.push_back((char16_t)(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back((char16_t)cp);
        }
        i += n;
    }
    return out;
}

inline std::wstring utf8ToW(const std::string& s) {
    auto u = utf8To16(s);
    return std::wstring(u.begin(), u.end());
}

/// UTF-16 → UTF-8。拖放 / 文件对话框拿到的都是宽字符，进数据层前要转。
inline std::string wToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int need = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(),
                                         nullptr, 0, nullptr, nullptr);
    if (need <= 0) return std::string();
    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], need, nullptr, nullptr);
    return out;
}

} // namespace pt
