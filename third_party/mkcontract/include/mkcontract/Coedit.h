#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Co-edit ops (docs/CONTRACT.md "Co-edit ops"): a scene edit as a line of text, and the text model of a scene ("scene" format 5) the ops apply to.
// The ops say what the result is ("this line is now that value"), not what the user did, so applying the same ops in the same order
// always gives the same text. Standard library only: the editor's own scene types stay in the tools.
namespace mkcontract::coedit {

enum class OpType {
    Set,    // a line of an entity (id) or of the scene header (id 0): key "position", "field heightmap", "sun", "post exposure"; value = text after the key.
            // A "field" line that isn't there yet goes last, or with `before` = N (N >= 1) in front of the N-th field line: an undo of an Unset puts it back
    Unset,  // removes an optional line (parent, folder, model, a field, hdri...)
    Create, // a whole entity: id, value = its block text ("entity ... end"), before = the entity it comes in front of (0 = last)
    Delete, // removes an entity that has no children (they were moved or deleted before: an undo has to bring them back too)
    Move,   // an entity to the place in front of `before` (0 = last): the order is the hierarchy order of the file
    Elem,   // one element of a list in a "field" line (tile cells, path points): key = "field cells", before = the element's index (from 0),
            // how = "s ", "i;", "d;": set / insert before / delete, and the character the list is separated by. Two editors painting different
            // cells (or moving different points) keep both; the same element: the later one stays
    Asset,  // painted file data outside the scene text (terrain heightmap, splat map, scatter file): key = the file's path, how = one character:
            // h/s = a rectangle of heightmap/splat samples, a/e/c/r/x/t = scatter add / erase in a circle / clear / put back / remove at / cut the last n,
            // k = "check": the sender's hash of the file as it was before its first stroke (value "<h|s|t> <hex>"), so the others can tell they started from another file.
            // value = the data (the editor's format, see CONTRACT.md). The scene text doesn't change: the session server keeps the ops for newcomers
};

struct Op {
    OpType type = OpType::Set;
    uint32_t id = 0;
    std::string key;
    std::string value;
    uint32_t before = 0; // Create/Move: the entity it comes in front of; Set: see above; Elem: the index
    std::string how = {}; // Elem, Asset
    bool operator==(const Op&) const = default;
};

// A list in a field's text: elements divided by one separator character (" " for tile cells, ";" for path points). "" is an empty list
std::vector<std::string> splitList(std::string_view text, char separator);
std::string joinList(const std::vector<std::string>& items, char separator);
// An Elem op on a list text. false: the index is outside (set/delete: index < size, insert: index <= size) or `how` is bad
bool applyElem(std::string& text, std::string_view how, uint32_t index, std::string_view value);

// Text in one part of a line: backslash, newline, return and tab written \\ \n \r \t (also what the session messages use)
std::string escapeText(std::string_view s);
bool unescapeText(std::string_view s, std::string& out);

// One line (no newline). Tab separated: set|id|key|value[|before], unset|id|key, create|id|before|block, delete|id, move|id|before, elem|id|key|how|index|value.
// id 0 is written "env". Backslash, newline, return and tab inside a part are written \\ \n \r \t
std::string opText(const Op& op);
bool parseOp(std::string_view line, Op& out, std::string& error);
// Lines each ending in "\n"
std::string opsText(const std::vector<Op>& ops);
// Empty lines and "#" lines are skipped. false on the first bad line (error names it)
bool parseOps(std::string_view text, std::vector<Op>& out, std::string& error);

// A scene as lines: the header lines (environment) and the entities with their lines, in file order. Reads and writes the text the
// tools' scene writers produce, byte for byte (the writers' order of keys; "field" lines last in their order)
class Doc {
public:
    // false: not a scene file or an entity without its "end" (error names the line). Keys this format doesn't know are dropped, like the readers do
    bool parse(std::string_view sceneText, std::string& error);
    std::string text() const;

    // true: applied. false: dropped by a rule (why says which). Rules, the same everywhere so every copy converges:
    //   a Set/Unset/Move/Delete of an entity that isn't there is dropped; an entity's "id" never changes;
    //   a Set parent to an entity that isn't there, or to itself or a descendant, is dropped (parent 0 = Unset parent);
    //   a Create with an id that exists, or id 0, is dropped; its parent that isn't there is left out;
    //   a Delete of an entity that still has children is dropped; a Move in front of an entity that isn't there is dropped;
    //   a Set/Unset of a key the format doesn't know, or an Unset of a line every entity has (or hdriIntensity, hdriRotation), is dropped.
    //   hdriIntensity (1) and hdriRotation (0) always have a value and are written only while hdri is there
    bool apply(const Op& op, std::string* why = nullptr);

    bool has(uint32_t id) const { return indexOf(id) >= 0; }
    size_t entityCount() const { return m_entities.size(); }
    std::vector<uint32_t> ids() const; // in file order
    // Text after the key of one line, "" if the line isn't there. id 0: header
    std::string value(uint32_t id, const std::string& key) const;
    bool hasLine(uint32_t id, const std::string& key) const;
    // The entity as "entity ... end" lines (what a Create carries), "" if it isn't there
    std::string entityText(uint32_t id) const;
    // The entity in front of which `id` stands (0 = it is the last one, or isn't there): the `before` of a Create that brings it back
    uint32_t nextId(uint32_t id) const;

    // The first differences against another document: "entity 12 position: 1 2 3 | 1 2 4" lines (at most `limit`), empty when equal
    std::string difference(const Doc& other, size_t limit = 8) const;

private:
    struct Line {
        std::string key; // "position", "field a.b", "post exposure"
        std::string value;
    };
    struct Entity {
        uint32_t id = 0;
        std::vector<Line> lines;
    };
    int indexOf(uint32_t id) const;
    bool visible(const Line& l) const; // a header line that is written (hdriIntensity and hdriRotation only with hdri)
    static bool parseEntity(const std::vector<std::string>& lines, Entity& out);
    bool setLine(std::vector<Line>& lines, bool header, const std::string& key, const std::string& value, uint32_t before, std::string* why);

    unsigned m_version = 5;
    std::vector<Line> m_header;
    std::vector<Entity> m_entities;
};

} // namespace mkcontract::coedit
