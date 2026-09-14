#ifndef IO_HPP
#define IO_HPP

#include <cctype>
#include <iostream>
#include <string_view>
#include <type_traits>
#include "common.hpp"

namespace io {
    using std::ostream;
    using std::istream;
    using std::cerr;

    using char_type = ostream::char_type;
    using czstring = const char_type*;

// defined in Uci.cpp
    bool consume(istream&, czstring);
    ostream& app_version(ostream&);
    COLD void error(std::string_view, std::string_view = {});
}

using io::ostream;
using io::istream;

#endif
