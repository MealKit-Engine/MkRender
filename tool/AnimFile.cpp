#include "AnimFile.h"

#include <algorithm>
#include <charconv>
#include <cstdio>

namespace mkrender::tool {

namespace {

// Lines with their line ends, so what is put back together is the file
std::vector<std::string> split(std::string_view text) {
    std::vector<std::string> lines;
    for (size_t from = 0; from < text.size();) {
        const size_t end = text.find('\n', from);
        const size_t next = end == std::string_view::npos ? text.size() : end + 1;
        lines.emplace_back(text.substr(from, next - from));
        from = next;
    }
    return lines;
}

std::string join(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) text += line;
    return text;
}

std::vector<std::string_view> words(std::string_view line) {
    std::vector<std::string_view> out;
    for (size_t i = 0; i < line.size();) {
        const size_t from = line.find_first_not_of(" \t\r\n", i);
        if (from == std::string_view::npos || line[from] == '#') break;
        const size_t end = std::min(line.find_first_of(" \t\r\n", from), line.size());
        out.push_back(line.substr(from, end - from));
        i = end;
    }
    return out;
}

std::string lineEnd(const std::string& line) {
    if (line.ends_with("\r\n")) return "\r\n";
    return line.ends_with("\n") ? "\n" : "";
}

std::string indentOf(const std::string& line) { return line.substr(0, line.find_first_not_of(" \t")); }

std::string eventLine(const std::string& indent, float at, const std::string& name, float most) {
    char number[32];
    std::snprintf(number, sizeof(number), "%.3f", static_cast<double>(std::clamp(at, 0.0f, most)));
    std::string value = number;
    while (value.ends_with('0')) value.pop_back();
    if (value.ends_with('.')) value.pop_back();
    return indent + "event " + value + " " + name;
}

} // namespace

bool AnimFileState::uses(std::string_view clip) const { return std::find(clips.begin(), clips.end(), clip) != clips.end(); }

bool animEventName(std::string_view name) { return !name.empty() && name.find_first_of(" \t\r\n#") == std::string_view::npos; }

std::vector<AnimFileState> animStates(std::string_view text) {
    std::vector<AnimFileState> states;
    const std::vector<std::string> lines = split(text);
    size_t blendIndent = std::string::npos; // inside a "blend" line's points
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string_view> w = words(lines[i]);
        if (w.empty()) continue;
        if (w[0] == "state" && w.size() > 1) {
            states.push_back({std::string(w[1]), {}, {}, i, i});
            blendIndent = std::string::npos;
            continue;
        }
        if (states.empty()) continue;
        AnimFileState& s = states.back();
        s.last = i;
        const size_t indent = indentOf(lines[i]).size();
        if (blendIndent != std::string::npos && indent > blendIndent) {
            s.clips.emplace_back(w[0]);
            continue;
        }
        blendIndent = std::string::npos;
        if (w[0] == "clip" && w.size() > 1) s.clips.emplace_back(w[1]);
        else if (w[0] == "blend") blendIndent = indent;
        else if (w[0] == "event" && w.size() > 2) {
            float at = 0.0f;
            if (std::from_chars(w[1].data(), w[1].data() + w[1].size(), at).ec == std::errc()) s.events.push_back({i, at, std::string(w[2])});
        }
    }
    return states;
}

std::string animAddEvent(std::string_view text, size_t state, float at, const std::string& name, float most) {
    const std::vector<AnimFileState> states = animStates(text);
    if (state >= states.size() || !animEventName(name)) return std::string(text);
    const AnimFileState& s = states[state];
    std::vector<std::string> lines = split(text);
    // After the state's last event, else before its first transition, else at its end
    size_t after = s.events.empty() ? s.last : s.events.back().line;
    if (s.events.empty())
        for (size_t i = s.first + 1; i <= s.last; ++i) {
            const std::vector<std::string_view> w = words(lines[i]);
            if (!w.empty() && w[0] == "->") {
                after = i - 1;
                break;
            }
        }
    std::string indent = indentOf(lines[s.first]) + "  ";
    for (size_t i = s.first + 1; i <= s.last; ++i)
        if (!words(lines[i]).empty()) {
            indent = indentOf(lines[i]); // as the state's own first line
            break;
        }
    std::string end = lineEnd(lines[s.first]);
    if (end.empty()) end = "\n";
    if (lineEnd(lines[after]).empty()) lines[after] += end;
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(after) + 1, eventLine(indent, at, name, most) + end);
    return join(lines);
}

std::string animSetEvent(std::string_view text, size_t state, size_t event, float at, const std::string& name, float most) {
    const std::vector<AnimFileState> states = animStates(text);
    if (state >= states.size() || event >= states[state].events.size() || !animEventName(name)) return std::string(text);
    std::vector<std::string> lines = split(text);
    std::string& line = lines[states[state].events[event].line];
    const size_t comment = line.find('#');
    const std::string kept = comment == std::string::npos ? std::string() : " " + line.substr(comment, line.find_last_not_of("\r\n") + 1 - comment);
    line = eventLine(indentOf(line), at, name, most) + kept + lineEnd(line);
    return join(lines);
}

std::string animRemoveEvent(std::string_view text, size_t state, size_t event) {
    const std::vector<AnimFileState> states = animStates(text);
    if (state >= states.size() || event >= states[state].events.size()) return std::string(text);
    std::vector<std::string> lines = split(text);
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(states[state].events[event].line));
    return join(lines);
}

// ---------------------------------------------------------------- Cutscene files

namespace {

// Read as the one state of a state file, so the events are found and changed the same way
std::string asState(std::string_view text) { return (text.find("\r\n") != std::string_view::npos ? "state cutscene\r\n" : "state cutscene\n") + std::string(text); }
std::string asFile(const std::string& state) { return state.substr(state.find('\n') + 1); }
constexpr float kLongest = 36000.0f; // seconds

} // namespace

AnimFileState cutsceneFile(std::string_view text) {
    AnimFileState file = animStates(asState(text)).front();
    file.name.clear();
    for (AnimFileEvent& e : file.events) --e.line;
    return file;
}

std::string cutsceneValue(std::string_view text, std::string_view key) {
    for (const std::string& line : split(text))
        if (const std::vector<std::string_view> w = words(line); w.size() > 1 && w[0] == key) return std::string(w[1]);
    return {};
}

std::string cutsceneSet(std::string_view text, std::string_view key, const std::string& value) {
    std::vector<std::string> lines = split(text);
    size_t after = 0;
    bool found = false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string_view> w = words(lines[i]);
        if (w.empty()) continue;
        if (w[0] == key) {
            lines[i] = std::string(key) + " " + value + lineEnd(lines[i]);
            return join(lines);
        }
        if (w[0] != "event") after = i, found = true; // a new setting goes with the others, before the events
    }
    const std::string end = text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
    if (found && lineEnd(lines[after]).empty()) lines[after] += end;
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(found ? after + 1 : lines.size()), std::string(key) + " " + value + end);
    return join(lines);
}

std::string cutsceneAddEvent(std::string_view text, float at, const std::string& name) { return asFile(animAddEvent(asState(text), 0, at, name, kLongest)); }

std::string cutsceneSetEvent(std::string_view text, size_t event, float at, const std::string& name) {
    return asFile(animSetEvent(asState(text), 0, event, at, name, kLongest));
}

std::string cutsceneRemoveEvent(std::string_view text, size_t event) { return asFile(animRemoveEvent(asState(text), 0, event)); }

} // namespace mkrender::tool
