#include "ComposeFile.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace mkrender::tool {
namespace {

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

struct Line {
    std::string text; // as written, without '\n'
    size_t indent = 0;
    std::string word, rest; // trimmed; empty word for blank and comment lines
    bool comment = false;
};

std::string trim(const std::string& s) {
    const size_t from = s.find_first_not_of(" \t\r");
    return from == std::string::npos ? std::string() : s.substr(from, s.find_last_not_of(" \t\r") - from + 1);
}

Line parseLine(std::string text) {
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF) text.erase(0, 3); // BOM
    Line line;
    line.text = text;
    line.indent = text.find_first_not_of(" \t");
    const std::string t = trim(text);
    line.comment = !t.empty() && t[0] == '#';
    if (t.empty() || line.comment || t[0] == '@') return line;
    const size_t space = t.find_first_of(" \t");
    line.word = t.substr(0, space);
    line.rest = space == std::string::npos ? std::string() : trim(t.substr(space));
    return line;
}

std::vector<Line> split(const std::string& text) {
    std::vector<Line> lines;
    std::istringstream in(text);
    for (std::string s; std::getline(in, s);) {
        if (!s.empty() && s.back() == '\r') s.pop_back();
        lines.push_back(parseLine(s));
    }
    return lines;
}

std::string join(const std::vector<Line>& lines) {
    std::string out;
    for (const Line& line : lines) (out += line.text) += '\n';
    return out;
}

// Where a kind or one of its uses is: [first, end) line numbers; first == npos if not there. end is after the block's last
// content line, so comments and blank lines before the next block stay outside.
struct Range {
    size_t first = std::string::npos, end = std::string::npos;
    explicit operator bool() const { return first != std::string::npos; }
};

Range block(const std::vector<Line>& lines, const std::string& word, const std::string& rest) {
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].indent != 0 || lines[i].word != word || lines[i].rest != rest) continue;
        Range r{i, i + 1};
        for (size_t j = i + 1; j < lines.size(); ++j) {
            if (lines[j].word.empty()) continue;
            if (lines[j].indent == 0) break;
            r.end = j + 1;
        }
        return r;
    }
    return {};
}

Range use(const std::vector<Line>& lines, const std::string& kind, const std::string& system) {
    const Range k = block(lines, "kind", kind);
    if (!k) return {};
    for (size_t i = k.first + 1; i < k.end; ++i) {
        if (lines[i].word != "use" || lines[i].rest != system) continue;
        Range r{i, i + 1};
        for (size_t j = i + 1; j < k.end; ++j) {
            if (lines[j].word.empty()) continue;
            if (lines[j].indent <= lines[i].indent) break;
            r.end = j + 1;
        }
        return r;
    }
    return {};
}

void insert(std::vector<Line>& lines, size_t at, const std::string& text) {
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), parseLine(text));
}

void erase(std::vector<Line>& lines, size_t first, size_t end) {
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(first), lines.begin() + static_cast<std::ptrdiff_t>(end));
}

} // namespace

std::vector<ComposeKind> composeKinds(const std::string& text) {
    std::vector<ComposeKind> kinds;
    bool inKind = false;
    size_t useIndent = 0;
    for (const Line& line : split(text)) {
        if (line.word.empty()) continue;
        if (line.indent == 0) {
            inKind = line.word == "kind" && !line.rest.empty();
            useIndent = 0;
            if (inKind) kinds.push_back({line.rest, {}});
        } else if (inKind) {
            std::vector<ComposeUse>& uses = kinds.back().uses;
            if (!uses.empty() && line.indent > useIndent) {
                uses.back().settings.emplace_back(line.word, line.rest);
            } else if (line.word == "use" && !line.rest.empty()) {
                useIndent = line.indent;
                uses.push_back({line.rest, {}});
            }
        }
    }
    return kinds;
}

std::vector<std::string> composeOrder(const std::string& text) {
    std::vector<std::string> order;
    const std::vector<Line> lines = split(text);
    if (const Range r = block(lines, "order", ""))
        for (size_t i = r.first + 1; i < r.end; ++i)
            if (!lines[i].word.empty()) order.push_back(lines[i].word);
    return order;
}

std::string composeAdd(const std::string& text, const std::string& kind, const std::string& system, bool ordered) {
    std::vector<Line> lines = split(text);
    const Range k = block(lines, "kind", kind);
    if (!k || use(lines, kind, system)) return text;
    insert(lines, k.end, "  use " + system);
    if (!ordered) return join(lines);
    Range order = block(lines, "order", "");
    if (!order) {
        lines.push_back(parseLine(""));
        lines.push_back(parseLine("order"));
        order = {lines.size() - 1, lines.size()};
    }
    size_t at = order.end;
    for (size_t i = order.first + 1; i < order.end; ++i) {
        if (lines[i].word == system) return join(lines);
        if (lines[i].word == "flow") at = std::min(at, i); // so the rows see its events in the same tick
    }
    insert(lines, at, "  " + system);
    return join(lines);
}

