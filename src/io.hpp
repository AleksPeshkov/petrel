#ifndef IO_HPP
#define IO_HPP

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <string_view>
#include "common.hpp"

namespace io {
    using std::ostream;
    using std::istream;
    using std::cerr;

    using char_type = ostream::char_type;
    using czstring = const char_type*;

    constexpr std::string_view Whitespace = " \t\r\n\f\v";

    constexpr std::string_view ltrim(std::string_view view) {
        const auto first = view.find_first_not_of(Whitespace);
        return first == std::string_view::npos ? std::string_view{} : view.substr(first);
    }

    constexpr std::string_view rtrim(std::string_view view) {
        return view.substr(0, view.find_last_not_of(Whitespace) + 1);
    }

// defined in Uci.cpp

    COLD istream& fail(istream&);
    COLD istream& fail_char(istream&);
    COLD istream& fail_pos(istream&, std::streampos);
    COLD istream& fail_rewind(istream&);
    bool consume(istream&, czstring);
    ostream& app_version(ostream&);
    COLD void error(std::string_view, std::string_view = {});

    class spanbuf : public std::streambuf {
    public:
        spanbuf() = default;
        explicit spanbuf(std::string_view sv) { span(sv); }

        void span(std::string_view sv) {
            auto* p = const_cast<char_type*>(sv.data());
            setg(p, p, p + sv.size());
        }

        std::string_view span() const { return {eback(), static_cast<std::size_t>(egptr() - eback())}; }
        std::string_view remaining() const { return {gptr(), static_cast<std::size_t>(egptr() - gptr())}; }

    protected:
        std::streamsize showmanyc() override {
            return egptr() - gptr();
        }

        std::streamsize xsgetn(char_type* s, std::streamsize count) override {
            const auto n = std::min(count, egptr() - gptr());
            if (n > 0) {
                std::memcpy(s, gptr(), static_cast<std::size_t>(n) * sizeof(char_type));
                setg(eback(), gptr() + n, egptr());
            }
            return n;
        }

        int_type pbackfail(int_type c = traits_type::eof()) override {
            if (gptr() <= eback()) { return traits_type::eof(); }
            if (!traits_type::eq_int_type(c, traits_type::eof()) &&
                !traits_type::eq(traits_type::to_char_type(c), gptr()[-1])) {
                return traits_type::eof();
            }
            gbump(-1);
            return traits_type::to_int_type(*gptr());
        }

        pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which = std::ios_base::in) override {
            if (!(which & std::ios_base::in)) { return pos_type(off_type(-1)); }

            const auto size = egptr() - eback();
            off_type new_off = -1;
            if      (dir == std::ios_base::beg) { new_off = off; }
            else if (dir == std::ios_base::cur) { new_off = (gptr() - eback()) + off; }
            else if (dir == std::ios_base::end) { new_off = size + off; }

            if (new_off < 0 || new_off > size) { return pos_type(off_type(-1)); }
            setg(eback(), eback() + new_off, egptr());
            return pos_type(new_off);
        }

        pos_type seekpos(pos_type pos, std::ios_base::openmode which = std::ios_base::in) override {
            return seekoff(off_type(pos), std::ios_base::beg, which);
        }
    };

    class ispanstream : private spanbuf, public std::istream {
    public:
        ispanstream() : std::istream(this) {}
        explicit ispanstream(std::string_view sv) : spanbuf(sv), std::istream(this) {}
        void span(std::string_view sv) { spanbuf::span(sv); clear(); }

        using spanbuf::span;
        using spanbuf::remaining;

        std::string_view unparsed() const { return ltrim(remaining()); }
        bool hasUnparsed() const { return !unparsed().empty(); }
    };

}

using io::ostream;
using io::istream;

#endif
