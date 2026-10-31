// The engine log (core/log.hpp): format strings, levels, truncation and the
// sink that tests and tools capture messages with.
#include <doctest.h>

#include <string>
#include <vector>

#include "core/log.hpp"

using namespace lumi;

namespace {

struct captured {
    log_level   level;
    std::string text;
};

std::vector<captured> g_captured;

void capture(log_level level, std::string_view message)
{
    g_captured.push_back({level, std::string(message)});
}

// Routes the log into g_captured for the scope, then back to stderr.
struct capture_scope {
    capture_scope()
    {
        g_captured.clear();
        log_set_sink(capture);
    }
    capture_scope(const capture_scope&)            = delete;
    capture_scope& operator=(const capture_scope&) = delete;
    capture_scope(capture_scope&&)                 = delete;
    capture_scope& operator=(capture_scope&&)      = delete;
    ~capture_scope() { log_set_sink(nullptr); }
};

}  // namespace

TEST_CASE("log: each wrapper reports its level")
{
    capture_scope scope;
    log_info("a");
    log_warn("b");
    log_error("c");
    REQUIRE(g_captured.size() == 3);
    CHECK(g_captured[0].level == log_level::info);
    CHECK(g_captured[1].level == log_level::warning);
    CHECK(g_captured[2].level == log_level::error);
}

TEST_CASE("log: messages are std::format strings")
{
    capture_scope scope;
    log_info("Loaded {} prefab(s) from '{}' in {:.2f} ms", 3u, "assets", 1.5f);
    log_error("{}x{} {{braces}}", 16, 9);
    REQUIRE(g_captured.size() == 2);
    CHECK(g_captured[0].text == "Loaded 3 prefab(s) from 'assets' in 1.50 ms");
    CHECK(g_captured[1].text == "16x9 {braces}");
}

TEST_CASE("log: a message longer than the buffer is cut with an ellipsis")
{
    capture_scope     scope;
    const std::string long_text(LOG_FORMAT_BUFFER_BYTES + 100, 'x');
    log_warn("{}", long_text);
    REQUIRE(g_captured.size() == 1);
    const std::string& text = g_captured[0].text;
    REQUIRE(text.size() == LOG_FORMAT_BUFFER_BYTES);
    CHECK(text.substr(text.size() - 3) == "...");
    CHECK(text[text.size() - 4] == 'x');
}

TEST_CASE("log: log_write passes text through unformatted and untruncated")
{
    capture_scope     scope;
    const std::string long_text(LOG_FORMAT_BUFFER_BYTES * 2, 'y');
    log_write(log_level::info, long_text);
    log_write(log_level::error, "{not a format}");
    REQUIRE(g_captured.size() == 2);
    CHECK(g_captured[0].text == long_text);
    CHECK(g_captured[1].text == "{not a format}");
}

TEST_CASE("log: every level has a name")
{
    CHECK(
        std::string(LOG_LEVEL_NAMES[static_cast<uint32_t>(log_level::info)]) ==
        "INFO");
    CHECK(std::string(
              LOG_LEVEL_NAMES[static_cast<uint32_t>(log_level::warning)]) ==
          "WARN");
    CHECK(
        std::string(LOG_LEVEL_NAMES[static_cast<uint32_t>(log_level::error)]) ==
        "ERROR");
}
