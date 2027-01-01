#pragma once

// The events of the engine's animation state files (assets/animation/<set>.anim, "@format anim 1"; module-asset AnimStates.h),
// read and changed for the Animation window. A change rewrites only the event's own line: everything else in the file stays as it was.
#include "Anim.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkrender::tool {

struct AnimFileEvent {
    size_t line = 0;   // index into the file's lines
    float at = 0.0f;   // cycle fraction, 0..1
    std::string name;  // the feedback reaction it plays
};

struct AnimFilePoint { // a "<clip> <x> [y]" line under "blend", or "clip <name>"
    std::string clip;
    float at = 0.0f, at2 = 0.0f;
};

struct AnimFileTransition {
    std::string target, when; // when: the rest of the line as written ("if speed > 0.6", "on push")
};

struct AnimFileState {
    std::string name;
    std::vector<std::string> clips; // "clip x", or the clips of a blend
    std::vector<AnimFileEvent> events;
    size_t first = 0, last = 0;     // its "state" line and its last line that says something
    std::vector<AnimFilePoint> points; // as the engine reads them: 1D blends sorted by their value
    std::string blendParam, blendParam2; // blendParam2 set: a 2D blend space
    std::string rootMotion;
    bool rootSimY = false, loop = true;
    float speed = 1.0f, blendIn = 0.15f;
    std::vector<AnimFileTransition> transitions;
    int layer = -1;     // index into the file's layers, -1 = the states before the first layer
    bool empty = false; // of a layer: shows what is under it
    bool uses(std::string_view clip) const;
};

struct AnimFileLayer { // a "layer <name>" line and its settings; its states name it
    std::string name;
    std::vector<std::pair<std::string, float>> mask; // joint, weight of it and what is under it
    bool additive = false;
    std::string additiveFrom, weightParam;
    float weight = 1.0f;
};
std::vector<AnimFileState> animStates(std::string_view text, std::vector<AnimFileLayer>* layers = nullptr); // every state, the layers' too

// The state preview: blends, plays and fades as the engine does (AnimStates.cpp weightsOf, updateAnim, animPose; view side only)
struct AnimWeight {
    size_t point = 0;
    float weight = 0.0f;
};
// 1D: the two points around x. 2D: inverse squared distance, exactly one point when on it
std::vector<AnimWeight> animBlendWeights(const AnimFileState& state, float x, float y);

// Events of a state that plays, at a place of its cycle
struct AnimEventsAt {
    const std::vector<AnimFileEvent>* events = nullptr;
    float phase = 0.0f;
    bool loop = true;
};
// Whether what starts with event `on` and ends with `off` is on then (the engine's asset/Attached.h effectOn, from the events' places alone: a loop is taken
// to have run before). on "": always. off "": to the end of the state
bool animEventOn(const std::vector<AnimEventsAt>& states, std::string_view on, std::string_view off);

struct AnimPreview {
    size_t state = 0, from = 0; // indices into the file's states
    float phase = 0.0f, fromPhase = 0.0f; // cycles
    float x = 0.0f, y = 0.0f, fromX = 0.0f, fromY = 0.0f; // blend parameter values
    float fade = 1.0f, fadeSeconds = 0.0f; // 0..1 from `from` to `state`
    // Switches as a transition would: the old state fades out over the new one's blendIn
    void go(const std::vector<AnimFileState>& states, size_t to);
    // Back by some seconds, without a fade. False: before the state began
    bool rewind(const std::vector<AnimFileState>& states, const std::vector<AnimationClip>& clips, float seconds);
    // One update with the parameter values (a name that is not in them is 0)
    void advance(const std::vector<AnimFileState>& states, const std::vector<AnimationClip>& clips, const std::map<std::string, float>& params, float dt);
    void pose(const std::vector<AnimFileState>& states, const Skeleton& skeleton, const std::vector<AnimationClip>& clips, std::vector<JointPose>& out) const;
    // Plays as one of the file's layers (state and from are states of it): puts its pose on top of out
    void poseLayer(const std::vector<AnimFileState>& states, const AnimFileLayer& layer, float weight, const Skeleton& skeleton,
                   const std::vector<AnimationClip>& clips, std::vector<JointPose>& out) const;
};

// Each returns the whole new text. state: index into animStates(text), event: index into its events. Names are one word
std::string animAddEvent(std::string_view text, size_t state, float at, const std::string& name, float most = 1.0f);
std::string animSetEvent(std::string_view text, size_t state, size_t event, float at, const std::string& name, float most = 1.0f);
std::string animRemoveEvent(std::string_view text, size_t state, size_t event);
bool animEventName(std::string_view name); // one word, no '#'

// A cutscene file (assets/cutscenes/<name>.cutscene, "@format cutscene 1"; module-asset Cutscene.h): one setting or event per line.
// Its events are in seconds. The same rule: only the changed line is rewritten
AnimFileState cutsceneFile(std::string_view text);                                  // its events; no name, no clips
std::string cutsceneValue(std::string_view text, std::string_view key);             // "" if the file doesn't say
std::string cutsceneSet(std::string_view text, std::string_view key, const std::string& value);
std::string cutsceneAddEvent(std::string_view text, float at, const std::string& name);
std::string cutsceneSetEvent(std::string_view text, size_t event, float at, const std::string& name);
std::string cutsceneRemoveEvent(std::string_view text, size_t event);
// A new cutscene file's text. file: the camera's glTF relative to assets, clip: "" for the first
std::string cutsceneNew(const std::string& file, const std::string& clip);

} // namespace mkrender::tool
