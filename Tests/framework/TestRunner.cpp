// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// TileRack headless test runner (docs/SPEC.md "Tests"). Every test app (TileRackTests, trTest_<area>) links it.
//
//   <app> [--filter <text>[,<text>...]] [--out <dir>] [--timeout <seconds>] [--list]
//   <app> --<command> [arguments...]        a developer command registered with TEST_COMMAND (e.g. --mix "<prompt>")
//
// Runs every registered TEST_CASE (or those whose name contains one of the filter strings, case-insensitive),
// prints PASS/FAIL/SKIP per test and a summary, and returns 0 only if nothing failed. Rendered audio and images go
// to --out (default: "test-output" next to the executable).

#include <juce_events/juce_events.h>
#include "TestFramework.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>
#include <thread>

#if JUCE_WINDOWS && defined (_MSC_VER)
 #include <excpt.h>
 // Declared here rather than including <windows.h> next to JUCE (the signature matches the SDK's).
 extern "C" __declspec (dllimport) int __stdcall SetConsoleOutputCP (unsigned int codePage);
 #define TR_TEST_HAS_SEH 1
#else
 #define TR_TEST_HAS_SEH 0
#endif

namespace tr::test
{

namespace
{
    struct TestRecord
    {
        juce::String name;
        int checks = 0;
        int failures = 0;
        int warnings = 0;
        bool skipped = false;
        juce::String skipReason;
    };

    constexpr int maxPrintedFailures = 25;

    juce::CriticalSection recordLock;
    TestRecord running;          // the test currently executing (guarded by recordLock)
    juce::File outputDir;

    void printLine (const juce::String& text)
    {
        std::fputs ((text + "\n").toRawUTF8(), stdout);
        std::fflush (stdout);
    }

    juce::String shortFileName (const char* path)
    {
        return juce::String (path).fromLastOccurrenceOf ("\\", false, false)
                                  .fromLastOccurrenceOf ("/", false, false);
    }

    juce::String areaOf (const char* testName)
    {
        return juce::String (testName).upToFirstOccurrenceOf ("/", false, false);
    }

    /** Cheap areas first so a broken module shows up quickly; slow rendering last. */
    int areaRank (const char* testName)
    {
        static const char* const order[] = { "util", "cfg", "wm", "engine", "macros", "catalog", "session", "processor",
                                             "state", "ui", "integration", "live" };
        const auto area = areaOf (testName);

        for (int i = 0; i < (int) std::size (order); ++i)
            if (area == order[i])
                return i;

        return (int) std::size (order);
    }

    //==============================================================================
    void invokeCatchingExceptions (TestFunction function, juce::String* error)
    {
        try
        {
            function();
        }
        catch (const std::exception& e)
        {
            *error = "uncaught exception: " + juce::String (e.what());
        }
        catch (...)
        {
            *error = "uncaught non-standard exception";
        }
    }

   #if TR_TEST_HAS_SEH
    // Turns crashes (access violations etc.) inside one test into a failure instead of killing the run.
    // Must not contain objects with destructors: MSVC doesn't allow __try in such functions.
    unsigned long invokeWithCrashGuard (TestFunction function, juce::String* error)
    {
        __try
        {
            invokeCatchingExceptions (function, error);
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return (unsigned long) GetExceptionCode();
        }
    }
   #endif

    juce::String runGuarded (TestFunction function)
    {
        juce::String error;

       #if TR_TEST_HAS_SEH
        if (const auto code = invokeWithCrashGuard (function, &error); code != 0)
            return "crashed with structured exception 0x" + juce::String::toHexString ((juce::int64) code).toUpperCase()
                     + (code == 0xC0000005ul ? " (access violation)" : "");
       #else
        invokeCatchingExceptions (function, &error);
       #endif

        return error;
    }

    //==============================================================================
    /** Kills the run if a single test hangs, so CI never waits forever. */
    class Watchdog
    {
    public:
        Watchdog()
            : thread ([this] { loop(); })
        {
        }

        ~Watchdog()
        {
            quit = true;
            thread.join();
        }

        void arm (double seconds)  { deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0; }
        void disarm()              { deadline = 0.0; }

    private:
        void loop()
        {
            while (! quit)
            {
                std::this_thread::sleep_for (std::chrono::milliseconds (100));
                const auto limit = deadline.load();

                if (limit > 0.0 && juce::Time::getMillisecondCounterHiRes() > limit)
                {
                    juce::String name;
                    {
                        const juce::ScopedLock sl (recordLock);
                        name = running.name;
                    }

                    printLine ("[ HANG ] " + name + " exceeded the per-test time limit (--timeout); aborting the run");
                    std::_Exit (3);
                }
            }
        }

        std::atomic<bool> quit { false };
        std::atomic<double> deadline { 0.0 };
        std::thread thread;
    };

    void onTerminate()
    {
        juce::String name;
        {
            const juce::ScopedLock sl (recordLock);
            name = running.name;
        }

        printLine ("[ ABRT ] std::terminate() called while running " + name);
        std::_Exit (4);
    }

