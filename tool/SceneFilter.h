// The hierarchy's search words and the selection history, without a window (tests/SceneFilterTest.cpp).
#pragma once
#include "mkrender/Math.h"

#include <string>
#include <vector>

namespace mkrender::tool {

// "lamp t:light is:hidden": the free text is looked for in the name and the kind, every word after a prefix must hold too.
//   t:<text>     the kind, or its label, contains the text
//   is:hidden    is:locked    is:favorite
//   has:problem  an object with a "!" badge
// A word with an unknown prefix or value ("is:big") matches nothing and is named in unknown
struct SceneFilter {
    std::string text; // lower case, like the kinds
    std::vector<std::string> kinds;
    bool hidden = false, locked = false, problem = false, favorite = false;
    std::string unknown;

    struct Object {
        std::string name, kind, label; // as written; label: the kind's name in the editor's language, may be empty
        bool hidden = false, locked = false, problem = false, favorite = false;
    };
    bool empty() const { return text.empty() && kinds.empty() && !hidden && !locked && !problem && !favorite && unknown.empty(); }
    bool matches(const Object& o) const;
};
SceneFilter parseSceneFilter(const std::string& typed);

// The selections made in a scene, for Back and Forward. The app hands over the selection each frame; a changed one is a new entry
class SelectionHistory {
public:
    void clear();
    void record(const std::vector<u32>& selection); // an empty selection isn't one to go back to
    // Steps to the entry before (-1) or after (+1) whose objects still exist and differ from now; false: none
    template <class Exists>
    bool step(int direction, const std::vector<u32>& now, Exists&& exists, std::vector<u32>& out) {
        for (int i = m_at + (direction < 0 && now.empty() ? 0 : direction); i >= 0 && i < static_cast<int>(m_entries.size()); i += direction) {
            out.clear();
            for (const u32 id : m_entries[static_cast<size_t>(i)])
                if (exists(id)) out.push_back(id);
            if (out.empty() || out == now) continue;
            m_at = i;
            m_entries[static_cast<size_t>(i)] = out;
            return true;
        }
        return false;
    }

private:
    static constexpr size_t kMax = 100;
    std::vector<std::vector<u32>> m_entries;
    int m_at = -1;
};

} // namespace mkrender::tool
