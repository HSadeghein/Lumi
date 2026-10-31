#include "input/bindings.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace lumi::input {

namespace {

std::string_view trim(std::string_view text)
{
    const auto space = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!text.empty() && space(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && space(text.back()))
        text.remove_suffix(1);
    return text;
}

bool parse_float(std::string_view text, float& out)
{
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), out);
    return error == std::errc{} && end == text.data() + text.size();
}

// The action and axis name tables a context binds to; text_entry has none.
struct context_tables {
    const std::string_view* actions      = nullptr;
    uint32_t                action_count = 0;
    const std::string_view* axes         = nullptr;
    uint32_t                axis_count   = 0;
};

context_tables tables_for(input_context context)
{
    switch (context) {
        case input_context::gameplay:
            return {GAME_ACTION_NAMES.data(), GAME_ACTION_COUNT,
                    GAME_AXIS_NAMES.data(), GAME_AXIS_COUNT};
        case input_context::app:
        case input_context::free_camera:
            return {APP_ACTION_NAMES.data(), APP_ACTION_COUNT,
                    APP_AXIS_NAMES.data(), APP_AXIS_COUNT};
        case input_context::text_entry:
        case input_context::count:
            break;
    }
    return {};
}

uint32_t find_in(const std::string_view* names, uint32_t count,
                 std::string_view name)
{
    for (uint32_t i = 0; i < count; ++i)
        if (names[i] == name)
            return i;
    return count;
}

void log_line(uint32_t line, const char* what, std::string_view text)
{
    std::fprintf(stderr, "bindings: line %u: %s '%.*s'\n", line, what,
                 static_cast<int>(text.size()), text.data());
}

// One "[+|-]device:name[*gain] option..." entry into `out` (source, scale,
// options; context, kind and target are already set).
bool parse_entry(std::string_view text, binding& out, uint32_t line)
{
    text       = trim(text);
    float sign = 1.0f;
    if (!text.empty() && (text.front() == '+' || text.front() == '-')) {
        sign = text.front() == '-' ? -1.0f : 1.0f;
        text.remove_prefix(1);
    }

    const size_t     space   = text.find_first_of(" \t");
    std::string_view control = text.substr(0, space);
    std::string_view options = space == std::string_view::npos
                                   ? std::string_view{}
                                   : text.substr(space);

    float gain = 1.0f;
    if (const size_t star = control.find('*'); star != std::string_view::npos) {
        if (!parse_float(control.substr(star + 1), gain)) {
            log_line(line, "bad scale in", text);
            return false;
        }
        control = control.substr(0, star);
    }
    const std::optional<input_source> source = parse_input_source(control);
    if (!source) {
        log_line(line, "unknown control", control);
        return false;
    }
    out.source = *source;
    out.scale  = sign * gain;

    while (!(options = trim(options)).empty()) {
        const size_t           end    = options.find_first_of(" \t");
        const std::string_view option = options.substr(0, end);
        options = end == std::string_view::npos ? std::string_view{}
                                                : options.substr(end);
        if (option == "ctrl")
            out.modifiers |= MOD_CTRL;
        else if (option == "alt")
            out.modifiers |= MOD_ALT;
        else if (option == "shift")
            out.modifiers |= MOD_SHIFT;
        else if (option == "gui")
            out.modifiers |= MOD_GUI;
        else {
            const size_t           equals = option.find('=');
            const std::string_view key    = option.substr(0, equals);
            float                  value  = 0.0f;
            if (equals == std::string_view::npos ||
                !parse_float(option.substr(equals + 1), value)) {
                log_line(line, "bad option", option);
                return false;
            }
            if (key == "dead_zone")
                out.dead_zone = value;
            else if (key == "press_at")
                out.press_at = value;
            else if (key == "release_at")
                out.release_at = value;
            else if (key == "scale")
                out.scale = sign * value;
            else {
                log_line(line, "unknown option", option);
                return false;
            }
        }
    }
    return true;
}

void append_float(std::string& out, float value)
{
    char buffer[32];
    const auto [end, error] =
        std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, error == std::errc{} ? end : buffer);
}

void append_entry(std::string& out, const binding& b)
{
    if (b.scale < 0.0f)
        out += '-';
    char source[64];
    out.append(source, format_input_source(b.source, source, sizeof(source)));
    const float gain = b.scale < 0.0f ? -b.scale : b.scale;
    if (gain != 1.0f) {
        out += '*';
        append_float(out, gain);
    }
    if (b.modifiers & MOD_CTRL)
        out += " ctrl";
    if (b.modifiers & MOD_ALT)
        out += " alt";
    if (b.modifiers & MOD_SHIFT)
        out += " shift";
    if (b.modifiers & MOD_GUI)
        out += " gui";
    const binding defaults{};
    const auto    option = [&](const char* name, float value, float fallback) {
        if (value == fallback)
            return;
        out += ' ';
        out += name;
        out += '=';
        append_float(out, value);
    };
    option("dead_zone", b.dead_zone, defaults.dead_zone);
    option("press_at", b.press_at, defaults.press_at);
    option("release_at", b.release_at, defaults.release_at);
}

bool same_action(const binding& a, const binding& b)
{
    return a.context == b.context && a.kind == b.kind && a.target == b.target;
}

}  // namespace