    //==============================================================================
    struct Options
    {
        juce::StringArray filters;
        juce::File outDir;
        double timeoutSeconds = 600.0;
        bool listOnly = false;
        bool helpOnly = false;
    };

    void printUsage()
    {
        juce::String text ("Usage: <app> [--filter <text>[,<text>...]] [--out <dir>] [--timeout <seconds>] [--list]\n"
                           "  --filter   run only tests whose name contains one of the comma-separated texts (case-insensitive)\n"
                           "  --out      directory for rendered WAVs and other artefacts (default: test-output next to the exe)\n"
                           "  --timeout  per-test time limit in seconds before the run is aborted (default 600)\n"
                           "  --list     list the test names and exit\n");

        for (auto& command : commandRegistry())
            text << "  " << command.flag << "  " << command.usage << "\n";

        text << "Tests that load real VST3 plugins from C:\\Program Files\\Common Files\\VST3 skip themselves when the plugin\n"
                "is not installed (area 'integration').";
        printLine (text);
    }

    bool parseArguments (int argc, char* argv[], Options& options)
    {
        options.outDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("test-output");

        for (int i = 1; i < argc; ++i)
        {
            auto arg = juce::String (juce::CharPointer_UTF8 (argv[i]));
            juce::String value;

            if (arg.startsWith ("--") && arg.containsChar ('='))
            {
                value = arg.fromFirstOccurrenceOf ("=", false, false);
                arg = arg.upToFirstOccurrenceOf ("=", false, false);
            }

            const auto takeValue = [&]() -> bool
            {
                if (value.isNotEmpty())
                    return true;

                if (i + 1 >= argc)
                    return false;

                value = juce::String (juce::CharPointer_UTF8 (argv[++i]));
                return true;
            };

            if (arg == "--help" || arg == "-h" || arg == "/?")
            {
                options.helpOnly = true;
            }
            else if (arg == "--list")
            {
                options.listOnly = true;
            }
            else if (arg == "--filter")
            {
                if (! takeValue())
                    return false;

                options.filters.addTokens (value, ",", "\"");
                options.filters.trim();
                options.filters.removeEmptyStrings();
            }
            else if (arg == "--out")
            {
                if (! takeValue())
                    return false;

                options.outDir = juce::File::getCurrentWorkingDirectory().getChildFile (value.unquoted());
            }
            else if (arg == "--timeout")
            {
                if (! takeValue() || value.getDoubleValue() <= 0.0)
                    return false;

                options.timeoutSeconds = value.getDoubleValue();
            }
            else
            {
                printLine ("Unknown argument: " + arg);
                return false;
            }
        }

        return true;
    }

    bool matchesFilter (const TestCase& test, const juce::StringArray& filters)
    {
        if (filters.isEmpty())
            return true;

        for (auto& f : filters)
            if (juce::String (test.name).containsIgnoreCase (f))
                return true;

        return false;
    }
}

//==============================================================================
std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

Registrar::Registrar (const char* name, TestFunction function, const char* file, int line)
{
    registry().push_back ({ name, function, file, line });
}

std::vector<Command>& commandRegistry()
{
    static std::vector<Command> commands;
    return commands;
}

CommandRegistrar::CommandRegistrar (const char* flag, const char* usage, CommandFunction function)
{
    commandRegistry().push_back ({ flag, usage, function });
}

bool pass() noexcept
{
    const juce::ScopedLock sl (recordLock);
    ++running.checks;
    return true;
}

bool fail (const char* file, int line, const juce::String& expression, const juce::String& details)
{
    const juce::ScopedLock sl (recordLock);
    ++running.checks;
    ++running.failures;

    if (running.failures <= maxPrintedFailures)
        printLine ("    FAILED  " + shortFileName (file) + ":" + juce::String (line) + "  " + expression
                     + (details.isNotEmpty() ? "  ->  " + details : juce::String()));
    else if (running.failures == maxPrintedFailures + 1)
        printLine ("    ... more failures in this test are counted but not printed");

    return false;
}

void warn (const char* file, int line, const juce::String& message)
{
    const juce::ScopedLock sl (recordLock);
    ++running.warnings;
    printLine ("    WARN    " + shortFileName (file) + ":" + juce::String (line) + "  " + message);
}

void info (const juce::String& message)
{
    printLine ("    info    " + message);
}

void skip (const juce::String& reason)
{
    const juce::ScopedLock sl (recordLock);
    running.skipped = true;
    running.skipReason = reason;
}

bool check (bool ok, const char* expression, const char* file, int line)
{
    return ok ? pass() : fail (file, line, expression, {});
}

bool checkNear (double a, double b, double tolerance, const char* ea, const char* eb, const char* file, int line)
{
    if (std::abs (a - b) <= tolerance)   // NaN fails, as it should
        return pass();

    return fail (file, line, juce::String (ea) + " ~= " + eb,
                 "left = " + formatNumber (a) + ", right = " + formatNumber (b)
                   + ", |diff| = " + formatNumber (std::abs (a - b)) + " > " + formatNumber (tolerance));
}

juce::File outputDirectory()
{
    return outputDir;
}

juce::String formatNumber (double value)
{
    char text[64] = {};
    std::snprintf (text, sizeof (text), "%.6g", value);
    return text;
}

} // namespace tr::test

