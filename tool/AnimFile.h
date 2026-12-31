#pragma once

// The events of the engine's animation state files (assets/animation/<set>.anim, "@format anim 1"; module-asset AnimStates.h),
// read and changed for the Animation window. A change rewrites only the event's own line: everything else in the file stays as it was.
#include <string>
#include <string_view>
#include <vector>

namespace mkrender::tool {

struct AnimFileEvent {
    size_t line = 0;   // index into the file's lines
    float at = 0.0f;   // cycle fraction, 0..1
    std::string name;  // the feedback reaction it plays
};

struct AnimFileState {
    std::string name;
    std::vector<std::string> clips; // "clip x", or the clips of a blend
    std::vector<AnimFileEvent> events;
    size_t first = 0, last = 0;     // its "state" line and its last line that says something
    bool uses(std::string_view clip) const;
};

std::vector<AnimFileState> animStates(std::string_view text);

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

} // namespace mkrender::tool
