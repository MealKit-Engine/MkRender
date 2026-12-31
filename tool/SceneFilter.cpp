#include "SceneFilter.h"

#include <algorithm>
#include <sstream>

namespace mkrender::tool {
namespace {

std::string lowered(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool contains(const std::string& text, const std::string& part) { return lowered(text).find(part) != std::string::npos; }

} // namespace

SceneFilter parseSceneFilter(const std::string& typed) {
    SceneFilter f;
    std::istringstream in(lowered(typed));
    for (std::string word; in >> word;) {
        const size_t colon = word.find(':');
        const std::string prefix = colon == std::string::npos ? std::string() : word.substr(0, colon);
        const std::string value = colon == std::string::npos ? std::string() : word.substr(colon + 1);
        if (prefix == "t" || prefix == "is" || prefix == "has") {
            if (value.empty()) continue; // still being typed
            if (prefix == "t") f.kinds.push_back(value);
            else if (word == "is:hidden") f.hidden = true;
            else if (word == "is:locked") f.locked = true;
            else if (word == "is:favorite") f.favorite = true;
            else if (word == "has:problem") f.problem = true;
            else f.unknown = word;
        } else {
            f.text += (f.text.empty() ? "" : " ") + word; // names have colons and spaces too
        }
    }
    return f;
}

bool SceneFilter::matches(const Object& o) const {
    if (!unknown.empty() || (hidden && !o.hidden) || (locked && !o.locked) || (problem && !o.problem) || (favorite && !o.favorite)) return false;
    for (const std::string& k : kinds)
        if (!contains(o.kind, k) && !contains(o.label, k)) return false;
    return text.empty() || contains(o.name, text) || contains(o.kind, text);
}

void SelectionHistory::clear() {
    m_entries.clear();
    m_at = -1;
}

void SelectionHistory::record(const std::vector<u32>& selection) {
    if (selection.empty() || (m_at >= 0 && m_entries[static_cast<size_t>(m_at)] == selection)) return;
    m_entries.resize(static_cast<size_t>(m_at + 1)); // a new selection ends the way forward
    m_entries.push_back(selection);
    if (m_entries.size() > kMax) m_entries.erase(m_entries.begin());
    m_at = static_cast<int>(m_entries.size()) - 1;
}

} // namespace mkrender::tool