std::string composeRemove(const std::string& text, const std::string& kind, const std::string& system) {
    std::vector<Line> lines = split(text);
    Range r = use(lines, kind, system);
    if (!r) return text;
    while (r.first > 0 && lines[r.first - 1].comment && lines[r.first - 1].indent > 0) --r.first;
    erase(lines, r.first, r.end);
    for (const ComposeKind& k : composeKinds(join(lines)))
        for (const ComposeUse& u : k.uses)
            if (u.system == system) return join(lines);
    if (const Range order = block(lines, "order", ""))
        for (size_t i = order.first + 1; i < order.end; ++i)
            if (lines[i].word == system) {
                erase(lines, i, i + 1);
                break;
            }
    return join(lines);
}

std::string composeSet(const std::string& text, const std::string& kind, const std::string& system, const std::string& field,
                       const std::string* value) {
    std::vector<Line> lines = split(text);
    const Range r = use(lines, kind, system);
    if (!r) return text;
    const std::string indent(lines[r.first].indent + 2, ' ');
    for (size_t i = r.first + 1; i < r.end; ++i) {
        if (lines[i].word != field) continue;
        if (value) lines[i] = parseLine(indent + field + " " + *value);
        else erase(lines, i, i + 1);
        return join(lines);
    }
    if (value) insert(lines, r.end, indent + field + " " + *value);
    return join(lines);
}

bool systemFitsKind(const SystemInfo& system, const std::string& kind) {
    if (kind == "Match") return system.match || system.view;
    if (!system.component || system.match || system.view) return false;
    return system.kinds.empty() || std::find(system.kinds.begin(), system.kinds.end(), kind) != system.kinds.end();
}

bool loadSystems(const std::string& path, std::vector<SystemInfo>& out, std::string& error) {
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    std::vector<SystemInfo> list;
    bool formatOk = false;
    for (std::string s; std::getline(in, s);) {
        const Line line = parseLine(s);
        const std::string t = trim(line.text);
        if (t.rfind("@format ", 0) == 0) {
            formatOk = trim(t.substr(8)).rfind("systems", 0) == 0;
            continue;
        }
        if (line.word.empty()) continue;
        if (line.word == "system") {
            list.emplace_back().name = line.rest;
            continue;
        }
        if (list.empty()) continue;
        SystemInfo& info = list.back();
        KindField* f = info.fields.empty() ? nullptr : &info.fields.back();
        if (line.word == "component") {
            info.component = true;
        } else if (line.word == "match") {
            info.match = true;
        } else if (line.word == "view") {
            info.view = true;
        } else if (line.word == "kind") {
            info.kinds.push_back(line.rest);
        } else if (line.word == "event") {
            info.events.push_back(line.rest);
        } else if (line.word == "action") {
            info.actions.push_back(line.rest);
        } else if (line.word == "input") {
            info.inputs.push_back(line.rest);
        } else if (line.word == "output") {
            info.outputs.push_back(line.rest);
        } else if (line.word == "field") {
            KindField& nf = info.fields.emplace_back();
            nf.path = nf.label = line.rest;
            nf.type = "text";
        } else if (!f) {
            continue;
        } else if (line.word == "label") {
            const size_t bar = line.rest.find('|');
            f->label = line.rest.substr(0, bar);
            if (bar != std::string::npos) f->hint = line.rest.substr(bar + 1);
        } else if (line.word == "type") {
            f->type = line.rest;
        } else if (line.word == "default") {
            f->value = line.rest;
        } else if (line.word == "enum") {
            std::istringstream words(line.rest);
            for (std::string w; words >> w;) f->enumNames.push_back(w);
        } else if (line.word == "flags") {
            f->view = line.rest.find("view") != std::string::npos;
            f->readOnly = line.rest.find("readonly") != std::string::npos;
        }
    }
    if (!formatOk) {
        error = path + ": not a systems file";
        return false;
    }
    out = std::move(list);
    return true;
}

std::set<std::string> flowSources(const std::string& tableText) {
    std::set<std::string> out;
    for (const Line& line : split(tableText))
        if (line.word == "from" && !line.rest.empty()) out.insert(line.rest);
    return out;
}

} // namespace mkrender::tool
