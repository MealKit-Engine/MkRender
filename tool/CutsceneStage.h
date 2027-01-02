#pragma once

// What a cutscene file (assets/cutscenes/<name>.cutscene) puts on its timeline besides the camera: events, sounds, voice lines, effects,
// subtitles, and the actors and objects it moves, animates, shows and hides. The format and the rules of the moment are the engine's
// (module-asset Cutscene.h, Stage.h). A change rewrites only the line it is about: comments and what isn't known here stay as they were.
#include "Anim.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkrender::tool {

struct StageItem { // one thing at one time: one line of the file
    enum class Kind { Event, Key, Anim, Face, Show, Hide, Sound, Voice, Effect, Subtitle } kind = Kind::Event;
    size_t line = 0;      // index into the file's lines
    f32 at = 0.0f;        // seconds
    f32 seconds = 0.0f;   // Sound, Voice, Effect: "for", 0 to their own end. Subtitle: how long
    std::string name;     // reaction, animation, shape key, sound event, effect, or the subtitle's text (a key of the strings, or itself)
    std::string object;   // Sound, Voice, Effect: "at". Subtitle: who speaks (one word)
    Vec3 position, turn;  // Key: world, degrees as the inspector shows them
    f32 scale = 1.0f;     // Key: times the object's own size
    bool once = false;    // Anim: stays on its last frame
    f32 blend = 0.2f;     // Anim: seconds to fade from the one before
    f32 weight = 1.0f;    // Face
};

struct StageTrack { // an "actor" or "object" line and the lines under it
    std::string name, model; // model: an actor's. Empty: an object of the scene
    size_t line = 0, last = 0; // its own line and the last one that belongs to it
    bool smooth = true;
    std::vector<StageItem> items; // by time
    bool actor() const { return !model.empty(); }
    bool has(StageItem::Kind kind) const;
};

struct StageFile {
    std::vector<StageItem> cues; // Event, Sound, Voice, Effect, Subtitle, by time
    std::vector<StageTrack> tracks; // as in the file
    bool hidePlayers = false;
    f32 length = 0.0f; // the "length" line, 0 without

    const StageTrack* find(std::string_view name) const;
    const StageItem* item(size_t line, const StageTrack** track = nullptr) const; // the one of that line, nullptr if it has none
    bool staged() const; // more than events: then the cutscene lasts until all of it is over
    f32 end(f32 camera) const; // seconds the cutscene lasts, with a camera move of that length
};
StageFile stageFile(std::string_view text);

// What is wrong with the lines themselves: number from 1, and what was expected there. The engine reports the same ones
struct StageProblem {
    int line = 0;
    std::string expected;
};
std::vector<StageProblem> stageProblems(std::string_view text);

// Changes. Each gives the whole new text, the old one if it can't be done. line: where the item or track is afterwards
bool stageItemOk(const StageItem& item); // the names are ones the file can hold
std::string stageSet(std::string_view text, const StageItem& item); // on its line
std::string stageAdd(std::string_view text, const std::string& track, const StageItem& item, size_t* line = nullptr); // track: "" for events and cues
std::string stageRemove(std::string_view text, size_t line);
std::string stageAddTrack(std::string_view text, const std::string& name, const std::string& model, size_t* line = nullptr);
std::string stageRemoveTrack(std::string_view text, const std::string& name); // and the sounds and effects at it stay, without a place
std::string stageSmooth(std::string_view text, const std::string& name, bool smooth);
std::string stageVersion2(std::string_view text); // for settings the first version doesn't have
// A name for a new actor: one word nobody has, from the model's file name
std::string stageActorName(const StageFile& file, std::string_view model);

// The moment, by the engine's rules (Stage.cpp)
struct StagePlace {
    Vec3 position, turn; // turn: of the nearest key, for editing
    Quat rotation;
    f32 scale = 1.0f;
};
bool stageVisible(const StageTrack& track, f32 seconds);
bool stagePlace(const StageTrack& track, f32 seconds, StagePlace& out); // false: no keys
bool stagePose(const StageTrack& track, const Skeleton& skeleton, const std::vector<AnimationClip>& clips, f32 seconds, std::vector<JointPose>& pose);
// Shape keys by name and weight that the track's face lines have reached then, over the model's rest weight
struct StageFace {
    std::string shape;
    f32 weight = 0.0f; // toward
    f32 share = 1.0f;  // how far: 0..1
};
std::vector<StageFace> stageFaces(const StageTrack& track, f32 seconds); // to apply in order

} // namespace mkrender::tool
