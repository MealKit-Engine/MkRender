#include "AnimFile.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>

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

// As the engine's text::parseNumber
bool number(std::string_view s, float& out) {
    const std::string text(s);
    char* end = nullptr;
    out = std::strtof(text.c_str(), &end);
    return !text.empty() && end == text.c_str() + text.size();
}

size_t engineIndent(const std::string& line) { // a tab counts as 4
    size_t indent = 0;
    for (size_t i = 0; i < line.size() && (line[i] == ' ' || line[i] == '\t'); ++i) indent += line[i] == '\t' ? 4 : 1;
    return indent;
}

// The line's words as the engine splits them: a '#' only starts a comment at the start of a line
std::vector<std::string_view> allWords(std::string_view line) {
    std::vector<std::string_view> out;
    for (size_t i = 0; i < line.size();) {
        const size_t from = line.find_first_not_of(" \t\r\n", i);
        if (from == std::string_view::npos) break;
        const size_t end = std::min(line.find_first_of(" \t\r\n", from), line.size());
        out.push_back(line.substr(from, end - from));
        i = end;
    }
    if (!out.empty() && out[0].starts_with('#')) out.clear();
    return out;
}

// What a state's line says about how it plays. Lines the engine reports and leaves out are left out here too
void readPlayLine(AnimFileState& s, const std::vector<std::string_view>& w) {
    const std::string_view key = w[0];
    float value = 0.0f;
    if (key == "clip" && w.size() == 2) s.points.assign(1, {std::string(w[1]), 0.0f, 0.0f});
    else if (key == "empty" && w.size() == 1) s.empty = s.layer >= 0;
    else if (key == "blend" && (w.size() == 2 || w.size() == 3)) {
        s.points.clear();
        s.blendParam = std::string(w[1]);
        s.blendParam2 = w.size() == 3 ? std::string(w[2]) : std::string();
    } else if (key == "loop" && w.size() == 2 && (w[1] == "true" || w[1] == "false")) s.loop = w[1] == "true";
    else if (key == "speed" && w.size() == 2 && number(w[1], value)) s.speed = value;
    else if (key == "blendIn" && w.size() == 2 && number(w[1], value)) s.blendIn = std::max(0.0f, value);
    else if (key == "rootMotion" && (w.size() == 2 || (w.size() == 3 && w[2] == "sim") || (w.size() == 4 && w[2] == "sim" && w[3] == "y"))) {
        s.rootMotion = std::string(w[1]);
        s.rootSimY = w.size() == 4;
    } else if (key == "->" && w.size() >= 4 && (w[2] == "if" || w[2] == "on")) {
        std::string when(w[2]);
        for (size_t i = 3; i < w.size(); ++i) when += " " + std::string(w[i]);
        s.transitions.push_back({std::string(w[1]), when});
    }
}

void readLayerLine(AnimFileLayer& l, const std::vector<std::string_view>& w) {
    float value = 1.0f;
    if (w[0] == "mask" && (w.size() == 2 || (w.size() == 3 && number(w[2], value) && value >= 0.0f && value <= 1.0f))) l.mask.emplace_back(std::string(w[1]), value);
    else if (w[0] == "additive" && w.size() <= 2) {
        l.additive = true;
        l.additiveFrom = w.size() == 2 ? std::string(w[1]) : std::string();
    } else if (w[0] == "weight" && w.size() == 2) {
        if (!number(w[1], value)) l.weightParam = std::string(w[1]);
        else if (value >= 0.0f && value <= 1.0f) l.weight = value, l.weightParam.clear();
    }
}

} // namespace

bool AnimFileState::uses(std::string_view clip) const { return std::find(clips.begin(), clips.end(), clip) != clips.end(); }

bool animEventName(std::string_view name) { return !name.empty() && name.find_first_of(" \t\r\n#") == std::string_view::npos; }

