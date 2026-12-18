#ifndef COMMON_HPP
#define COMMON_HPP

#include <string_view>

#define COLD __attribute__((cold))

#ifdef assert
#undef assert
#endif

#ifndef NDEBUG

// custom assert() with logging, defined in main.cpp
COLD void assert_fail(std::string_view assertion, const char* file, unsigned int line, const char* function) __attribute__ ((__noreturn__));

#define assert(expr) \
    do { \
        if (!(expr)) { \
            assert_fail(#expr, __FILE__, __LINE__, __PRETTY_FUNCTION__); \
        } \
    } while (false)

#else

#define assert(expr) (static_cast<void>(0))

#endif // NDEBUG

#endif
