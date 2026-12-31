#ifdef _WIN32
#include <windows.h> // without NOMINMAX on purpose: its min/max macros must not break pcre2.hpp
#endif
#include <pcre2.hpp>

int main()
{
    const auto re = pcre2::Regex::compile("(?<word>\\w+)!");
    if (!re)
        return 1;
    const auto m = re->match("hello world!");
    return m && *m && (**m)["word"] == "world" ? 0 : 1;
}