std::vector<AnimFileState> animStates(std::string_view text, std::vector<AnimFileLayer>* layersOut) {
    std::vector<AnimFileState> states;
    std::vector<AnimFileLayer> layers;
    bool layerHead = false; // after a "layer" line, before its first state
    const std::vector<std::string> lines = split(text);
    size_t blendIndent = std::string::npos; // inside a "blend" line's points
    size_t pointIndent = std::string::npos; // the same as the engine counts it
    const auto sortPoints = [&] { // a 1D blend's points, once they are all read
        if (pointIndent != std::string::npos && !states.empty() && states.back().blendParam2.empty())
            std::stable_sort(states.back().points.begin(), states.back().points.end(), [](const AnimFilePoint& a, const AnimFilePoint& b) { return a.at < b.at; });
        pointIndent = std::string::npos;
    };
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string_view> w = words(lines[i]);
        if (w.empty()) continue;
        if (w[0] == "layer" && w.size() > 1 && engineIndent(lines[i]) == 0) {
            sortPoints();
            layers.push_back({std::string(w[1]), {}, false, {}, {}, 1.0f});
            layerHead = true;
            continue;
        }
        if (layerHead && w[0] != "state") {
            readLayerLine(layers.back(), allWords(lines[i]));
            continue;
        }
        if (w[0] == "state" && w.size() > 1) {
            sortPoints();
            layerHead = false;
            states.push_back({std::string(w[1]), {}, {}, i, i});
            states.back().layer = static_cast<int>(layers.size()) - 1;
            blendIndent = std::string::npos;
            continue;
        }
        if (states.empty()) continue;
        AnimFileState& s = states.back();
        s.last = i;
        const std::vector<std::string_view> all = allWords(lines[i]);
        if (pointIndent != std::string::npos && engineIndent(lines[i]) > pointIndent) {
            AnimFilePoint point{std::string(all[0]), 0.0f, 0.0f};
            const bool space = !s.blendParam2.empty();
            if (all.size() == (space ? 3u : 2u) && number(all[1], point.at) && (!space || number(all[2], point.at2))) s.points.push_back(std::move(point));
        } else {
            sortPoints();
            const size_t had = s.transitions.size();
            readPlayLine(s, all);
            if (s.transitions.size() > had) s.transitions.back().line = i;
            if (all[0] == "blend" && (all.size() == 2 || all.size() == 3)) pointIndent = engineIndent(lines[i]);
        }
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
    sortPoints();
    for (AnimFileState& s : states) s.empty = s.empty && s.points.empty();
    if (layersOut) *layersOut = std::move(layers);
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

// ---------------------------------------------------------------- Transitions

bool animWhen(std::string_view when, AnimWhen& out) {
    out = {};
    const std::vector<std::string_view> w = allWords(when);
    if (w.size() < 2) return false;
    if (w[0] == "on") {
        if (w.size() != 2) return false;
        out.trigger = std::string(w[1]);
        return true;
    }
    if (w[0] != "if") return false;
    static constexpr std::pair<std::string_view, AnimCondition::Op> kOps[] = {
        {">", AnimCondition::Greater},  {"<", AnimCondition::Less},   {">=", AnimCondition::GreaterEq},
        {"<=", AnimCondition::LessEq}, {"==", AnimCondition::Equal}, {"!=", AnimCondition::NotEqual}};
    std::vector<std::string_view> part;
    for (size_t i = 1; i <= w.size(); ++i) {
        if (i < w.size() && w[i] != "and") {
            part.push_back(w[i]);
            continue;
        }
        AnimCondition c;
        if (part.size() == 1 && part[0] == "end") c.op = AnimCondition::End;
        else if (part.size() == 1) {
            const bool negate = part[0][0] == '!';
            c.param = std::string(part[0].substr(negate ? 1 : 0));
            c.op = negate ? AnimCondition::Less : AnimCondition::Greater;
            c.value = 0.5f;
            c.bare = true;
            if (c.param.empty()) return false;
        } else {
            if (part.size() != 3 || !number(part[2], c.value)) return false;
            const auto* op = std::find_if(std::begin(kOps), std::end(kOps), [&](const auto& o) { return o.first == part[1]; });
            if (op == std::end(kOps)) return false;
            c.op = op->second;
            c.param = std::string(part[0]);
        }
        out.all.push_back(std::move(c));
        part.clear();
    }
    return true;
}

bool animConditionHolds(const AnimCondition& c, const AnimFileState& state, float phase, const std::map<std::string, float>& params) {
    if (c.op == AnimCondition::End) return !state.loop && phase >= 1.0f;
    const auto found = params.find(c.param);
    const float v = found == params.end() ? 0.0f : found->second;
    switch (c.op) {
    case AnimCondition::Greater: return v > c.value;
    case AnimCondition::Less: return v < c.value;
    case AnimCondition::GreaterEq: return v >= c.value;
    case AnimCondition::LessEq: return v <= c.value;
    case AnimCondition::Equal: return v == c.value;
    case AnimCondition::NotEqual: return v != c.value;
    case AnimCondition::End: break;
    }
    return false;
}

size_t animTarget(const std::vector<AnimFileState>& states, size_t state, std::string_view name) {
    if (state < states.size())
        for (size_t s = 0; s < states.size(); ++s)
            if (states[s].layer == states[state].layer && states[s].name == name) return s;
    return states.size();
}

int animTaken(const std::vector<AnimFileState>& states, size_t state, float phase, const std::map<std::string, float>& params,
              const std::vector<std::string>& triggers, size_t* target) {
    if (state >= states.size()) return -1;
    const AnimFileState& s = states[state];
    for (size_t t = 0; t < s.transitions.size(); ++t) {
        const size_t to = animTarget(states, state, s.transitions[t].target);
        AnimWhen when;
        if (to == states.size() || to == state || !animWhen(s.transitions[t].when, when)) continue;
        const bool passes = !when.trigger.empty()
                                ? std::find(triggers.begin(), triggers.end(), when.trigger) != triggers.end()
                                : std::all_of(when.all.begin(), when.all.end(), [&](const AnimCondition& c) { return animConditionHolds(c, s, phase, params); });
        if (!passes) continue;
        if (target) *target = to;
        return static_cast<int>(t);
    }
    return -1;
}

std::string animWhenTyped(std::string_view typed) {
    if (typed.find_first_of("\r\n#") != std::string_view::npos) return {};
    std::vector<std::string_view> w = allWords(typed);
    if (w.empty()) return {};
    std::string when = w[0] == "on" || w[0] == "if" ? "" : "if";
    for (const std::string_view word : w) when += (when.empty() ? "" : " ") + std::string(word);
    AnimWhen read;
    if (!animWhen(when, read)) return {};
    for (const AnimCondition& c : read.all)
        if (c.param.find_first_of("<>=!") != std::string::npos || c.param == "and" || (c.op != AnimCondition::End && c.param == "end")) return {};
    return when;
}

namespace {

// The states, if state can take a transition to target saying when
bool validTransition(const std::vector<AnimFileState>& states, size_t state, const std::string& target, const std::string& when) {
    AnimWhen read;
    const size_t to = animTarget(states, state, target);
    return to < states.size() && to != state && when.find_first_of("\r\n") == std::string::npos && animWhen(when, read);
}

} // namespace

std::string animAddTransition(std::string_view text, size_t state, const std::string& target, const std::string& when) {
    const std::vector<AnimFileState> states = animStates(text);
    if (!validTransition(states, state, target, when)) return std::string(text);
    const AnimFileState& s = states[state];
    std::vector<std::string> lines = split(text);
    const size_t after = s.transitions.empty() ? s.last : s.transitions.back().line; // last in priority
    std::string indent = indentOf(lines[s.first]) + "  ";
    for (size_t i = s.first + 1; i <= s.last; ++i)
        if (!words(lines[i]).empty()) {
            indent = indentOf(lines[i]);
            break;
        }
    std::string end = lineEnd(lines[s.first]);
    if (end.empty()) end = "\n";
    if (lineEnd(lines[after]).empty()) lines[after] += end;
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(after) + 1, indent + "-> " + target + " " + when + end);
    return join(lines);
}

