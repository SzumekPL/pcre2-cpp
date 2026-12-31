#undef NDEBUG // keep asserts in Release builds
#include <pcre2.hpp>

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>
#ifdef _MSC_VER
#include <crtdbg.h>
#include <cstdlib>
#endif

// The wrapper must behave exactly like the C API, above all on bad input. PCRE2 does not use errno, so its error
// number (and the offsets and bytes written) is all there is to compare: every error must carry the C number in
// pcre2::category(), with that number's message and, where C gives one, the offset.
// Deliberate differences (fixes):
//  1. \C is refused (PCRE2_NEVER_BACKSLASH_C): in UTF mode it can stop inside a character, and the next match would
//     start there. The C side of the comparison gets the same option; the fix itself is asserted separately.
//  2. When the JIT runs out of its fixed 32 KiB stack, C gives PCRE2_ERROR_JIT_STACKLIMIT. The wrapper runs the match
//     again in the interpreter, so the answer is the one C gives without JIT.
//  3. An offset past the end of the subject is refused before C, which first adds it to the pointer
//     (undefined behaviour). The error is the same: PCRE2_ERROR_BADOFFSET.
//  4. A moved-from Regex or Matches gives PCRE2_ERROR_NULL; C has no such object.
//  5. A group that does not exist and a group that is not set are both nullopt (C: NOSUBSTRING and UNSET).
//  6. UTF-8 in the subject is checked once, all of it. From an offset > 0 C checks only the part back by the longest
//     lookbehind, but nested lookbehinds and \X look further back. There the interpreter gives another answer than the
//     JIT, and on invalid bytes the JIT reads memory in front of the subject. So the C side of the comparison is C with
//     PCRE2_NO_UTF_CHECK after a check of the whole subject, as in pcre2_substitute.

using pcre2::Option;
using pcre2::Regex;
using pcre2::Substitute;

static_assert(std::is_nothrow_move_constructible_v<Regex> && !std::is_copy_constructible_v<Regex>);
static_assert(std::is_move_constructible_v<pcre2::Matches> && !std::is_copy_constructible_v<pcre2::Matches>);

// A temporary std::string as the subject does not compile; everything that outlives the call does.
template <class S, class = void>
struct CanMatch : std::false_type {};
template <class S>
struct CanMatch<S, std::void_t<decltype(std::declval<const Regex&>().match(std::declval<S>()))>> : std::true_type {};
template <class S, class = void>
struct CanIterate : std::false_type {};
template <class S>
struct CanIterate<S, std::void_t<decltype(std::declval<const Regex&>().matches(std::declval<S>()))>> : std::true_type {};
template <class S>
constexpr bool both = CanMatch<S>::value && CanIterate<S>::value;
template <class S>
constexpr bool neither = !CanMatch<S>::value && !CanIterate<S>::value;
static_assert(neither<std::string> && neither<const std::string>);
static_assert(both<std::string&> && both<const std::string&> && both<std::string_view> && both<const char*> && both<const char (&)[4]>);

namespace {

template <class Enum, class C>
constexpr bool same(Enum ours, C raw) { return static_cast<std::int64_t>(ours) == raw; }

int compared = 0, errors = 0;

// The wrapper's error is exactly the C error number, in the pcre2 category, with its message and offset.
bool is(const pcre2::Error& e, int raw, std::size_t offset = PCRE2_UNSET)
{
    PCRE2_UCHAR8 buf[256];
    assert(pcre2_get_error_message_8(raw, buf, sizeof buf) > 0);
    std::string text = reinterpret_cast<const char*>(buf);
    if (offset != PCRE2_UNSET)
        text = "at offset " + std::to_string(offset) + ": " + text;
    return e.code == std::error_code(raw, pcre2::category()) && e.message == text;
}

PCRE2_SPTR8 ptr(std::string_view s) { return reinterpret_cast<PCRE2_SPTR8>(s.data()); }

// --- The C API -------------------------------------------------------------------------------------------------------

struct Raw {
    pcre2_code_8* code = nullptr;
    pcre2_match_context_8* context = nullptr;
    int error = 0;
    std::size_t offset = 0;
    bool utf = false; // by option or by (*UTF)

