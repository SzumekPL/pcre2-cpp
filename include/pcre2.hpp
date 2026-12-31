#pragma once
// C++17/C++23 RAII wrapper for PCRE2 10.50, 8-bit library: Regex with match, matches (all of them) and
// replace. Errors carry the library's own error number as std::error_code (pcre2::errc).

#ifndef PCRE2_CODE_UNIT_WIDTH
#define PCRE2_CODE_UNIT_WIDTH 8 // pcre2.h wants a value; this header uses only the names that end in _8
#endif
#include <pcre2.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace pcre2 {

// Everything up to the inline namespaces is shared by the C++17 and C++23 variants below: one category
// object, so error codes compare equal in a program that mixes both standards.

// PCRE2 error numbers under their C names, as std::error_code: e.code == pcre2::errc::matchlimit.
// Only the ones a caller may want to tell apart; every other number arrives in Error::code just the same.
enum class errc {
    // Compiling (positive numbers): the pattern or its options are wrong.
    end_backslash = PCRE2_ERROR_END_BACKSLASH,
    unknown_escape = PCRE2_ERROR_UNKNOWN_ESCAPE,
    quantifier_out_of_order = PCRE2_ERROR_QUANTIFIER_OUT_OF_ORDER,
    quantifier_too_big = PCRE2_ERROR_QUANTIFIER_TOO_BIG,
    missing_square_bracket = PCRE2_ERROR_MISSING_SQUARE_BRACKET,
    class_range_order = PCRE2_ERROR_CLASS_RANGE_ORDER,
    quantifier_invalid = PCRE2_ERROR_QUANTIFIER_INVALID,
    missing_closing_parenthesis = PCRE2_ERROR_MISSING_CLOSING_PARENTHESIS,
    bad_subpattern_reference = PCRE2_ERROR_BAD_SUBPATTERN_REFERENCE,
    bad_options = PCRE2_ERROR_BAD_OPTIONS,
    parentheses_nest_too_deep = PCRE2_ERROR_PARENTHESES_NEST_TOO_DEEP,
    pattern_too_large = PCRE2_ERROR_PATTERN_TOO_LARGE,
    heap_failed = PCRE2_ERROR_HEAP_FAILED,
    unmatched_closing_parenthesis = PCRE2_ERROR_UNMATCHED_CLOSING_PARENTHESIS,
    lookbehind_not_fixed_length = PCRE2_ERROR_LOOKBEHIND_NOT_FIXED_LENGTH,
    unknown_posix_class = PCRE2_ERROR_UNKNOWN_POSIX_CLASS,
    lookbehind_too_complicated = PCRE2_ERROR_LOOKBEHIND_TOO_COMPLICATED,
    duplicate_subpattern_name = PCRE2_ERROR_DUPLICATE_SUBPATTERN_NAME,
    backslash_c_caller_disabled = PCRE2_ERROR_BACKSLASH_C_CALLER_DISABLED,
    pattern_too_complicated = PCRE2_ERROR_PATTERN_TOO_COMPLICATED,
    bad_literal_options = PCRE2_ERROR_BAD_LITERAL_OPTIONS,
    backslash_k_in_lookaround = PCRE2_ERROR_BACKSLASH_K_IN_LOOKAROUND,
    // Matching and replacing (negative numbers). For invalid UTF-8 (21 numbers) compare the code with
    // std::errc::illegal_byte_sequence.
    badoffset = PCRE2_ERROR_BADOFFSET,
    badoption = PCRE2_ERROR_BADOPTION,
    badreplacement = PCRE2_ERROR_BADREPLACEMENT,
    badutfoffset = PCRE2_ERROR_BADUTFOFFSET,
    internal = PCRE2_ERROR_INTERNAL,
    matchlimit = PCRE2_ERROR_MATCHLIMIT,
    nomemory = PCRE2_ERROR_NOMEMORY,
    nosubstring = PCRE2_ERROR_NOSUBSTRING,
    null = PCRE2_ERROR_NULL,
    recurseloop = PCRE2_ERROR_RECURSELOOP,
    depthlimit = PCRE2_ERROR_DEPTHLIMIT,
    unset = PCRE2_ERROR_UNSET,
    repmissingbrace = PCRE2_ERROR_REPMISSINGBRACE,
    heaplimit = PCRE2_ERROR_HEAPLIMIT,
};

} // namespace pcre2

