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
    // A list in a field (tile cells " ", path points ";"): the field becomes `text`. What differs is sent as element ops (a cell, a point)
    // so that two editors changing different elements keep both; a bigger or unclear difference is the whole field
    void setList(u32 id, const std::string& key, char separator, const std::string& text);
    void setParent(u32 id, u32 parent);                  // the line only: keep the world position by setting the transform too (App::reparent)
    void setFolder(u32 id, const std::string& folder);
    void setLayer(u32 id, const std::string& layer);
    void setOverride(u32 id, const std::string& name, bool on); // of an object from a prefab (Prefab.h)
    u32 create(Entity e, u32 before = 0);                // id 0: the next free id. Returns the id (0: not created)
    void remove(u32 id);                                 // one object; its children go to the top level
    void removeSubtree(u32 id);                          // the object and everything under it, children first
    void move(u32 id, u32 before);                       // in front of `before` (0: last)
    bool applyOpen(const Op& op) { return apply(op); }   // part of the open step (a drag): commit() closes it
    bool applyStep(const Op& op);                        // one op as a step of its own (scripts, tests). false: dropped
    void replace(const Scene& next);                     // the whole scene becomes `next`, as ops (undo goes back)
    void become(const Scene& next);                      // the same, only what differs: objects both have keep their place in the list

    // ---- Undo. Changes wait in a step until commit(); a brush stroke (painted file data the app swaps itself) is a step of its own
    void commit();
    void pushBrush(int index, const std::string& file); // file: the painted one, for the step's name
    bool canStep(bool back) const;
    // One step back (undo) or forward (redo). false: nothing to do. A brush step sets *brush and leaves the swap to the caller
    bool step(bool back, int* brush);
    bool hasPending() const { return !m_pending.empty(); }
    // The changes of the open step, for what follows from them before commit() (overrides of prefab instances)
    std::vector<Op> pendingOps() const;
    std::vector<Entity> pendingDeleted() const; // as they were
    // The steps of the History panel: "Cube: position 0 0 0 → 1 0 0", "+ Lamp", "- Tree (3)". The oldest first, stepsDone() of them applied
    std::vector<std::string> stepNames() const { return m_history.names(); }
    size_t stepsDone() const { return m_history.steps(true); }
    // The scene was replaced (opened, new, reloaded): the steps and the check start over
    void reset();

    // ---- Session (a co-edit session sits on these; see CoeditSession.h). Off by default
    // Every op applied here goes out through onLocalOp(cseq, op); remoteOp() takes what the server sends back, in the server's order:
    // the ops of mine it has not confirmed yet are taken off, the other one is applied, mine are put on again.
    void setSession(bool on);
    bool session() const { return m_session; }
    std::function<void(uint32_t cseq, const Op&)> onLocalOp;
    // Painted file data (brush strokes) are Asset ops: the app owns the files, so it applies them. apply: change the data; inv: fill the op that
    // takes the change back (without changing anything when apply is false). false: not valid for the data, or it changes nothing (when apply is false)
    std::function<bool(const Op& op, Op* inv, bool apply)> assetSink;
    std::function<void(const std::string&)> onConflict; // a line of mine was overwritten by another editor, or an undo skipped one of theirs
    void remoteOp(const Op& op, bool mine, uint32_t cseq, bool ok);
    size_t unconfirmed() const { return m_unconfirmed.size(); }
    std::vector<std::pair<uint32_t, Op>> unconfirmedWithNumbers() const { // for sending again after a reconnect
        std::vector<std::pair<uint32_t, Op>> ops;
        for (const Unconfirmed& u : m_unconfirmed) ops.emplace_back(u.cseq, u.change.fwd);
        return ops;
    }
    std::vector<Op> unconfirmedOps() const {
        std::vector<Op> ops;
        for (const Unconfirmed& u : m_unconfirmed) ops.push_back(u.change.fwd);
        return ops;
    }
    // ids for new objects: from the server's blocks in a session (the app sets it), else after the highest id of the scene
    std::function<u32()> allocateId;
    std::vector<u32> reserveIds(size_t count);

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
    struct Unconfirmed {
        uint32_t cseq;
        Change change;
        bool applied = true; // false while the scene does not take it (the entity is gone for now): a later server op may make it valid again, so it stays
    };
    struct Step {
        std::vector<Change> changes;
        int brush = -1;
    };
    bool applyAny(const Op& op, std::string* why = nullptr); // to the scene, or an Asset op to the files
    bool apply(const Op& fwd);                // applies, records with its inverse
    bool applyUnrecorded(const Op& op);       // undo and redo (sent in a session)
    void applyRaw(const Op& op);              // to the scene and the check only
    void sent(const Op& fwd, const Op& inv);  // a session sends it and waits for its number
    bool stillAsLeft(const Op& op) const;     // the scene is as `op` leaves it (nobody changed that line since)
    void rebase(const Op* remote, uint32_t dropCseq);
    bool inverse(const Op& fwd, Op& inv) const; // false: the op changes nothing
    void resyncCheck();
    std::string nameOf(const std::vector<Change>& step) const;

    Scene& m_scene;
    std::vector<Change> m_pending;
    mkkit::History<Step> m_history;
    bool m_check = false;
    bool m_checkReady = false;
    mkcontract::coedit::Doc m_checkDoc;
    std::vector<Op> m_checkOps;
    size_t m_mismatches = 0;
    size_t m_opsTotal = 0;
    bool m_session = false;
    uint32_t m_nextCseq = 1;
    std::vector<Unconfirmed> m_unconfirmed;
};

} // namespace mkrender::tool