//==============================================================================
int main (int argc, char* argv[])
{
    using namespace tr::test;

   #if TR_TEST_HAS_SEH
    SetConsoleOutputCP (65001);   // implementation messages contain UTF-8 (e.g. em dashes)
   #endif

    std::set_terminate (onTerminate);

    juce::ScopedJuceInitialiser_GUI juceInitialiser;   // message manager on this (the main) thread

    // A registered developer command replaces the test run: "<app> --mix "vocal, warm" --seed 2".
    if (argc > 1)
    {
        const auto first = juce::String (juce::CharPointer_UTF8 (argv[1]));

        for (auto& command : commandRegistry())
        {
            if (first == command.flag)
            {
                juce::StringArray args;

                for (int i = 2; i < argc; ++i)
                    args.add (juce::String (juce::CharPointer_UTF8 (argv[i])));

                return command.function (args);
            }
        }
    }

    Options options;

    if (! parseArguments (argc, argv, options))
    {
        printUsage();
        return 2;
    }

    if (options.helpOnly)
    {
        printUsage();
        return 0;
    }

    auto tests = registry();
    std::stable_sort (tests.begin(), tests.end(), [] (const TestCase& a, const TestCase& b)
    {
        const auto ra = areaRank (a.name), rb = areaRank (b.name);

        if (ra != rb)
            return ra < rb;

        if (const auto c = std::strcmp (a.file, b.file); c != 0)
            return c < 0;

        return a.line < b.line;
    });

    {
        juce::StringArray seen;

        for (auto& t : tests)
        {
            if (seen.contains (t.name))
                printLine ("note: duplicate test name '" + juce::String (t.name) + "'");

            seen.add (t.name);
        }
    }

    tests.erase (std::remove_if (tests.begin(), tests.end(),
                                 [&] (const TestCase& t) { return ! matchesFilter (t, options.filters); }),
                 tests.end());

    if (options.listOnly)
    {
        for (auto& t : tests)
            printLine (t.name);

        return 0;
    }

    if (tests.empty())
    {
        printLine ("No tests match the filter '" + options.filters.joinIntoString (",") + "'.");
        return 2;
    }

    if (const auto r = options.outDir.createDirectory(); r.failed())
    {
        printLine ("Cannot create the output directory " + options.outDir.getFullPathName() + ": " + r.getErrorMessage());
        return 2;
    }

    outputDir = options.outDir;

   #if JUCE_DEBUG
    const char* buildType = "Debug";
   #else
    const char* buildType = "Release";
   #endif

    printLine ("TileRack tests: " + juce::String ((int) tests.size()) + " of " + juce::String ((int) registry().size())
                 + " selected (" + buildType + " build, " + juce::SystemStats::getJUCEVersion() + ")");
    printLine ("Output: " + outputDir.getFullPathName());
    printLine ({});

    int passed = 0, failed = 0, skipped = 0, warnings = 0;
    juce::StringArray failedNames;
    const auto runStart = juce::Time::getMillisecondCounterHiRes();

    {
        Watchdog watchdog;

        for (auto& t : tests)
        {
            {
                const juce::ScopedLock sl (recordLock);
                running = {};
                running.name = t.name;
            }

            printLine ("[ RUN  ] " + juce::String (t.name));

            watchdog.arm (options.timeoutSeconds);
            const auto start = juce::Time::getMillisecondCounterHiRes();
            const auto error = runGuarded (t.function);
            const auto elapsedMs = juce::Time::getMillisecondCounterHiRes() - start;
            watchdog.disarm();

            if (error.isNotEmpty())
                fail (t.file, t.line, "test body", error);

            TestRecord result;
            {
                const juce::ScopedLock sl (recordLock);
                result = running;
            }

            warnings += result.warnings;
            const auto timing = juce::String (juce::roundToInt (elapsedMs)) + " ms";

            if (result.failures > 0)
            {
                ++failed;
                failedNames.add (result.name);
                printLine ("[ FAIL ] " + result.name + "  (" + juce::String (result.failures) + " of "
                             + juce::String (result.checks) + " checks failed, " + timing + ")");
            }
            else if (result.skipped)
            {
                ++skipped;
                printLine ("[ SKIP ] " + result.name + "  (" + result.skipReason + ")");
            }
            else
            {
                ++passed;
                printLine ("[ PASS ] " + result.name + "  (" + juce::String (result.checks) + " checks, " + timing + ")");

                if (result.checks == 0)
                    printLine ("    note: this test made no checks");
            }
        }
    }

    const auto totalSeconds = (juce::Time::getMillisecondCounterHiRes() - runStart) / 1000.0;

    printLine ({});
    printLine ("==== " + juce::String (passed) + " passed, " + juce::String (failed) + " failed, "
                 + juce::String (skipped) + " skipped, " + juce::String (warnings) + " warnings  ("
                 + juce::String (totalSeconds, 1) + " s)");

    if (failed > 0)
    {
        printLine ("Failed tests:");

        for (auto& name : failedNames)
            printLine ("  " + name);
    }

    return failed > 0 ? 1 : 0;
}
