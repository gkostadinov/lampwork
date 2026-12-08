// SPDX-License-Identifier: Apache-2.0
// The report's JSON writer (json.h).
#include "json.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

namespace lampwork {
namespace runner {

namespace {

// The length of the UTF-8 sequence starting at s (at most n bytes there), or 0 when it isn't one: overlong forms,
// surrogates and code points past U+10FFFF are refused, as a strict JSON reader would.
size_t utf8_length(const unsigned char *s, size_t n)
{
    const unsigned c = s[0];
    size_t len;
    unsigned cp;
    if (c < 0x80) {
        return 1;
    } else if ((c & 0xE0) == 0xC0) {
        len = 2, cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        len = 3, cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        len = 4, cp = c & 0x07;
    } else {
        return 0;
    }
    if (len > n) {
        return 0;
    }
    for (size_t i = 1; i < len; ++i) {
        if ((s[i] & 0xC0) != 0x80) {
            return 0;
        }
        cp = cp << 6 | (s[i] & 0x3F);
    }
    static const unsigned least[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < least[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return 0;
    }
    return len;
}

}  // namespace

void Json::element()
{
    if (after_key_) {
        after_key_ = false;
        return;
    }
    if (first_.empty()) {
        return;
    }
    if (!first_.back()) {
        out_ += ',';
    }
    first_.back() = false;
    const int depth = int(first_.size());
    if (depth <= open_levels_) {
        out_ += '\n';
        out_.append(size_t(depth) * 2, ' ');
    } else if (out_.back() == ',') {
        out_ += ' ';
    }
}

void Json::open(char c, const char *k)
{
    if (k) {
        key(k);
    }
    element();
    out_ += c;
    first_.push_back(true);
}

void Json::close(char c)
{
    const bool empty = first_.back();
    first_.pop_back();
    const int depth = int(first_.size());
    if (!empty && depth + 1 <= open_levels_) {
        out_ += '\n';
        out_.append(size_t(depth) * 2, ' ');
    }
    out_ += c;
    if (first_.empty()) {
        out_ += '\n';
    }
}

void Json::begin_object(const char *k)
{
    open('{', k);
}

void Json::end_object()
{
    close('}');
}

void Json::begin_array(const char *k)
{
    open('[', k);
}

void Json::end_array()
{
    close(']');
}

void Json::key(const char *k)
{
    element();
    write_string(k, strlen(k));
    out_ += ": ";
    after_key_ = true;
}

void Json::null()
{
    element();
    out_ += "null";
}

void Json::boolean(bool v)
{
    element();
    out_ += v ? "true" : "false";
}

void Json::integer(int64_t v)
{
    element();
    char b[32];
    snprintf(b, sizeof b, "%lld", static_cast<long long>(v));
    out_ += b;
}

void Json::number(double v, int digits)
{
    if (!isfinite(v)) {
        null();
        return;
    }
    element();
    char b[40];
    snprintf(b, sizeof b, "%.*g", digits, v);
    out_ += b;
}

void Json::string(const char *s)
{
    if (!s) {
        null();
        return;
    }
    string(s, strlen(s));
}

void Json::string(const char *s, size_t len)
{
    element();
    write_string(s, len);
}

void Json::write_string(const char *s, size_t len)
{
    out_ += '"';
    const unsigned char *p = reinterpret_cast<const unsigned char *>(s);
    for (size_t i = 0; i < len;) {
        const unsigned c = p[i];
        if (c == '"' || c == '\\') {
            out_ += '\\', out_ += char(c), ++i;
        } else if (c == '\n') {
            out_ += "\\n", ++i;
        } else if (c == '\t') {
            out_ += "\\t", ++i;
        } else if (c < 0x20 || c == 0x7F) {
            char b[8];
            snprintf(b, sizeof b, "\\u%04x", c);
            out_ += b, ++i;
        } else {
            const size_t n = utf8_length(p + i, len - i);
            if (n == 0) {
                out_ += "\\ufffd", ++i;  // (not UTF-8: the replacement character)
            } else {
                out_.append(s + i, n), i += n;
            }
        }
    }
    out_ += '"';
}

}  // namespace runner
}  // namespace lampwork