std::string animSetTransition(std::string_view text, size_t state, size_t index, const std::string& target, const std::string& when) {
    const std::vector<AnimFileState> states = animStates(text);
    if (!validTransition(states, state, target, when) || index >= states[state].transitions.size()) return std::string(text);
    std::vector<std::string> lines = split(text);
    std::string& line = lines[states[state].transitions[index].line];
    line = indentOf(line) + "-> " + target + " " + when + lineEnd(line);
    return join(lines);
}

std::string animRemoveTransition(std::string_view text, size_t state, size_t index) {
    const std::vector<AnimFileState> states = animStates(text);
    if (state >= states.size() || index >= states[state].transitions.size()) return std::string(text);
    std::vector<std::string> lines = split(text);
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(states[state].transitions[index].line));
    return join(lines);
}

std::string animMoveTransition(std::string_view text, size_t state, size_t index, int by) {
    const std::vector<AnimFileState> states = animStates(text);
    if (state >= states.size() || index >= states[state].transitions.size() || (by != -1 && by != 1)) return std::string(text);
    const size_t other = index + static_cast<size_t>(by);
    if (other >= states[state].transitions.size()) return std::string(text); // also above the first
    std::vector<std::string> lines = split(text);
    std::string& a = lines[states[state].transitions[index].line];
    std::string& b = lines[states[state].transitions[other].line];
    // The two lines change places, each place keeping its line end
    const std::string endA = lineEnd(a), endB = lineEnd(b);
    const std::string textA = a.substr(0, a.size() - endA.size()), textB = b.substr(0, b.size() - endB.size());
    a = textB + endA, b = textA + endB;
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

std::string cutsceneNew(const std::string& file, const std::string& clip) {
    return "@format cutscene 1\nfile " + file + "\n" + (clip.empty() ? std::string() : "clip " + clip + "\n") + "blendOut 0.8\n";
}

// ---------------------------------------------------------------- The state preview

std::vector<AnimWeight> animBlendWeights(const AnimFileState& s, float x, float y) {
    std::vector<AnimWeight> out;
    const size_t n = s.points.size();
    if (n == 0) return out;
    if (n == 1) return {{0, 1.0f}};
    if (!s.blendParam2.empty()) {
        float total = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            const float dx = x - s.points[i].at, dy = y - s.points[i].at2;
            const float d2 = dx * dx + dy * dy;
            if (d2 < 1e-8f) return {{i, 1.0f}}; // on a point: exactly that clip
            out.push_back({i, 1.0f / d2});
            total += out.back().weight;
        }
        for (AnimWeight& w : out) w.weight /= total;
        return out;
    }
    if (x <= s.points[0].at) return {{0, 1.0f}};
    if (x >= s.points[n - 1].at) return {{n - 1, 1.0f}};
    for (size_t i = 1; i < n; ++i)
        if (x <= s.points[i].at) {
            const float span = s.points[i].at - s.points[i - 1].at;
            const float w = span > 0.0f ? (x - s.points[i - 1].at) / span : 0.0f;
            out.push_back({i - 1, 1.0f - w});
            if (w > 0.0f) out.push_back({i, w});
            break;
        }
    return out;
}

