<p align="center">
  <img width="530" src="docs/logo.svg" alt="pcre2-cpp: regular expressions for modern C++">
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-17%20%7C%2023-d946ef?style=flat-square" alt="C++17 and C++23">
  <img src="https://img.shields.io/badge/PCRE2-10.50-818cf8?style=flat-square" alt="PCRE2 10.50">
  <img src="https://img.shields.io/badge/wrapper-one%20header-0ea5e9?style=flat-square" alt="the wrapper is one header">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3fb950?style=flat-square" alt="MIT license"></a>
</p>

<p align="center">
  <a href="#-quick-start">Quick start</a> ·
  <a href="#-api">API</a> ·
  <a href="#-errors">Errors</a> ·
  <a href="#-differences-from-the-c-api">Differences from C</a>
</p>

<h1></h1>

<img align="right" width="50%" src="docs/typed.svg" alt="The same job: 23 lines in C, 5 with pcre2-cpp">

**The PCRE2 you know, without the pain of C.**

A small C++17/C++23 wrapper for [PCRE2](https://github.com/PCRE2Project/pcre2) 10.50 (the 8-bit version), the C library for regular expressions with Perl syntax.

- **Easy:** groups are `std::string_view`, by number or by name.
- **Safe:** the compiled pattern frees itself, and you can set limits for patterns from outside.
- **Clear:** errors are values (`std::expected`) with the place in the pattern, or exceptions with `pcre2::orThrow`.
- **Small:** one header, C++17 or C++23, with JIT.
- **Tested:** 2927784 cases compared with the C library.

<br clear="right">

## 🚀 Quick start

### Step 1. Add it to your project

<details>
<summary><b>As a subfolder</b></summary>
<br>

```cmake
add_subdirectory(pcre2-cpp)
target_link_libraries(my_app PRIVATE pcre2_cpp::pcre2_cpp)
```

</details>

<details>
<summary><b>As an installed package</b></summary>
<br>

First `cmake --install build --prefix <folder>`, then:

```cmake
find_package(pcre2_cpp CONFIG REQUIRED) # with -DCMAKE_PREFIX_PATH=<folder>
target_link_libraries(my_app PRIVATE pcre2_cpp::pcre2_cpp)
```

The install puts `pcre2.h` and the two C++17 headers in the subfolder `pcre2_cpp`, and the C library has its own name (`pcre2_cpp_c`), so nothing overwrites the files of a system PCRE2.

</details>

### Step 2. Use it

```cpp
#include <pcre2.hpp>
#include <cstdio>
#include <string>

int main()
{
    const auto re = pcre2::Regex::compile(R"((?<year>\d{4})-(?<month>\d\d))");
    if (!re) { // a wrong pattern, e.g. "at offset 4: missing closing parenthesis"
        std::fprintf(stderr, "compile: %s\n", re.error().message.c_str());
        return 1;
    }

    const std::string text = "from 2026-12 to 2027-03";
    const auto found = re->match(text);
    if (!found) { // an error, e.g. over a limit
        std::fprintf(stderr, "match: %s\n", found.error().message.c_str());
        return 1;
    }
    if (const auto& m = *found) // no match is an empty optional, not an error
        std::printf("year %s, group 2: %s\n", std::string(*(*m)["year"]).c_str(), std::string(*(*m)[2]).c_str());
}
```

All matches and replacing, here with exceptions (`pcre2::orThrow` throws `std::system_error`):

```cpp
const auto re = pcre2::orThrow(pcre2::Regex::compile(R"((?<year>\d{4})-(?<month>\d\d))"));
const std::string text = "from 2026-12 to 2027-03";

auto all = re.matches(text);
while (const auto m = pcre2::orThrow(all.next()))
    std::printf("%s at position %td\n", std::string(*(*m)[0]).c_str(), (*m)[0]->data() - text.data());

const std::string out = pcre2::orThrow(re.replace(text, "${month}/${year}", pcre2::Substitute::global));
std::puts(out.c_str()); // from 12/2026 to 03/2027
```

A pattern or a text from outside: set limits. Going over them is an error, never "no match".

```cpp
pcre2::Limits limits;
limits.match = 100000;  // steps
limits.heapKib = 10000; // memory
const auto re = pcre2::Regex::compile("(a+)+$", {}, limits);
const auto m = re->match("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!");
if (!m && m.error().code == pcre2::errc::matchlimit)
    std::puts("too hard");
```

## 📖 API

| Call | What it does |
|---|---|
| `pcre2::Regex::compile(pattern, options = {}, limits = {})` | Compiles a pattern (`pcre2_compile`), and where possible also to machine code (`pcre2_jit_compile`). |
| `Regex::match(subject, offset = 0)` | The first match from `offset` (`pcre2_match`): `Result<std::optional<Match>>`. An empty `optional` is no match. |
| `Regex::matches(subject, offset = 0)` | All matches one after another, like `/g` in Perl: a `pcre2::Matches` object. |
| `Matches::next()` | The next match: `Result<std::optional<Match>>`, an empty `optional` after the last one. |
| `Match[n]`, `Match["name"]` | A group as `std::optional<std::string_view>`; `[0]` is the whole match. |
| `Match::size()` | The number of groups in the pattern plus one. |
| `Regex::replace(subject, replacement, options = {})` | The text with the first match replaced, or all of them (`pcre2_substitute`): `Result<std::string>`. |
| `pcre2::Option` | Options of a pattern, joined with `\|`: `anchored`, `caseless`, `dollarEndonly`, `dotall`, `endanchored`, `extended`, `literal`, `multiline`, `ucp`, `utf` (in C `PCRE2_ANCHORED` and so on). |
| `pcre2::Substitute` | Options of replacing, joined with `\|`: `global` (all), `literal` (`$` in the replacement is a normal character), `unsetEmpty` (a group without a match is an empty text, not an error). |
| `pcre2::Limits` | `match`, `depth`, `heapKib`: limits of one match. Those that you do not set have the default values of PCRE2. |
| `pcre2::Result<T>` | `pcre2::expected<T, pcre2::Error>` |
| `pcre2::expected`, `pcre2::span` | `std::expected` and `std::span` when the standard library has them (C++23, C++20); in C++17 `tl::expected` and `nonstd::span` (span-lite) with almost the same interface. |
| `pcre2::orThrow(result)` | Returns the value or throws `std::system_error` with the same code. |

<details>
<summary><b>Good to know</b></summary>
<br>

- **Threads:** you can use one `Regex` in many threads at the same time, also with JIT. After `compile` nothing changes it, and each call has its own memory for the result. `Matches` is for one thread.
- **Lifetime:** groups are views of `subject`, so the text must live as long as they do. A temporary `std::string` in `match` and `matches` does not compile: give it a name. Do not change the text during a loop over `matches`. `Match` and `Matches` keep the compiled pattern themselves, so they can live longer than the `Regex`.
- **Groups:** `nullopt` means that the group was not part of the match, or that there is no such group (also when the name has a typo). When several groups have the same name (`(?J)`), you get the first one that is set. The position of a group in the text is `m[n]->data() - subject.data()`.
- **Empty matches, `\K` and UTF-8** in `matches` are handled by `pcre2_next_match` from PCRE2: the loop always ends, and the next match does not start in the middle of a character.
- **The replacement:** `$1`, `${1}`, `$name`, `${name}` are groups, `$&` is the whole match, `$$` is the character `$`. For text from outside use `Substitute::literal`.
- **UTF-8:** without `Option::utf` the pattern and the text are single bytes, and every byte is allowed. With `Option::utf`, bad UTF-8 in the pattern, the text or the replacement is an error, and an `offset` in the middle of a character is `badutfoffset`. The whole text is checked, also before `offset`: in `match` in every call, in `matches` only once. So for a loop over a long text use `matches`.
- **An object after a move:** `Regex` and `Matches` return the error `null`, `Match` has no groups.

</details>

## ⏱️ Limits of a match

| Field | What it limits | Default | With JIT |
|---|---|---| --- |
| `match` | steps of the match | 10 000 000 | works, but the steps are counted in another way |
| `depth` | nested points of return | 10 000 000 | not used |
| `heapKib` | memory for the points of return, in KiB | 20 000 000 (about 20 GB) | not used: JIT uses only 32 KiB of stack |

- `match` counts from zero again for each start position in the text, so the worst time also grows with the length of the text.
- When JIT runs out of its 32 KiB, the wrapper repeats the match in the interpreter, which uses the heap up to `heapKib`. So for data from outside set `heapKib` too, not only `match`.
- A pattern can lower the limit itself (`(*LIMIT_MATCH=1000)` at the start), but it cannot raise it.
- The limits do not cover compiling a pattern.

## 🚨 Errors

`result.error()` is `pcre2::Error { std::error_code code; std::string message; }`. `code` has the number of the PCRE2 error (positive from compiling, negative from matching) and the category `pcre2::category()` with the name `"pcre2"`. Compare it with `pcre2::errc`, which has the names from C without `PCRE2_ERROR_`: `e.code == pcre2::errc::matchlimit`. `message` is the text from `pcre2_get_error_message`, with the place before it when PCRE2 gives one: `at offset 4: missing closing parenthesis`. This is a position in the pattern (`compile`), in the text (bad UTF-8 in `match` and `matches`) or in the replacement (`replace`). `pcre2::orThrow` throws `std::system_error`, and `what()` is `message`.

| `pcre2::errc` | When |
|---|---|
| `missing_closing_parenthesis`, `quantifier_invalid`, `end_backslash` and other positive ones | an error in the pattern |
| `bad_options`, `bad_literal_options` | an unknown option; `literal` together with an option that PCRE2 does not allow with it (e.g. `extended`, `ucp`) |
| `backslash_c_caller_disabled` | `\C` in the pattern |
| `matchlimit`, `depthlimit`, `heaplimit` | over a limit |
| `badoffset` | `offset` after the end of the text |
| `badutfoffset` | `offset` in the middle of a UTF-8 character |
| `badreplacement`, `repmissingbrace` | wrong syntax of the replacement |
| `nosubstring`, `unset` | the replacement names a group that does not exist or was not part of the match |
| `recurseloop` | recursion in the pattern without progress |
| `null` | an object after a move |
| `nomemory`, `heap_failed` | PCRE2 did not get memory |

Bad UTF-8 has 21 different numbers in PCRE2. `e.code == std::errc::illegal_byte_sequence` checks all of them at once. `pcre2::errc` has only errors that are worth telling apart; any other number also goes to `code` with its text.

## 🔍 Differences from the C API

Except for the differences in the list below, the wrapper returns exactly the same as the C API. The test checks this mostly on bad data: in 2927784 cases (922459 of them end with an error) it compares the error number, the position, every group and every byte of the result with what C gives. It uses wrong patterns, options and replacements, bad UTF-8, empty texts, zero bytes, `offset` in the middle of a character and after the end, empty matches, `\K` and limits from zero up. The differences are there on purpose:

<details>
<summary><b>Show all 6 differences</b></summary>
<br>

1. **`\C` is rejected** (`PCRE2_NEVER_BACKSLASH_C`). It matches one byte, so in UTF-8 it can end in the middle of a character, and the next match would start there.
2. **A too small JIT stack is not an error.** C then returns `PCRE2_ERROR_JIT_STACKLIMIT` (e.g. `^(a|b)*$` on 50 000 characters). The wrapper repeats the match in the interpreter, so the result is the same as in C without JIT.
3. **`offset` after the end of the text** is rejected before the call of C, which first adds it to a pointer. The error is the same.
4. **An object after a move** returns the error `null`.
5. **A group that does not exist and a group without a match** are the same in `Match`: `nullopt` (in C two different errors).
6. **Checking UTF-8 in the text.** With `offset > 0` C checks only a part of the text: from `offset` moved back by the longest lookbehind. A nested lookbehind reaches further. The interpreter then does not see this further text and answers differently from JIT (`(*NO_JIT)(?<=\bab)c` from position 3 in `xabc` finds `c`), and JIT reads memory before the text when the UTF-8 is bad. The wrapper first checks the whole text once, and then calls C with `PCRE2_NO_UTF_CHECK`. So bad UTF-8 before `offset` is an error also where C would not notice it.

</details>

## 🔧 For developers

<details>
<summary><b>Build and test</b></summary>
<br>

You need CMake 3.24 or newer and a compiler with C++17 or newer. CMake downloads PCRE2 with FetchContent (git, the release tag from the first `GIT_TAG` in `CMakeLists.txt`, together with the submodule sljit for JIT) and builds an 8-bit static library from its own CMake project, without `pcre2grep` and `pcre2test`. JIT is on for every processor that sljit supports. It also downloads two headers that replace missing types in C++17: [tl::expected](https://github.com/TartanLlama/expected) v1.3.1 and [span-lite](https://github.com/martinmoene/span-lite) v0.11.0. C++23 does not use them.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
```

```powershell
cmake --build build --config Release
```

```powershell
ctest --test-dir build -C Release --output-on-failure
```

</details>

<details>
<summary><b>CI</b></summary>
<br>

- **CI** (`.github/workflows/ci.yml`) builds the project and runs the tests on every push to `main` and every PR: GCC and Clang on Ubuntu, MSVC on Windows, in Debug and Release (C++23), GCC in C++17, and GCC with ASan and UBSan (leaks, double free, access outside a buffer, undefined behavior). After the tests it installs the package and builds `test/consumer` with `find_package`, like another project would.
- **Upstream** (`.github/workflows/upstream.yml`) checks every Monday if there is a newer PCRE2 release tag. If yes, it updates the first `GIT_TAG`, builds, runs the tests and opens an issue `Upstream <tag>: tests passed/failed` with the result and a ready change for `CMakeLists.txt` (one issue for each release). You can also start it by hand (Actions → Upstream → Run workflow).

</details>

## 🚧 Limits

- Not supported: the 16-bit and 32-bit versions, DFA matching, partial matching, callouts, saving compiled patterns, converting patterns (glob, POSIX), your own allocators, the extended syntax of the replacement (`PCRE2_SUBSTITUTE_EXTENDED`), names of `(*MARK)` and matching in bad UTF-8 (`PCRE2_MATCH_INVALID_UTF`).
- Every pattern is also compiled by JIT. For a pattern used once this is a waste of time: `(*NO_JIT)` at its start turns this off.
- `replace` first tries with a buffer for one match. When this is not enough, it does everything a second time with a buffer of the size that PCRE2 gave.
- The header includes `pcre2.h` with `PCRE2_CODE_UNIT_WIDTH` equal to 8, unless the macro is already set. It uses only names that end with `_8`, so it also works with another value.
- The result of `replace` and the groups in `Match` are normal containers: when there is no memory for them, they throw `std::bad_alloc`.

## 📄 License

PCRE2 uses the BSD license (3-clause with the PCRE2 exception), and its JIT (sljit) uses BSD 2-clause (files `LICENCE.md` and `deps/sljit` in the PCRE2 source). Both parts are linked statically here. The wrapper itself uses the MIT license (file `LICENSE`). The two C++17 headers installed with the package have their own licenses: tl::expected CC0, span-lite Boost Software License 1.0.

---

🤖 AI model used: Claude Opus 5.6 eXtra