    Raw(std::string_view pattern, std::uint32_t options, pcre2::Limits limits = {})
    {
        if (!(options & PCRE2_LITERAL))
            options |= PCRE2_NEVER_BACKSLASH_C;
        code = pcre2_compile_8(ptr(pattern), pattern.size(), options, &error, &offset, nullptr);
        if (!code)
            return;
        std::uint32_t all = 0;
        pcre2_pattern_info_8(code, PCRE2_INFO_ALLOPTIONS, &all);
        utf = (all & PCRE2_UTF) != 0;
        pcre2_jit_compile_8(code, PCRE2_JIT_COMPLETE);
        context = pcre2_match_context_create_8(nullptr);
        pcre2_set_match_limit_8(context, limits.match.value_or(10000000));
        pcre2_set_depth_limit_8(context, limits.depth.value_or(10000000));
        pcre2_set_heap_limit_8(context, limits.heapKib.value_or(20000000));
    }
    Raw(const Raw&) = delete;
    Raw& operator=(const Raw&) = delete;
    ~Raw()
    {
        pcre2_code_free_8(code);
        pcre2_match_context_free_8(context);
    }

    // What C answers: the match with JIT and, if that has too little stack, without.
    int match(std::string_view s, std::size_t start, std::uint32_t options, pcre2_match_data_8* data) const
    {
        const int rc = pcre2_match_8(code, ptr(s), s.size(), start, options, data, context);
        return rc != PCRE2_ERROR_JIT_STACKLIMIT ? rc
                                                : pcre2_match_8(code, ptr(s), s.size(), start, options | PCRE2_NO_JIT, data, context);
    }
};

struct Data {
    pcre2_match_data_8* p;
    explicit Data(const Raw& raw) : p(pcre2_match_data_create_from_pattern_8(raw.code, nullptr)) {}
    Data(const Data&) = delete;
    Data& operator=(const Data&) = delete;
    ~Data() { pcre2_match_data_free_8(p); }
};

// --- Comparisons ----------------------------------------------------------------------------------------------------

// Every group of a match, by number and by name, against C's own substring functions.
void sameGroups(const pcre2::Match& m, std::string_view subject, pcre2_match_data_8* data)
{
    const std::size_t* ovector = pcre2_get_ovector_pointer_8(data);
    assert(m.size() == pcre2_get_ovector_count_8(data));
    for (std::uint32_t n = 0; n < m.size() + 2; ++n) {
        std::size_t length = 0;
        const int rc = pcre2_substring_length_bynumber_8(data, n, &length);
        assert(rc == 0 || rc == PCRE2_ERROR_UNSET || (n >= m.size() && rc == PCRE2_ERROR_NOSUBSTRING));
        assert(m[n].has_value() == (rc == 0));
        if (m[n]) // a view into the subject itself, at the place C says
            assert(m[n]->data() == subject.data() + ovector[2 * n] && m[n]->size() == length);
    }
    for (const char* name : {"n", "year", "nn", "", "none"}) {
        PCRE2_UCHAR8* text = nullptr;
        std::size_t length = 0;
        const int rc = pcre2_substring_get_byname_8(data, reinterpret_cast<PCRE2_SPTR8>(name), &text, &length);
        assert(m[name].has_value() == (rc == 0));
        if (rc == 0)
            assert(*m[name] == std::string_view(reinterpret_cast<const char*>(text), length));
        pcre2_substring_free_8(text);
    }
}

// The first match from `start`, and for invalid UTF-8 where it is.
int firstMatch(const Raw& raw, std::string_view subject, std::size_t start, pcre2_match_data_8* data, std::size_t& where)
{
    if (start > subject.size() + 1) // fix 3: do not let C add a wild offset to the pointer
        return PCRE2_ERROR_BADOFFSET;
    std::uint32_t options = 0;
    if (raw.utf && start > 0 && start <= subject.size()) { // fix 6
        if (raw.match(subject, start, PCRE2_NO_JIT, data) == PCRE2_ERROR_BADUTFOFFSET)
            return PCRE2_ERROR_BADUTFOFFSET;
        static const Raw empty("", PCRE2_UTF); // from offset 0 it checks everything, then matches at once
        const Data whole(empty);
        const int rc = empty.match(subject, 0, 0, whole.p);
        if (rc < 0) {
            where = pcre2_get_startchar_8(whole.p);
            return rc;
        }
        options = PCRE2_NO_UTF_CHECK;
    }
    const int rc = raw.match(subject, start, options, data);
    if (rc <= PCRE2_ERROR_UTF8_ERR1 && rc >= PCRE2_ERROR_UTF8_ERR21)
        where = pcre2_get_startchar_8(data);
    return rc;
}

// match() and the whole matches() sequence against the loop of pcre2demo.c.
void sameMatches(const Regex& re, const Raw& raw, std::string_view subject, std::size_t start)
{
    ++compared;
    Data data(raw);
    std::uint32_t options = 0;
    std::size_t where = PCRE2_UNSET;
    pcre2::Matches all = re.matches(subject, start);
    for (bool first = true;; first = false) {
        const int rc = first ? firstMatch(raw, subject, start, data.p, where) : raw.match(subject, start, options | PCRE2_NO_UTF_CHECK, data.p);
        const auto check = [&](const pcre2::Result<std::optional<pcre2::Match>>& ours) {
            if (rc >= 0) {
                assert(ours && *ours);
                sameGroups(**ours, subject, data.p);
            } else if (rc == PCRE2_ERROR_NOMATCH) {
                assert(ours && !*ours);
            } else {
                assert(!ours);
                assert(is(ours.error(), rc, where));
                assert((ours.error().code == std::errc::illegal_byte_sequence) == (where != PCRE2_UNSET));
            }
        };
        if (first)
            check(re.match(subject, start));
        check(all.next());
        if (rc < 0) {
            check(all.next()); // the end stays the end, and an error stays an error, never "no match"
            errors += rc != PCRE2_ERROR_NOMATCH;
            return;
        }
        if (!pcre2_next_match_8(data.p, &start, &options)) {
            const auto end = all.next();
            assert(end && !*end);
            return;
        }
    }
}

// replace() against pcre2_substitute into a buffer that is big enough at once.
void sameReplace(const Regex& re, const Raw& raw, std::string_view subject, std::string_view with, std::uint32_t options)
{
    ++compared;
    static std::vector<PCRE2_UCHAR8> buf(1 << 20);
    std::size_t n = 0;
    const auto run = [&](std::uint32_t o) {
        n = buf.size();
        return pcre2_substitute_8(raw.code, ptr(subject), subject.size(), 0, o, nullptr, raw.context, ptr(with), with.size(), buf.data(), &n);
    };
    int rc = run(options);
    if (rc == PCRE2_ERROR_JIT_STACKLIMIT)
        rc = run(options | PCRE2_NO_JIT);
    const auto ours = re.replace(subject, with, static_cast<Substitute>(options));
    if (rc < 0) {
        ++errors;
        assert(!ours && is(ours.error(), rc, n));
    } else {
        assert(ours && *ours == std::string_view(reinterpret_cast<const char*>(buf.data()), n));
    }
}

// Subjects are kept in vectors of their exact size: reading past the end is a heap overflow ASan can see.
std::vector<char> exact(std::string_view s) { return {s.begin(), s.end()}; }
std::string_view view(const std::vector<char>& v) { return {v.data(), v.size()}; }

using namespace std::string_view_literals;

// Good and bad patterns, each compiled with every set of options below.
constexpr std::string_view kPatterns[] = {
    // valid
    ""sv, "a"sv, "abc"sv, "a|b|"sv, "x*"sv, "(a)|(b)"sv, "(a)(b)?(c)?"sv, "\\b"sv, "^"sv, "$"sv, "(?=a)"sv, "(?<=a)b"sv, "(?<!\xC4\x85)b"sv,
    "a\\Kb"sv, "\\K"sv, "a*\\K"sv, "(?<year>\\d{4})-(?<n>\\d\\d)"sv, "(?J)(?:(?<n>a)|(?<n>b)|(?<nn>.))"sv, "(?|(?<n>a)|(?<n>b))"sv, "."sv,
    "\\R"sv, "\\X"sv, "\\w+"sv, "[^a]"sv, "\xC4\x85"sv, "\xC4\x85*"sv, "[\xC4\x85-\xC4\x99]"sv, "\0"sv, "a\0b"sv, "(*UTF)."sv, "(*UTF)\\b"sv,
    "(*CRLF)^"sv, "(*ANYCRLF)$"sv, "(*NO_JIT)(a+)+$"sv, "(*LIMIT_MATCH=0)a"sv, "(*LIMIT_MATCH=1)a+b"sv, "(*NO_JIT)(*LIMIT_DEPTH=1)(a|b)+c"sv,
    "(*NO_JIT)(*LIMIT_HEAP=0)a"sv, "(?C1)a"sv, "(a(?1)?b)"sv, "(?1)(a)"sv, "a#b c"sv, "(*MARK:m)a"sv, "(*COMMIT)b"sv, "(?i)A"sv, "a{,3}"sv,
    "((?1))"sv, "b|(?<=\\bab)c"sv, "(*NO_JIT)b|(?<=\\bab)c"sv, "b|(?<=(?<=x)ab)c|"sv, "(*NO_JIT)b|(?<=(?<=x)ab)c|"sv,
    // invalid
    "("sv, ")"sv, "(?<n>a"sv, "["sv, "[b-a]"sv, "[[:foo:]]"sv, "*"sv, "a**"sv, "a{3,2}"sv, "a{70000}"sv, "\\"sv, "abc\\"sv, "\\1"sv, "\\g{-1}"sv,
    "(?<n>a)(?<n>b)"sv, "\\k<x>"sv, "(?<=a+)b"sv, "(?=a\\K)"sv, "\\C"sv, "a\\Cb"sv, "\\p{Foo}"sv, "(?z)"sv, "(*FOO)"sv, "(*UTF)\xFF"sv,
    "\xFF"sv, "\xC4"sv, "ab\xED\xA0\x80"sv, "\\x{110000}"sv, "(?1)"sv, "(?P<"sv, "(?<1>a)"sv, "\\N{U+41}"sv, "(*LIMIT_MATCH=x)a"sv,
};

constexpr std::uint32_t kOptions[] = {
    0, PCRE2_ANCHORED, PCRE2_CASELESS, PCRE2_DOLLAR_ENDONLY, PCRE2_DOTALL, PCRE2_ENDANCHORED, PCRE2_EXTENDED, PCRE2_LITERAL, PCRE2_MULTILINE,
    PCRE2_UCP, PCRE2_UTF, PCRE2_UTF | PCRE2_UCP | PCRE2_CASELESS, PCRE2_UTF | PCRE2_LITERAL, PCRE2_ANCHORED | PCRE2_ENDANCHORED,
    PCRE2_UTF | PCRE2_MULTILINE | PCRE2_DOTALL,
    // C refuses these
    PCRE2_LITERAL | PCRE2_EXTENDED, PCRE2_LITERAL | PCRE2_UCP, 0x10000000u, 0xFFFFFFFFu,
};

constexpr std::string_view kSubjects[] = {
    ""sv, "a"sv, "b"sv, "ab"sv, "aab\nabc\n"sv, "xAbCx abc"sv, "a\r\nb\r\n"sv, "\n"sv, "a#b c"sv, "2026-12 and 1999-01"sv, "\\C(*)["sv,
    "a\0b\0"sv, "aaaaaaab"sv, "xabc"sv, "ab\xC4\x85\xC4\x99" "b"sv, "\xC4\x85"sv, "e\xCC\x81z\xF0\x9F\x98\x80"sv,
    // invalid UTF-8
    "\xFF"sv, "\x80"sv, "abc\xFF"sv, "ab\xC4"sv, "a\xC4\x85\x85" "b"sv, "\xED\xA0\x80"sv, "\xF4\x90\x80\x80"sv, "\xC0\x80"sv, "\x80" "abc"sv, "b\xF0\x9F\x98"sv,
};

constexpr std::string_view kReplacements[] = {
    ""sv, "x"sv, "a longer replacement than any of the subjects"sv, "[$0]"sv, "$&$&$&$&$&$&$&$&"sv, "$1"sv, "${1}"sv, "$2$1"sv, "$n"sv, "${n}"sv,
    "$<n>"sv, "$$"sv, "\xC4\x85"sv, "\0"sv, "\\n"sv, "$`$'$_"sv, "${*MARK}"sv,
    // wrong, for some of the patterns or for all
    "$"sv, "ab$"sv, "${"sv, "${1"sv, "abc${n"sv, "$9"sv, "$99999999999"sv, "$none"sv, "$+"sv, "$ x"sv, "\xFF"sv, "$\xC4"sv, "${}"sv,
};

void wholeTable()
{
    const std::size_t kMax = std::numeric_limits<std::size_t>::max();
    for (const std::uint32_t options : kOptions)
        for (const std::string_view text : kPatterns) {
            const std::vector<char> pattern = exact(text);
            const Raw raw(view(pattern), options);
            const auto re = Regex::compile(view(pattern), static_cast<Option>(options));
            ++compared;
            if (!raw.code) {
                ++errors;
                assert(!re && is(re.error(), raw.error, raw.offset));
                continue;
            }
            assert(re);
            for (const std::string_view s : kSubjects) {
                const std::vector<char> subject = exact(s);
                for (const std::size_t start : {std::size_t{0}, std::size_t{1}, std::size_t{3}, s.size(), s.size() + 1, kMax})
                    sameMatches(*re, raw, view(subject), start);
                for (const std::string_view r : kReplacements) {
                    const std::vector<char> with = exact(r);
                    for (const std::uint32_t o : {0u, PCRE2_SUBSTITUTE_GLOBAL, PCRE2_SUBSTITUTE_GLOBAL | PCRE2_SUBSTITUTE_LITERAL,
                                                  PCRE2_SUBSTITUTE_GLOBAL | PCRE2_SUBSTITUTE_UNSET_EMPTY})
                        sameReplace(*re, raw, view(subject), view(with), o);
                }
            }
        }
    // Options C refuses in pcre2_substitute.
    const Raw raw("a", 0);
    for (const std::uint32_t o : {PCRE2_PARTIAL_SOFT, PCRE2_SUBSTITUTE_MATCHED, 0x80000u, PCRE2_DFA_RESTART})
        sameReplace(*Regex::compile("a"), raw, "a", "b", o);
}

// Hostile patterns and subjects: a limit that is hit is an error, never "no match".
void limits()
{
    using pcre2::Limits;
    const std::uint32_t values[] = {0, 1, 2, 10, 100, 1000, 100000};
    const std::string bad = std::string(40, 'a') + "!", longText = std::string(50000, 'a');
    for (const std::string_view pattern : {"(a+)+$"sv, "(*NO_JIT)(a+)+$"sv, "^(a|b)*$"sv, "(*NO_JIT)^(a|b)*$"sv, "(*NO_JIT)^(a|b)*?c"sv, "a"sv})
        for (int which = 0; which < 3; ++which)
            for (const std::uint32_t value : values) {
                Limits limit;
                limit.match = 100000; // or some of these would run for minutes
                (which == 0 ? limit.match : which == 1 ? limit.depth : limit.heapKib) = value;
                const Raw raw(pattern, 0, limit);
                const auto re = Regex::compile(pattern, {}, limit);
                assert(raw.code && re);
                for (const std::string& subject : {bad, longText}) {
                    if (pattern != "a") // one match each: the pattern "a" would give 50000
                        sameMatches(*re, raw, subject, 0);
                    sameReplace(*re, raw, subject, "x", 0);
                }
            }

    const auto code = [](std::string_view pattern, std::string_view subject, Limits limit) {
        const auto re = Regex::compile(pattern, {}, limit);
        const auto m = re->match(subject);
        assert(!m && re->replace(subject, "").error().code == m.error().code);
        return m.error().code;
    };
    Limits limit;
    limit.match = 1000;
    assert(code("(a+)+$", bad, limit) == pcre2::errc::matchlimit);
    assert(code("(*NO_JIT)(a+)+$", bad, limit) == pcre2::errc::matchlimit);
    limit = {};
    limit.depth = 100;
    assert(code("(*NO_JIT)^(a|b)*$", longText, limit) == pcre2::errc::depthlimit);
    limit = {};
    limit.heapKib = 100;
    assert(code("(*NO_JIT)^(a|b)*$", longText, limit) == pcre2::errc::heaplimit);
    assert(code("^(a|b)*$", longText, limit) == pcre2::errc::heaplimit); // fix 2: also after the JIT gave up
    // The default match limit already stops the classic hostile pattern.
    assert(code("(a+)+$", bad, {}) == pcre2::errc::matchlimit);

    // Fix 2: C gives up here with its default settings, the wrapper finds the match.
    const Raw raw("^(a|b)*$", 0);
    const auto re = Regex::compile("^(a|b)*$");
    std::uint32_t jit = 0;
    std::size_t jitSize = 0;
    pcre2_config_8(PCRE2_CONFIG_JIT, &jit);
    pcre2_pattern_info_8(raw.code, PCRE2_INFO_JITSIZE, &jitSize);
    Data data(raw);
    if (jitSize > 0)
        assert(pcre2_match_8(raw.code, ptr(longText), longText.size(), 0, 0, data.p, nullptr) == PCRE2_ERROR_JIT_STACKLIMIT);
    assert(*re->match(longText) && (**re->match(longText))[0] == longText);
    assert(re->replace(longText, "x") == "x");
    // The second run in the interpreter keeps the options: NOTEMPTY_ATSTART after an empty match, and global.
    sameMatches(*Regex::compile("(?=^(a|b)*$)"), Raw("(?=^(a|b)*$)", 0), longText, 0);
    const std::string two = longText + "x" + longText + "x";
    sameReplace(*Regex::compile("(a|b)+x"), Raw("(a|b)+x", 0), two, "-", PCRE2_SUBSTITUTE_GLOBAL);
    assert(Regex::compile("(a|b)+x")->replace(two, "-", Substitute::global) == "--");
    std::printf("JIT: built in %u, code for the pattern %zu bytes\n", jit, jitSize);
}

// One Regex in many threads, JIT and interpreter: every thread gets the same answer.
void threads()
{
    const std::string subject = "2026-12 and 1999-01, 2000-02";
    for (const std::string_view pattern : {"(?<year>\\d{4})-(\\d\\d)"sv, "(*NO_JIT)(?<year>\\d{4})-(\\d\\d)"sv}) {
        const Regex re = pcre2::orThrow(Regex::compile(pattern));
        std::atomic<int> good{0};
        std::vector<std::thread> pool;
        for (int t = 0; t < 8; ++t)
            pool.emplace_back([&] {
                for (int i = 0; i < 500; ++i) {
                    std::string years;
                    for (auto all = re.matches(subject); auto m = *all.next();)
                        years.append(*(*m)["year"]);
                    good += years == "202619992000" && re.replace(subject, "$2", Substitute::global) == "12 and 01, 02";
                }
            });
        for (std::thread& t : pool)
            t.join();
        assert(good == 8 * 500);
    }
}

} // namespace