namespace {

// Phase after dt: a cycle takes the weighted mean of the active clips' lengths
float advanced(const AnimFileState& s, const std::vector<AnimationClip>& clips, float x, float y, float phase, float dt) {
    float seconds = 0.0f;
    for (const AnimWeight& w : animBlendWeights(s, x, y)) {
        const AnimationClip* clip = findClip(clips, s.points[w.point].clip);
        seconds += (clip ? clip->duration : 0.0f) * w.weight;
    }
    phase += seconds > 0.0f ? dt * s.speed / seconds : 0.0f;
    if (!s.loop) return std::min(phase, 1.0f);
    return phase >= 1.0f ? phase - std::floor(phase) : phase;
}

void statePose(const AnimFileState& s, const Skeleton& skeleton, const std::vector<AnimationClip>& clips, float phase, float x, float y,
               std::vector<JointPose>& out) {
    std::vector<JointPose> next;
    float sum = 0.0f;
    for (const AnimWeight& w : animBlendWeights(s, x, y)) {
        if (w.weight <= 0.0f) continue;
        std::vector<JointPose>& dst = sum == 0.0f ? out : next;
        const AnimationClip* clip = findClip(clips, s.points[w.point].clip);
        if (clip) samplePose(skeleton, *clip, phase * clip->duration, s.loop, dst);
        else restPose(skeleton, dst);
        if (sum > 0.0f) blendPoses(out, next, w.weight / (sum + w.weight), out);
        sum += w.weight;
    }
    if (sum == 0.0f) restPose(skeleton, out);
    if (s.rootMotion.empty()) return;
    // The travel of the rootMotion joint is taken out, as the engine does (the game moves the character by it)
    if (const i32 joint = jointNamed(skeleton, s.rootMotion, -1); joint >= 0 && static_cast<size_t>(joint) < out.size()) {
        const size_t j = static_cast<size_t>(joint);
        const Vec3 rest = skeleton.joints[j].rest.translation;
        out[j].translation.x = rest.x;
        out[j].translation.z = rest.z;
        if (s.rootSimY) out[j].translation.y = rest.y;
    }
}

Quat product(Quat a, Quat b) { // turns by b, then by a
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

// How far `to` is from `from`, as a pose to put on top of any: rotations in the parent's space, scale as a factor
JointPose difference(const JointPose& from, const JointPose& to) {
    const auto ratio = [](float a, float b) { return std::fabs(a) > 1e-6f ? b / a : 1.0f; };
    JointPose d;
    d.translation = to.translation - from.translation;
    d.rotation = product(to.rotation, {-from.rotation.x, -from.rotation.y, -from.rotation.z, from.rotation.w});
    d.scale = {ratio(from.scale.x, to.scale.x), ratio(from.scale.y, to.scale.y), ratio(from.scale.z, to.scale.z)};
    return d;
}

JointPose mixed(const JointPose& a, const JointPose& b, float weight) {
    std::vector<JointPose> out;
    blendPoses({a}, {b}, weight, out);
    return out[0];
}

// An additive layer's state: how far its clips have moved from the first frame of their own, or of the layer's clip
void stateDifference(const AnimFileLayer& layer, const AnimFileState& s, const Skeleton& skeleton, const std::vector<AnimationClip>& clips, float phase,
                     float x, float y, std::vector<JointPose>& out) {
    std::vector<JointPose> first, pose;
    out.assign(skeleton.joints.size(), JointPose{});
    float sum = 0.0f;
    for (const AnimWeight& w : animBlendWeights(s, x, y)) {
        if (w.weight <= 0.0f) continue;
        sum += w.weight;
        const AnimationClip* clip = findClip(clips, s.points[w.point].clip);
        const AnimationClip* start = layer.additiveFrom.empty() ? clip : findClip(clips, layer.additiveFrom);
        std::vector<JointPose> change(out.size());
        if (clip && start) {
            samplePose(skeleton, *start, 0.0f, false, first);
            samplePose(skeleton, *clip, phase * clip->duration, s.loop, pose);
            for (size_t j = 0; j < change.size(); ++j) change[j] = difference(first[j], pose[j]);
        }
        blendPoses(out, change, w.weight / sum, out);
    }
}

float param(const std::map<std::string, float>& params, const std::string& name) {
    const auto found = params.find(name);
    return name.empty() || found == params.end() ? 0.0f : found->second;
}

} // namespace

void AnimPreview::go(const std::vector<AnimFileState>& states, size_t to) {
    if (to >= states.size() || to == state) return;
    const bool back = fade < 1.0f && to == from && state < states.size() && (states[state].empty || states[to].empty); // a layer goes on from where it is
    const float reached = back ? 1.0f - fade : 0.0f;
    from = state, fromPhase = phase, fromX = x, fromY = y;
    state = to, phase = 0.0f;
    fadeSeconds = states[to].blendIn;
    fade = fadeSeconds > 0.0f ? reached : 1.0f;
}

bool AnimPreview::rewind(const std::vector<AnimFileState>& states, const std::vector<AnimationClip>& clips, float seconds) {
    if (state >= states.size()) return false;
    fade = 1.0f;
    AnimFileState open = states[state]; // its phase as it is, not wrapped or held
    open.loop = false;
    phase = advanced(open, clips, x, y, phase, -seconds);
    if (phase >= 0.0f) return true;
    if (!states[state].loop) return false;
    phase -= std::floor(phase);
    return true;
}

bool animEventOn(const std::vector<AnimEventsAt>& states, std::string_view on, std::string_view off) {
    if (on.empty()) return true;
    const auto last = [](const AnimEventsAt& s, std::string_view name) { // in cycles, -2: never
        float found = -2.0f;
        for (const AnimFileEvent& e : *s.events) {
            if (e.name != name) continue;
            if (e.at <= s.phase && (s.loop || e.at > 0.0f)) found = std::max(found, e.at);
            else if (s.loop) found = std::max(found, e.at - 1.0f);
        }
        return found;
    };
    return std::any_of(states.begin(), states.end(), [&](const AnimEventsAt& s) {
        const float began = s.events ? last(s, on) : -2.0f;
        return began > -2.0f && (off.empty() || last(s, off) < began);
    });
}

void AnimPreview::advance(const std::vector<AnimFileState>& states, const std::vector<AnimationClip>& clips, const std::map<std::string, float>& params,
                          float dt) {
    if (state >= states.size()) return;
    const AnimFileState& current = states[state];
    x = param(params, current.blendParam);
    y = param(params, current.blendParam2);
    phase = advanced(current, clips, x, y, phase, dt);
    if (fade < 1.0f && from < states.size()) {
        fromPhase = advanced(states[from], clips, fromX, fromY, fromPhase, dt);
        fade = std::min(1.0f, fade + dt / fadeSeconds);
    }
}

void AnimPreview::pose(const std::vector<AnimFileState>& states, const Skeleton& skeleton, const std::vector<AnimationClip>& clips,
                       std::vector<JointPose>& out) const {
    if (state >= states.size()) return restPose(skeleton, out);
    statePose(states[state], skeleton, clips, phase, x, y, out);
    if (fade >= 1.0f || from >= states.size()) return;
    std::vector<JointPose> before;
    statePose(states[from], skeleton, clips, fromPhase, fromX, fromY, before);
    blendPoses(before, out, fade, out);
}

void AnimPreview::poseLayer(const std::vector<AnimFileState>& states, const AnimFileLayer& layer, float weight, const Skeleton& skeleton,
                            const std::vector<AnimationClip>& clips, std::vector<JointPose>& out) const {
    if (state >= states.size() || weight <= 0.0f) return;
    const AnimFileState* before = fade < 1.0f && from < states.size() ? &states[from] : nullptr;
    const size_t count = std::min(out.size(), skeleton.joints.size());
    std::vector<float> mask(skeleton.joints.size(), layer.mask.empty() ? 1.0f : -1.0f);
    for (const auto& [name, value] : layer.mask)
        if (const i32 joint = jointNamed(skeleton, name, -1); joint >= 0) mask[static_cast<size_t>(joint)] = value;
    for (size_t j = 0; j < mask.size(); ++j) {
        const i32 parent = skeleton.joints[j].parent;
        if (mask[j] < 0.0f) mask[j] = parent >= 0 ? mask[static_cast<size_t>(parent)] : 0.0f;
    }
    std::vector<JointPose> pose, old;
    if (layer.additive) {
        stateDifference(layer, states[state], skeleton, clips, phase, x, y, pose);
        if (before) {
            stateDifference(layer, *before, skeleton, clips, fromPhase, fromX, fromY, old);
            blendPoses(old, pose, fade, pose);
        }
        for (size_t j = 0; j < count; ++j) {
            if (mask[j] * weight <= 0.0f) continue;
            const JointPose d = mixed({}, pose[j], mask[j] * weight);
            out[j].translation = out[j].translation + d.translation;
            out[j].rotation = product(d.rotation, out[j].rotation);
            out[j].scale = {out[j].scale.x * d.scale.x, out[j].scale.y * d.scale.y, out[j].scale.z * d.scale.z};
        }
        return;
    }
    // An empty state has no pose of its own: the other one covers as much as it is faded in
    const bool now = !states[state].empty, then = before && !before->empty;
    if (!now && !then) return;
    if (now) statePose(states[state], skeleton, clips, phase, x, y, pose);
    if (then) statePose(*before, skeleton, clips, fromPhase, fromX, fromY, now ? old : pose);
    if (now && then) blendPoses(old, pose, fade, pose);
    const float cover = now ? (before && !then ? fade : 1.0f) : 1.0f - fade;
    for (size_t j = 0; j < count; ++j)
        if (const float w = mask[j] * weight * cover; w > 0.0f) out[j] = mixed(out[j], pose[j], w);
}

} // namespace mkrender::tool
