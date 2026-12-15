#pragma once

#include "SceneFile.h"

#include <mkcontract/Coedit.h>
#include <mkkit/UndoStack.h>

#include <functional>
#include <string>
#include <vector>

// The one way the editor changes a scene (docs: notes/REALTIME_COEDIT_DESIGN, "edit API"). Every change is a co-edit op
// (MealKit-Contract "Co-edit ops": set / unset / create / delete / move) that is applied to the scene and recorded with its inverse:
//   - undo and redo replay the recorded ops (a step is what was recorded between two commit() calls: one drag, one typed value);
//   - a session (later) sends the same ops to the other editors;
//   - the check (setCheck) replays the recorded ops on the scene text of the last check and compares the result with the scene,
//     so a change made past this API shows up as a mismatch naming the object and line.
// Widgets don't edit the scene: they edit a copy (Entity / Environment) and call update(before, after) with the copy they started from,
// which turns the lines that differ into ops. Lines changed by someone else in the meantime stay as they are.
namespace mkrender::tool {

using Op = mkcontract::coedit::Op;
using OpType = mkcontract::coedit::OpType;

class SceneEdit {
public:
    explicit SceneEdit(Scene& scene, size_t undoSteps = 200) : m_scene(scene), m_history(undoSteps) {}

    // ---- Changes (each applies to the scene and records ops; a change that changes nothing records nothing)
    void update(const Entity& before, const Entity& after);
    void update(const Environment& before, const Environment& after);
    void setField(u32 id, const std::string& key, const std::string& value);
    void removeField(u32 id, const std::string& key);
    void setTransform(u32 id, const Transform& local);  // position, rotation and scale relative to the parent
    void setParent(u32 id, u32 parent);                  // the line only: keep the world position by setting the transform too (App::reparent)
    void setFolder(u32 id, const std::string& folder);
    u32 create(Entity e, u32 before = 0);                // id 0: the next free id. Returns the id (0: not created)
    void remove(u32 id);                                 // one object; its children go to the top level
    void removeSubtree(u32 id);                          // the object and everything under it, children first
    void move(u32 id, u32 before);                       // in front of `before` (0: last)
    void replace(const Scene& next);                     // the whole scene becomes `next`, as ops (undo goes back)

    // ---- Undo. Changes wait in a step until commit(); a brush stroke (painted file data the app swaps itself) is a step of its own
    void commit();
    void pushBrush(int index);
    bool canStep(bool back) const;
    // One step back (undo) or forward (redo). false: nothing to do. A brush step sets *brush and leaves the swap to the caller
    bool step(bool back, int* brush);
    bool hasPending() const { return !m_pending.empty(); }
    // The scene was replaced (opened, new, reloaded): the steps and the check start over
    void reset();

    // ---- Check: "scene text of the last check + the ops recorded since == the scene now". Off in release builds unless asked
    void setCheck(bool on);
    bool checking() const { return m_check; }
    // Compares now; on a mismatch calls the report with what differs, then trusts the scene again. Returns the mismatches so far
    size_t verify();
    size_t mismatches() const { return m_mismatches; }
    size_t opsRecorded() const { return m_opsTotal; }
    std::function<void(const std::string&)> report;

    // ---- Applying ops to a scene (what undo and a session do). false: a rule dropped the op (the same rules as mkcontract::coedit::Doc)
    static bool applyOp(Scene& scene, const Op& op, std::string* why = nullptr);

private:
    struct Change {
        Op fwd, inv;
    };
    struct Step {
        std::vector<Change> changes;
        int brush = -1;
    };
    bool apply(const Op& fwd);                // applies, records with its inverse
    bool applyUnrecorded(const Op& op);       // undo and redo
    bool inverse(const Op& fwd, Op& inv) const; // false: the op changes nothing
    void resyncCheck();

    Scene& m_scene;
    std::vector<Change> m_pending;
    mkkit::History<Step> m_history;
    bool m_check = false;
    bool m_checkReady = false;
    mkcontract::coedit::Doc m_checkDoc;
    std::vector<Op> m_checkOps;
    size_t m_mismatches = 0;
    size_t m_opsTotal = 0;
};

} // namespace mkrender::tool