int main()
{
#ifdef _MSC_VER // a failed assert prints and exits instead of opening a dialog
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
#endif

    wholeTable();
    limits();
    std::printf("all same as C API: %d cases (%d errors)\n", compared, errors);
    threads();

    // --- Every option and errc is the C constant of the same name ------------------------------------------------------
    using pcre2::errc;
    static_assert(same(Option::anchored, PCRE2_ANCHORED) && same(Option::caseless, PCRE2_CASELESS) &&
                  same(Option::dollarEndonly, PCRE2_DOLLAR_ENDONLY) && same(Option::dotall, PCRE2_DOTALL) &&
                  same(Option::endanchored, PCRE2_ENDANCHORED) && same(Option::extended, PCRE2_EXTENDED) &&
                  same(Option::literal, PCRE2_LITERAL) && same(Option::multiline, PCRE2_MULTILINE) && same(Option::ucp, PCRE2_UCP) &&
                  same(Option::utf, PCRE2_UTF));
    static_assert(same(Substitute::global, PCRE2_SUBSTITUTE_GLOBAL) && same(Substitute::literal, PCRE2_SUBSTITUTE_LITERAL) &&
                  same(Substitute::unsetEmpty, PCRE2_SUBSTITUTE_UNSET_EMPTY));
    static_assert(same(errc::end_backslash, PCRE2_ERROR_END_BACKSLASH) && same(errc::unknown_escape, PCRE2_ERROR_UNKNOWN_ESCAPE) &&
                  same(errc::quantifier_out_of_order, PCRE2_ERROR_QUANTIFIER_OUT_OF_ORDER) &&
                  same(errc::quantifier_too_big, PCRE2_ERROR_QUANTIFIER_TOO_BIG) &&
                  same(errc::missing_square_bracket, PCRE2_ERROR_MISSING_SQUARE_BRACKET) &&
                  same(errc::class_range_order, PCRE2_ERROR_CLASS_RANGE_ORDER) &&
                  same(errc::quantifier_invalid, PCRE2_ERROR_QUANTIFIER_INVALID) &&
                  same(errc::missing_closing_parenthesis, PCRE2_ERROR_MISSING_CLOSING_PARENTHESIS) &&
                  same(errc::bad_subpattern_reference, PCRE2_ERROR_BAD_SUBPATTERN_REFERENCE) &&
                  same(errc::bad_options, PCRE2_ERROR_BAD_OPTIONS) &&
                  same(errc::parentheses_nest_too_deep, PCRE2_ERROR_PARENTHESES_NEST_TOO_DEEP) &&
                  same(errc::pattern_too_large, PCRE2_ERROR_PATTERN_TOO_LARGE) && same(errc::heap_failed, PCRE2_ERROR_HEAP_FAILED) &&
                  same(errc::unmatched_closing_parenthesis, PCRE2_ERROR_UNMATCHED_CLOSING_PARENTHESIS) &&
                  same(errc::lookbehind_not_fixed_length, PCRE2_ERROR_LOOKBEHIND_NOT_FIXED_LENGTH) &&
                  same(errc::unknown_posix_class, PCRE2_ERROR_UNKNOWN_POSIX_CLASS) &&
                  same(errc::lookbehind_too_complicated, PCRE2_ERROR_LOOKBEHIND_TOO_COMPLICATED) &&
                  same(errc::duplicate_subpattern_name, PCRE2_ERROR_DUPLICATE_SUBPATTERN_NAME) &&
                  same(errc::backslash_c_caller_disabled, PCRE2_ERROR_BACKSLASH_C_CALLER_DISABLED) &&
                  same(errc::pattern_too_complicated, PCRE2_ERROR_PATTERN_TOO_COMPLICATED) &&
                  same(errc::bad_literal_options, PCRE2_ERROR_BAD_LITERAL_OPTIONS) &&
                  same(errc::backslash_k_in_lookaround, PCRE2_ERROR_BACKSLASH_K_IN_LOOKAROUND) &&
                  same(errc::badoffset, PCRE2_ERROR_BADOFFSET) && same(errc::badoption, PCRE2_ERROR_BADOPTION) &&
                  same(errc::badreplacement, PCRE2_ERROR_BADREPLACEMENT) && same(errc::badutfoffset, PCRE2_ERROR_BADUTFOFFSET) &&
                  same(errc::internal, PCRE2_ERROR_INTERNAL) && same(errc::matchlimit, PCRE2_ERROR_MATCHLIMIT) &&
                  same(errc::nomemory, PCRE2_ERROR_NOMEMORY) && same(errc::nosubstring, PCRE2_ERROR_NOSUBSTRING) &&
                  same(errc::null, PCRE2_ERROR_NULL) && same(errc::recurseloop, PCRE2_ERROR_RECURSELOOP) &&
                  same(errc::depthlimit, PCRE2_ERROR_DEPTHLIMIT) && same(errc::unset, PCRE2_ERROR_UNSET) &&
                  same(errc::repmissingbrace, PCRE2_ERROR_REPMISSINGBRACE) && same(errc::heaplimit, PCRE2_ERROR_HEAPLIMIT));
    assert(*Regex::compile("A B", Option::caseless | Option::extended)->match("xab"));
    assert(!*Regex::compile("ab", Option::anchored)->match("xab"));
    assert(Regex::compile("a.c", Option::literal)->replace("abc a.c", "$1", Substitute::literal) == "abc $1");
    assert(Regex::compile("(a)|b")->replace("ab", "<$1>", Substitute::global | Substitute::unsetEmpty) == "<a><>");

    // --- Fix 1: \C -----------------------------------------------------------------------------------------------------
    assert(Regex::compile("a\\C").error().code == pcre2::errc::backslash_c_caller_disabled);
    assert(*Regex::compile("a\\C", Option::literal)->match("a\\C"));

    // --- Names -----------------------------------------------------------------------------------------------------------
    {
        const auto re = Regex::compile("(?<year>\\d+)");
        const auto m = *re->match("in 2026");
        assert(m && (*m)["year"] == "2026" && (*m)[1] == "2026" && m->size() == 2);
        assert(!(*m)["year\0"sv] && !(*m)["yea"] && !(*m)[2] && !(*m)[std::numeric_limits<std::size_t>::max()]);
    }

    { // a group number that needs both bytes of the name table
        std::string pattern;
        for (int i = 0; i < 300; ++i)
            pattern += "(a)";
        pattern += "(?<n>b)";
        const std::string subject = std::string(300, 'a') + "b";
        const auto re = Regex::compile(pattern);
        sameMatches(*re, Raw(pattern, 0), subject, 0);
        assert((**re->match(subject))["n"] == "b");
    }

    // --- Fix 6: UTF-8 checked once, all of it ----------------------------------------------------------------------------
    {
        // \b must see the x in front of "ab", so c does not match. C forgets the x when it checks the UTF-8 again.
        const std::string_view pattern = "(*NO_JIT)b|(?<=\\bab)c", subject = "xabc";
        const Raw raw(pattern, PCRE2_UTF);
        const Data data(raw);
        assert(raw.match(subject, 3, 0, data.p) == 1 && raw.match(subject, 3, PCRE2_NO_UTF_CHECK, data.p) == PCRE2_ERROR_NOMATCH);
        const auto re = Regex::compile(pattern, Option::utf);
        auto all = re->matches(subject);
        assert(*all.next() && !*all.next() && !*re->match(subject, 3));
    }
    for (const std::string_view pattern : {"(?<=(?<=x)ab)c|"sv, "(*NO_JIT)(?<=(?<=x)ab)c|"sv, "(*UTF)(?<=(?<=x)ab)c|"sv}) {
        // The nested lookbehind steps back over \x80, a byte that never starts a character, and out of the subject.
        // C does not look at that byte before it matches from offset 3; never run that in C with JIT.
        const std::vector<char> subject = exact("\x80" "abc");
        const auto re = Regex::compile(pattern, Option::utf);
        auto all = re->matches(view(subject), 3);
        assert(is(all.next().error(), PCRE2_ERROR_UTF8_ERR20, 0) && is(all.next().error(), PCRE2_ERROR_UTF8_ERR20, 0));
        assert(is(re->match(view(subject), 3).error(), PCRE2_ERROR_UTF8_ERR20, 0));
    }

    { // next() does not check again: that would take quadratic time. The spoiled byte is behind it, and nothing looks back.
        std::string subject = "aab";
        auto all = Regex::compile("a", Option::utf)->matches(subject);
        assert(*all.next());
        subject[0] = '\xFF';
        assert(*all.next() && !*all.next());
    }

    // --- Lifetime: Match and Matches keep the pattern, not the Regex ---------------------------------------------------
    {
        const std::string subject = "a1 b2";
        auto all = pcre2::orThrow(Regex::compile("(?<n>[a-z])(\\d)")).matches(subject);
        const auto first = *all.next(), second = *all.next();
        assert((*first)["n"] == "a" && (*second)["n"] == "b" && (*second)[2] == "2" && !*all.next());
    }

    // --- Fix 4: moved-from objects ---------------------------------------------------------------------------------------
    {
        auto re = Regex::compile("a");
        auto all = re->matches("aa");
        auto m = *re->match("a");
        Regex re2 = std::move(*re);
        pcre2::Matches all2 = std::move(all);
        const pcre2::Match m2 = std::move(*m);
        assert(is(re->match("a").error(), PCRE2_ERROR_NULL) && is(re->replace("a", "b").error(), PCRE2_ERROR_NULL));
        assert(is(re->matches("a").next().error(), PCRE2_ERROR_NULL) && is(all.next().error(), PCRE2_ERROR_NULL));
        assert(m->size() == 0 && !(*m)[0] && !(*m)["n"] && m2[0] == "a");
        assert(*re2.match("a") && *all2.next() && *all2.next() && !*all2.next());
        *re = std::move(re2); // assigning a live one makes it usable again
        assert(*re->match("a"));
    }

    // --- Errors: pcre2::errc, the "pcre2" category, orThrow --------------------------------------------------------------
    const pcre2::Error e = Regex::compile("ab(c").error();
    assert(e.code == pcre2::errc::missing_closing_parenthesis && e.code.value() == PCRE2_ERROR_MISSING_CLOSING_PARENTHESIS);
    assert(e.code.category().name() == "pcre2"sv && e.message == "at offset 4: missing closing parenthesis");
    assert(e.code != std::errc::illegal_byte_sequence);
    assert(Regex::compile("\xFF", Option::utf).error().code == std::errc::illegal_byte_sequence);
    for (const int unknown : {1, 99, 100000, -1000, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()})
        assert(pcre2::category().message(unknown) == "unknown PCRE2 error");
    const auto what = [](auto call) -> std::string {
        try {
            pcre2::orThrow(call());
        } catch (const std::system_error& ex) {
            return ex.what();
        }
        return "nothing thrown";
    };
    assert(what([] { return Regex::compile("ab(c"); }) == e.message); // no text twice
    assert(what([] { return Regex::compile("a")->match("a", 2); }) == pcre2::make_error_code(pcre2::errc::badoffset).message());
    assert(what([] { return Regex::compile("a"); }) == "nothing thrown");
    std::printf("error: %s\n", e.message.c_str());

    std::puts("all tests passed");
}
