// SPDX-License-Identifier: Apache-2.0
// A small JSON writer for the runner's report: objects and arrays nested by begin and end calls, strings escaped (and
// any bytes that aren't UTF-8 replaced, so the report always parses), numbers that aren't finite written as null. The
// outer levels go one member a line; deeper ones stay on one line, so a sample or a capture reads as a single row.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace lampwork {
namespace runner {

class Json {
public:
    // Containers opened deeper than this are written on one line.
    explicit Json(int open_levels = 2) : open_levels_(open_levels) {}

    void begin_object(const char *key = nullptr);
    void end_object();
    void begin_array(const char *key = nullptr);
    void end_array();

    // A value: in an array, the next element; in an object, after key().
    void key(const char *k);
    void null();
    void boolean(bool v);
    void integer(int64_t v);
    void number(double v, int digits = 7);  // (not finite: null)
    void string(const char *s, size_t len);
    void string(const std::string &s)
    {
        string(s.data(), s.size());
    }
    void string(const char *s);  // (nullptr: null)

    // key(k), then the value.
    void field(const char *k, bool v)
    {
        key(k), boolean(v);
    }
    void field(const char *k, int v)
    {
        key(k), integer(v);
    }
    void field(const char *k, int64_t v)
    {
        key(k), integer(v);
    }
    void field(const char *k, uint32_t v)
    {
        key(k), integer(int64_t(v));
    }
    void field(const char *k, uint64_t v)
    {
        key(k), integer(int64_t(v));
    }
    void field(const char *k, float v)
    {
        key(k), number(double(v));
    }
    void field(const char *k, double v)
    {
        key(k), number(v, 10);
    }
    void field(const char *k, const char *v)
    {
        key(k), string(v);
    }
    void field(const char *k, const std::string &v)
    {
        key(k), string(v);
    }

    const std::string &text() const
    {
        return out_;
    }

private:
    void element();  // before a value or a key: the comma and the line break it needs
    void write_string(const char *s, size_t len);  // (quoted and escaped)
    void open(char c, const char *key);
    void close(char c);
    std::string out_;
    std::vector<bool> first_;  // per open container: nothing written in it yet
    bool after_key_ = false;
    int open_levels_;
};

}  // namespace runner
}  // namespace lampwork