bool parse_bindings(std::string_view text, binding_set& out)
{
    bool          ok      = true;
    uint32_t      line_no = 0;
    input_context context = input_context::count;  // none until a [section]

    while (!text.empty()) {
        const size_t     newline = text.find('\n');
        std::string_view line    = text.substr(0, newline);
        text = newline == std::string_view::npos ? std::string_view{}
                                                 : text.substr(newline + 1);
        ++line_no;
        if (const size_t hash = line.find('#'); hash != std::string_view::npos)
            line = line.substr(0, hash);
        line = trim(line);
        if (line.empty())
            continue;

        if (line.front() == '[') {
            const std::string_view name =
                trim(line.substr(1, line.find(']') - 1));
            context = static_cast<input_context>(
                find_name(INPUT_CONTEXT_NAMES, name));
            if (context == input_context::count) {
                log_line(line_no, "unknown context", name);
                ok = false;
            }
            continue;
        }

        const size_t equals = line.find('=');
        if (equals == std::string_view::npos ||
            context == input_context::count) {
            log_line(line_no, "expected 'action = controls' under a [context]",
                     line);
            ok = false;
            continue;
        }
        const std::string_view name   = trim(line.substr(0, equals));
        const context_tables   tables = tables_for(context);

        binding prototype{};
        prototype.context = context;
        if (const uint32_t action =
                find_in(tables.actions, tables.action_count, name);
            action < tables.action_count) {
            prototype.kind   = binding_kind::button;
            prototype.target = static_cast<uint8_t>(action);
        } else if (const uint32_t axis =
                       find_in(tables.axes, tables.axis_count, name);
                   axis < tables.axis_count) {
            prototype.kind   = binding_kind::axis;
            prototype.target = static_cast<uint8_t>(axis);
        } else {
            log_line(line_no, "unknown action", name);
            ok = false;
            continue;
        }

        std::string_view entries = line.substr(equals + 1);
        while (!entries.empty()) {
            const size_t           comma = entries.find(',');
            const std::string_view entry = entries.substr(0, comma);
            entries                      = comma == std::string_view::npos
                                               ? std::string_view{}
                                               : entries.substr(comma + 1);
            if (trim(entry).empty())
                continue;
            binding b = prototype;
            if (!parse_entry(entry, b, line_no)) {
                ok = false;
                continue;
            }
            if (out.count == MAX_BINDINGS) {
                log_line(line_no, "more than MAX_BINDINGS, dropped", entry);
                ok = false;
                continue;
            }
            out.bindings[out.count++] = b;
        }
    }
    sort_bindings_by_context(out);
    return ok;
}

std::string serialize_bindings(const binding_set& set)
{
    std::string out;
    for (uint32_t c = 0; c < INPUT_CONTEXT_COUNT; ++c) {
        const auto           context = static_cast<input_context>(c);
        const context_tables tables  = tables_for(context);
        bool                 header  = false;
        for (uint32_t k = 0; k < 2; ++k) {
            const auto              kind = static_cast<binding_kind>(k);
            const std::string_view* names =
                kind == binding_kind::button ? tables.actions : tables.axes;
            const uint32_t count = kind == binding_kind::button
                                       ? tables.action_count
                                       : tables.axis_count;
            for (uint32_t target = 0; target < count; ++target) {
                bool first = true;
                for (uint32_t i = 0; i < set.count; ++i) {
                    const binding& b = set.bindings[i];
                    if (b.context != context || b.kind != kind ||
                        b.target != target)
                        continue;
                    if (!header) {
                        out += out.empty() ? "[" : "\n[";
                        out += INPUT_CONTEXT_NAMES[c];
                        out += "]\n";
                        header = true;
                    }
                    if (first) {
                        out += names[target];
                        out += " = ";
                        first = false;
                    } else {
                        out += ", ";
                    }
                    append_entry(out, b);
                }
                if (!first)
                    out += '\n';
            }
        }
    }
    return out;
}

void apply_binding_overrides(binding_set& base, const binding_set& overrides)
{
    // Drop every base binding of an action the override mentions...
    uint32_t kept = 0;
    for (uint32_t i = 0; i < base.count; ++i) {
        bool replaced = false;
        for (uint32_t j = 0; j < overrides.count && !replaced; ++j)
            replaced = same_action(base.bindings[i], overrides.bindings[j]);
        if (!replaced)
            base.bindings[kept++] = base.bindings[i];
    }
    base.count = kept;
    // ...then add the override's.
    for (uint32_t j = 0; j < overrides.count && base.count < MAX_BINDINGS; ++j)
        base.bindings[base.count++] = overrides.bindings[j];
    sort_bindings_by_context(base);
}

void sort_bindings_by_context(binding_set& set)
{
    std::stable_sort(set.bindings.begin(), set.bindings.begin() + set.count,
                     [](const binding& a, const binding& b) {
                         return a.context < b.context;
                     });
    uint32_t i = 0;
    for (uint32_t c = 0; c < INPUT_CONTEXT_COUNT; ++c) {
        set.context_begin[c] = static_cast<uint16_t>(i);
        while (i < set.count &&
               set.bindings[i].context == static_cast<input_context>(c))
            ++i;
    }
    set.context_begin[INPUT_CONTEXT_COUNT] = static_cast<uint16_t>(set.count);
}

bool load_bindings_file(const std::string& path, binding_set& out)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::fprintf(stderr, "bindings: cannot read '%s'\n", path.c_str());
        return false;
    }
    std::ostringstream text;
    text << file.rdbuf();
    return parse_bindings(text.str(), out);
}

}  // namespace lumi::input
