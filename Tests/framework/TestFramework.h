// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

#include <juce_core/juce_core.h>
#include <type_traits>
#include <vector>

// A tiny self-contained test framework (no third-party code).
//
//   TEST_CASE ("area/what it checks") { CHECK (x > 0); CHECK_EQ (a, b); REQUIRE (ptr != nullptr); ... }
//
// Test names start with an area prefix ("params/", "audio/", ...) which orders the run and makes --filter easy.
// CHECK-style macros record file:line plus the values involved and keep going; REQUIRE-style macros also leave
// the test (they expand to a 'return', so use them in the test body only). The runner lives in TestMain.cpp.

namespace tr::test
{

using TestFunction = void (*)();

struct TestCase
{
    const char* name;
    TestFunction function;
    const char* file;
    int line;
};

/** Every registered test. A function-local static, so registering from static initialisers in any
    translation unit is safe. */
std::vector<TestCase>& registry();

struct Registrar
{
    Registrar (const char* name, TestFunction function, const char* file, int line);
};

/** Developer commands ("--scan", "--layout", ...) that replace the test run when given as the first argument.
    The function receives the remaining arguments and returns the process exit code. Register with TEST_COMMAND. */
using CommandFunction = int (*) (const juce::StringArray& args);

struct Command
{
    const char* flag;    // e.g. "--mix"
    const char* usage;   // one line for --help, e.g. "\"<prompt>\" [--seed <n>]  print the offline mixer's chain"
    CommandFunction function;
};

std::vector<Command>& commandRegistry();

struct CommandRegistrar
{
    CommandRegistrar (const char* flag, const char* usage, CommandFunction function);
};

//==============================================================================
// Result recording. Thread-safe; normally used through the macros below.

bool pass() noexcept;
bool fail (const char* file, int line, const juce::String& expression, const juce::String& details);
void warn (const char* file, int line, const juce::String& message);
void info (const juce::String& message);
void skip (const juce::String& reason);

bool check (bool ok, const char* expression, const char* file, int line);
bool checkNear (double a, double b, double tolerance, const char* ea, const char* eb, const char* file, int line);

/** The --out directory (exists by the time tests run). */
juce::File outputDirectory();

//==============================================================================
juce::String formatNumber (double value);

/** Readable value for failure messages. */
template <typename T>
juce::String describe (const T& value)
{
    using V = std::decay_t<T>;

    if constexpr (std::is_same_v<V, bool>)
        return value ? "true" : "false";
    else if constexpr (std::is_enum_v<V>)
        return juce::String ((juce::int64) value);
    else if constexpr (std::is_integral_v<V>)
        return juce::String ((juce::int64) value);
    else if constexpr (std::is_floating_point_v<V>)
        return formatNumber ((double) value);
    else if constexpr (std::is_convertible_v<const T&, juce::String>)
        return "\"" + juce::String (value) + "\"";
    else
        return "<value>";
}

template <typename A, typename B>
bool compareResult (bool ok, const A& a, const B& b, const char* op,
                    const char* ea, const char* eb, const char* file, int line)
{
    if (ok)
        return pass();

    return fail (file, line, juce::String (ea) + " " + op + " " + eb,
                 "left = " + describe (a) + ", right = " + describe (b));
}

template <typename A, typename B> bool checkEq (const A& a, const B& b, const char* ea, const char* eb, const char* f, int l) { return compareResult (a == b, a, b, "==", ea, eb, f, l); }
template <typename A, typename B> bool checkNe (const A& a, const B& b, const char* ea, const char* eb, const char* f, int l) { return compareResult (a != b, a, b, "!=", ea, eb, f, l); }
template <typename A, typename B> bool checkLt (const A& a, const B& b, const char* ea, const char* eb, const char* f, int l) { return compareResult (a < b,  a, b, "<",  ea, eb, f, l); }
template <typename A, typename B> bool checkLe (const A& a, const B& b, const char* ea, const char* eb, const char* f, int l) { return compareResult (a <= b, a, b, "<=", ea, eb, f, l); }
template <typename A, typename B> bool checkGt (const A& a, const B& b, const char* ea, const char* eb, const char* f, int l) { return compareResult (a > b,  a, b, ">",  ea, eb, f, l); }
template <typename A, typename B> bool checkGe (const A& a, const B& b, const char* ea, const char* eb, const char* f, int l) { return compareResult (a >= b, a, b, ">=", ea, eb, f, l); }

} // namespace tr::test

//==============================================================================
#define TR_TEST_CAT_INNER(a, b) a##b
#define TR_TEST_CAT(a, b) TR_TEST_CAT_INNER (a, b)

#define TEST_CASE(testName) \
    static void TR_TEST_CAT (trTestBody_, __LINE__)(); \
    static const tr::test::Registrar TR_TEST_CAT (trTestRegistrar_, __LINE__) { testName, &TR_TEST_CAT (trTestBody_, __LINE__), __FILE__, __LINE__ }; \
    static void TR_TEST_CAT (trTestBody_, __LINE__)()

// TEST_COMMAND ("--mix", "\"<prompt>\"  print the offline chain") { ...; return 0; }   (body receives 'args')
#define TEST_COMMAND(flag, usage) \
    static int TR_TEST_CAT (trCommandBody_, __LINE__) (const juce::StringArray&); \
    static const tr::test::CommandRegistrar TR_TEST_CAT (trCommandRegistrar_, __LINE__) { flag, usage, &TR_TEST_CAT (trCommandBody_, __LINE__) }; \
    static int TR_TEST_CAT (trCommandBody_, __LINE__) ([[maybe_unused]] const juce::StringArray& args)

// Expressions (not statements), so they nest anywhere and evaluate 'msg' only on failure.
#define CHECK(cond)            tr::test::check (static_cast<bool> (cond), #cond, __FILE__, __LINE__)
#define CHECK_MSG(cond, msg)   (static_cast<bool> (cond) ? tr::test::pass() : tr::test::fail (__FILE__, __LINE__, #cond, juce::String (msg)))
#define CHECK_EQ(a, b)         tr::test::checkEq ((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_NE(a, b)         tr::test::checkNe ((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_LT(a, b)         tr::test::checkLt ((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_LE(a, b)         tr::test::checkLe ((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_GT(a, b)         tr::test::checkGt ((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_GE(a, b)         tr::test::checkGe ((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_NEAR(a, b, tol)  tr::test::checkNear ((double) (a), (double) (b), (double) (tol), #a, #b, __FILE__, __LINE__)

// Not a failure: printed and counted as a warning (for heuristics that are informative but not contractual).
#define CHECK_SOFT(cond, msg)  (static_cast<bool> (cond) ? true : (tr::test::warn (__FILE__, __LINE__, juce::String (#cond) + "  ->  " + juce::String (msg)), false))

// Statements that leave the current test (use in the TEST_CASE body only).
#define REQUIRE(cond)          if (CHECK (cond)) {} else return
#define REQUIRE_MSG(cond, msg) if (CHECK_MSG (cond, msg)) {} else return
#define SKIP_TEST(reason)      return tr::test::skip (juce::String (reason))

#define TEST_INFO(msg)         tr::test::info (juce::String (msg))