template <>
struct std::is_error_code_enum<pcre2::errc> : std::true_type {};

namespace pcre2 {

namespace detail {
constexpr bool isUtf8Error(int c) noexcept { return c <= PCRE2_ERROR_UTF8_ERR1 && c >= PCRE2_ERROR_UTF8_ERR21; }
} // namespace detail

// name() "pcre2"; message() is pcre2_get_error_message()'s text.
inline const std::error_category& category() noexcept
{
    struct Category : std::error_category {
        const char* name() const noexcept override { return "pcre2"; }
        std::string message(int c) const override
        {
            PCRE2_UCHAR8 text[256]; // pcre2api: "a buffer size of 120 code units is ample"
            const int n = pcre2_get_error_message_8(c, text, sizeof text);
            return n < 0 ? "unknown PCRE2 error" : std::string(text, text + n);
        }
        std::error_condition default_error_condition(int c) const noexcept override
        {
            if (detail::isUtf8Error(c))
                return std::make_error_condition(std::errc::illegal_byte_sequence);
            return {c, *this};
        }
    };
    static const Category c;
    return c;
}

inline std::error_code make_error_code(errc e) noexcept { return {static_cast<int>(e), category()}; }

struct Error {
    std::error_code code; // compare: e.code == pcre2::errc::matchlimit
    std::string message;  // code.message(), after "at offset N: " when PCRE2 says where
};

namespace detail {
// offset: where in the pattern, the subject or the replacement, if PCRE2 says.
inline Error error(int c, std::size_t offset = PCRE2_UNSET)
{
    const std::error_code code(c, category());
    std::string text = code.message();
    if (offset != PCRE2_UNSET)
        text = "at offset " + std::to_string(offset) + ": " + text;
    return {code, std::move(text)};
}
} // namespace detail

// Options for Regex::compile, combined with |. Option{} is none.
enum class Option : std::uint32_t {
    anchored = PCRE2_ANCHORED,          // match only at the start offset
    caseless = PCRE2_CASELESS,          // ignore case, like (?i)
    dollarEndonly = PCRE2_DOLLAR_ENDONLY, // $ does not match before a final newline
    dotall = PCRE2_DOTALL,              // . matches newlines too, like (?s)
    endanchored = PCRE2_ENDANCHORED,    // match only up to the end of the subject
    extended = PCRE2_EXTENDED,          // ignore white space and # comments in the pattern, like (?x)
    literal = PCRE2_LITERAL,            // the pattern is plain text
    multiline = PCRE2_MULTILINE,        // ^ and $ match at every line, like (?m)
    ucp = PCRE2_UCP,                    // \w, \d, \s, \b and POSIX classes use Unicode properties
    utf = PCRE2_UTF,                    // pattern and subject are UTF-8 (checked), not single bytes
};
constexpr Option operator|(Option a, Option b) noexcept
{
    return static_cast<Option>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

// Options for Regex::replace, combined with |. Substitute{} is none: the first match only.
enum class Substitute : std::uint32_t {
    global = PCRE2_SUBSTITUTE_GLOBAL,          // replace all matches
    literal = PCRE2_SUBSTITUTE_LITERAL,        // the replacement is plain text: $ is not special
    unsetEmpty = PCRE2_SUBSTITUTE_UNSET_EMPTY, // a group that took no part in the match is "", not an error
};
constexpr Substitute operator|(Substitute a, Substitute b) noexcept
{
    return static_cast<Substitute>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

// Limits for one match attempt, against hostile patterns and subjects. Going over one is an error, never "no match".
// Not set: the default PCRE2 was built with. The pattern itself can only lower them, e.g. (*LIMIT_MATCH=1000).
struct Limits {
    std::optional<std::uint32_t> match;   // backtracking steps from one start position (default 10 million)
    std::optional<std::uint32_t> depth;   // nested backtracking points (default 10 million); not used by the JIT
    std::optional<std::uint32_t> heapKib; // memory for backtracking (default 20 GB); the JIT uses none
};

namespace detail {

struct Free {
    void operator()(pcre2_code_8* p) const noexcept { pcre2_code_free_8(p); }
    void operator()(pcre2_match_context_8* p) const noexcept { pcre2_match_context_free_8(p); }
    void operator()(pcre2_match_data_8* p) const noexcept { pcre2_match_data_free_8(p); }
};

// A compiled pattern. Nothing changes it after Regex::compile, so threads may share it (pcre2api, "Multithreading").
struct Program {
    std::unique_ptr<pcre2_code_8, Free> code;
    std::unique_ptr<pcre2_match_context_8, Free> limits; // null: the defaults
};

} // namespace detail

// One match. The groups are views into the subject, which must live as long as they are used.
// A moved-from Match has no groups.
class Match {
public:
    // Group n; 0 is the whole match. nullopt: the group took no part in the match, or there is no such group.
    std::optional<std::string_view> operator[](std::size_t n) const
    {
        if (n >= size() || offsets_[2 * n] == PCRE2_UNSET)
            return std::nullopt;
        return subject_.substr(offsets_[2 * n], offsets_[2 * n + 1] - offsets_[2 * n]);
    }

    // The group with this name; if several share it, the first one that took part in the match.
    std::optional<std::string_view> operator[](std::string_view name) const
    {
        if (size() == 0)
            return std::nullopt;
        const pcre2_code_8* code = program_->code.get();
        std::uint32_t count = 0, entrySize = 0;
        PCRE2_SPTR8 entry = nullptr; // the group number in 2 bytes, then the name and a NUL
        pcre2_pattern_info_8(code, PCRE2_INFO_NAMECOUNT, &count);
        pcre2_pattern_info_8(code, PCRE2_INFO_NAMEENTRYSIZE, &entrySize);
        pcre2_pattern_info_8(code, PCRE2_INFO_NAMETABLE, &entry);
        for (; count > 0; --count, entry += entrySize)
            if (name == reinterpret_cast<const char*>(entry + 2))
                if (const auto group = (*this)[std::size_t{entry[0]} * 256 + entry[1]])
                    return group;
        return std::nullopt;
    }

    // Number of groups in the pattern, plus one for the whole match.
    std::size_t size() const noexcept { return offsets_.size() / 2; }

    // For Matches: copies the result out of `data`.
    Match(std::shared_ptr<const detail::Program> program, std::string_view subject, pcre2_match_data_8* data)
        : program_(std::move(program)), subject_(subject),
          offsets_(pcre2_get_ovector_pointer_8(data),
                   pcre2_get_ovector_pointer_8(data) + std::size_t{2} * pcre2_get_ovector_count_8(data))
    {
    }

private:
    std::shared_ptr<const detail::Program> program_; // for the names
    std::string_view subject_;
    std::vector<std::size_t> offsets_; // start and end of every group
};

} // namespace pcre2

// C++23: std::expected and std::span. Older: the header-only tl::expected and span-lite (which
// itself uses std::span in C++20), fetched by CMake and installed next to this header.
// Each variant opens its own inline namespace, so a program mixing C++17 and C++23 targets gets
// distinct symbols instead of one inline function name with two different return types.
#if __has_include(<version>)
#include <version>
#endif
#if defined(__cpp_lib_expected) && __cpp_lib_expected >= 202202L
#include <expected>
#include <span>
namespace pcre2 { inline namespace cxx23 {
using std::expected;
using std::span;
using std::unexpected;
#else
#include <nonstd/span.hpp>
#include <tl/expected.hpp>
namespace pcre2 { inline namespace cxx17 {
using nonstd::span;
using tl::expected;
using tl::unexpected;
#endif

template <class T>
using Result = expected<T, Error>;

// The exception API for every function: throws std::system_error(code, message).
template <class T>
T orThrow(Result<T> r)
{
    if (!r) {
        const Error& e = r.error();
        const std::string text = e.code.message();
        if (e.message == text)
            throw std::system_error(e.code); // what() would repeat the same text twice
        const std::size_t end = e.message.rfind(": " + text); // after "at offset N": what() adds it itself
        throw std::system_error(e.code, e.message.substr(0, end));
    }
    if constexpr (!std::is_void_v<T>)
        return std::move(*r);
}

// All matches in one subject, one after another, as in Perl's /g: from Regex::matches. Move-only.
class Matches {
public:
    // The next match, or nullopt after the last one. After an error the next call tries the same place again.
    // Errors: see Regex::match.
    Result<std::optional<Match>> next()
    {
        if (!program_)
            return unexpected(detail::error(PCRE2_ERROR_NULL));
        if (!data_)
            return unexpected(detail::error(PCRE2_ERROR_NOMEMORY));
        if (offset_ > subject_.size()) // C adds the offset to the pointer before it checks it
            return unexpected(detail::error(PCRE2_ERROR_BADOFFSET));
        if (done_)
            return std::optional<Match>();
        int rc = options_ == 0 && offset_ > 0 ? checkUtf8() : 0; // 0: no PCRE2_NO_UTF_CHECK, so not checked yet
        if (rc == 0)
            rc = run(offset_, options_, program_->limits.get());
        if (rc == PCRE2_ERROR_JIT_STACKLIMIT) // the JIT has 32 KiB for backtracking, the interpreter Limits::heapKib
            rc = run(offset_, options_ | PCRE2_NO_JIT, program_->limits.get());
        if (rc == PCRE2_ERROR_NOMATCH) {
            done_ = true;
            return std::optional<Match>();
        }
        if (rc < 0)
            return unexpected(detail::error(rc, detail::isUtf8Error(rc) ? pcre2_get_startchar_8(data_.get()) : PCRE2_UNSET));
        Match m(program_, subject_, data_.get());
        done_ = pcre2_next_match_8(data_.get(), &offset_, &options_) == 0;
        options_ |= PCRE2_NO_UTF_CHECK; // all of it is checked by now; again each time would be quadratic
        return m;
    }

private:
    friend class Regex;
    Matches(std::shared_ptr<const detail::Program> program, std::string_view subject, std::size_t offset)
        : program_(std::move(program)), subject_(subject), offset_(offset),
          data_(program_ ? pcre2_match_data_create_from_pattern_8(program_->code.get(), nullptr) : nullptr)
    {
    }

    int run(std::size_t offset, std::uint32_t options, pcre2_match_context_8* context)
    {
        return pcre2_match_8(program_->code.get(), reinterpret_cast<PCRE2_SPTR8>(subject_.data()), subject_.size(),
                             offset, options, data_.get(), context);
    }

    // Before the first match from an offset > 0. There C checks the UTF-8 only from the offset back by the longest
    // lookbehind. Nested lookbehinds and \X look further back, and on invalid bytes they leave the subject.
    int checkUtf8()
    {
        std::uint32_t all = 0; // with the options set in the pattern itself, like (*UTF)
        pcre2_pattern_info_8(program_->code.get(), PCRE2_INFO_ALLOPTIONS, &all);
        if ((all & PCRE2_UTF) != 0) {
            if (offset_ < subject_.size() && (static_cast<unsigned char>(subject_[offset_]) & 0xC0) == 0x80)
                return PCRE2_ERROR_BADUTFOFFSET;
            // A match from offset 0 first checks everything; a limit of 0 steps then ends it.
            const std::unique_ptr<pcre2_match_context_8, detail::Free> context(pcre2_match_context_create_8(nullptr));
            if (!context)
                return PCRE2_ERROR_NOMEMORY;
            pcre2_set_match_limit_8(context.get(), 0);
            if (const int rc = run(0, PCRE2_NO_JIT, context.get()); detail::isUtf8Error(rc))
                return rc;
        }
        options_ = PCRE2_NO_UTF_CHECK;
        return 0;
    }

    std::shared_ptr<const detail::Program> program_;
    std::string_view subject_;
    std::size_t offset_;
    std::uint32_t options_ = 0;
    bool done_ = false;
    std::unique_ptr<pcre2_match_data_8, detail::Free> data_;
};

// A compiled pattern; move-only. The const functions may run in many threads at once on the same object.
// Every function of a moved-from Regex gives errc::null.
class Regex {
public:
    Regex(Regex&&) noexcept = default; // so no copies
    Regex& operator=(Regex&&) noexcept = default;

    // Compiles the pattern, also to machine code (JIT) where PCRE2 can. Errors: what is wrong in the pattern;
    // the message says at which offset. \C (one byte, even inside a UTF-8 character) is refused.
    static Result<Regex> compile(std::string_view pattern, Option options = {}, Limits limits = {})
    {
        auto bits = static_cast<std::uint32_t>(options);
        if ((bits & PCRE2_LITERAL) == 0) // C does not take the two together; there \C is plain text
            bits |= PCRE2_NEVER_BACKSLASH_C;
        const auto program = std::make_shared<detail::Program>();
        int error = 0;
        std::size_t offset = 0;
        program->code.reset(pcre2_compile_8(reinterpret_cast<PCRE2_SPTR8>(pattern.data()), pattern.size(), bits, &error,
                                            &offset, nullptr));
        if (!program->code)
            return unexpected(detail::error(error, offset));
        // Fails when this pattern or this machine cannot have JIT; pcre2_match then uses the interpreter.
        pcre2_jit_compile_8(program->code.get(), PCRE2_JIT_COMPLETE);
        if (limits.match || limits.depth || limits.heapKib) {
            pcre2_match_context_8* context = pcre2_match_context_create_8(nullptr);
            if (!context)
                return unexpected(detail::error(PCRE2_ERROR_NOMEMORY));
            program->limits.reset(context);
            if (limits.match)
                pcre2_set_match_limit_8(context, *limits.match);
            if (limits.depth)
                pcre2_set_depth_limit_8(context, *limits.depth);
            if (limits.heapKib)
                pcre2_set_heap_limit_8(context, *limits.heapKib);
        }
        return Regex(program);
    }

    // The first match at or after `offset` (lookbehinds and \b see the text before it), or nullopt.
    // Errors: matchlimit, depthlimit, heaplimit, recurseloop, badoffset (past the end of the subject), nomemory;
    // with Option::utf also invalid UTF-8 anywhere in the subject (std::errc::illegal_byte_sequence) and
    // badutfoffset (inside a character).
    Result<std::optional<Match>> match(std::string_view subject, std::size_t offset = 0) const
    {
        return Matches(program_, subject, offset).next();
    }

    // All matches from `offset` on. The subject must not change until the last next().
    Matches matches(std::string_view subject, std::size_t offset = 0) const { return {program_, subject, offset}; }

    // The groups are views into the subject, so a temporary string is refused: give it a name first.
    template <class A>
    void match(const std::basic_string<char, std::char_traits<char>, A>&&, std::size_t = 0) const = delete;
    template <class A>
    void matches(const std::basic_string<char, std::char_traits<char>, A>&&, std::size_t = 0) const = delete;

    // The subject with the first match (all: Substitute::global) replaced. In the replacement $1, ${1}, $name and
    // ${name} are groups, $& is the whole match and $$ is a $; see pcre2_substitute in pcre2api.
    // Errors: as match; badreplacement, repmissingbrace, nosubstring (no such group), unset (the group took no part
    // in the match), all with the offset in the replacement; invalid UTF-8 in the replacement.
    Result<std::string> replace(std::string_view subject, std::string_view replacement, Substitute options = {}) const
    {
        if (!program_)
            return unexpected(detail::error(PCRE2_ERROR_NULL));
        std::uint32_t bits = static_cast<std::uint32_t>(options) | PCRE2_SUBSTITUTE_OVERFLOW_LENGTH;
        std::string out(subject.size() + replacement.size() + 1, '\0'); // + 1: C ends the output with a NUL
        for (;;) {
            std::size_t n = out.size();
            const int rc = pcre2_substitute_8(
                program_->code.get(), reinterpret_cast<PCRE2_SPTR8>(subject.data()), subject.size(), 0, bits, nullptr,
                program_->limits.get(), reinterpret_cast<PCRE2_SPTR8>(replacement.data()), replacement.size(),
                reinterpret_cast<PCRE2_UCHAR8*>(out.data()), &n);
            if (rc == PCRE2_ERROR_JIT_STACKLIMIT) { // as in Matches::next
                bits |= PCRE2_NO_JIT;
            } else if (rc == PCRE2_ERROR_NOMEMORY && n != PCRE2_UNSET) { // `out` was too small: n is the size it needs
                out.resize(n);
            } else if (rc < 0) {
                return unexpected(detail::error(rc, n));
            } else {
                out.resize(n);
                return out;
            }
        }
    }

private:
    explicit Regex(std::shared_ptr<const detail::Program> program) : program_(std::move(program)) {}
    std::shared_ptr<const detail::Program> program_; // shared with Matches and Match, so they may outlive the Regex
};

}} // namespace pcre2::cxx23 or pcre2::cxx17
