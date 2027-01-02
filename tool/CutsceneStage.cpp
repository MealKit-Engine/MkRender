#include "CutsceneStage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mkrender::tool {
namespace {

using Kind = StageItem::Kind;
constexpr f32 kLongest = 3600.0f, kFaceSeconds = 0.15f, kDegrees = 0.0174532925f; // as the engine's

std::vector<std::string> split(std::string_view text) { // with their line ends
    std::vector<std::string> lines;
    for (size_t from = 0; from < text.size();) {
        const size_t end = text.find('\n', from), next = end == std::string_view::npos ? text.size() : end + 1;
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
std::string_view trimmed(std::string_view s) {
    const size_t from = s.find_first_not_of(" \t\r\n");
    return from == std::string_view::npos ? std::string_view{} : s.substr(from, s.find_last_not_of(" \t\r\n") + 1 - from);
}
std::string_view word(std::string_view s, std::string_view& rest) { // the first one; rest: what follows it
    s = trimmed(s);
    const size_t end = std::min(s.find_first_of(" \t"), s.size());
    rest = trimmed(s.substr(end));
    return s.substr(0, end);
}
std::string lineEnd(std::string_view line) { return line.ends_with("\r\n") ? "\r\n" : line.ends_with("\n") ? "\n" : ""; }
std::string newLine(std::string_view text) { return text.find("\r\n") != std::string_view::npos ? "\r\n" : "\n"; }
bool indented(std::string_view line) { return !line.empty() && (line[0] == ' ' || line[0] == '\t'); }

bool number(std::string_view s, f32& out) {
    const std::string text(s);
    char* end = nullptr;
    const f32 v = std::strtof(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(v)) return false;
    out = v;
    return true;
}
bool next(std::string_view& rest, f32& out) {
    std::string_view after;
    if (!number(word(rest, after), out)) return false;
    rest = after;
    return true;
}
bool next(std::string_view& rest, Vec3& out) { return next(rest, out.x) && next(rest, out.y) && next(rest, out.z); }
bool inTime(f32 at) { return at >= 0.0f && at <= kLongest; }

const char* wordOf(Kind kind) {
    static constexpr const char* kWords[] = {"event", "key", "anim", "face", "show", "hide", "sound", "voice", "effect", "subtitle"};
    return kWords[static_cast<size_t>(kind)];
}
bool underTrack(Kind kind) { return kind >= Kind::Key && kind <= Kind::Hide; }
bool kindOf(std::string_view w, Kind& kind) {
    for (int k = 0; k <= static_cast<int>(Kind::Subtitle); ++k)
        if (w == wordOf(static_cast<Kind>(k))) return kind = static_cast<Kind>(k), true;
    return false;
}

bool read(std::string_view rest, StageItem& item) { // after its first word
    if (!next(rest, item.at) || !inTime(item.at)) return false;
    std::string_view after;
    switch (item.kind) {
    case Kind::Show:
    case Kind::Hide: return rest.empty();
    case Kind::Event:
        item.name = word(rest, after);
        return !item.name.empty() && after.empty();
    case Kind::Key:
        if (!next(rest, item.position)) return false;
        while (!rest.empty()) {
            const std::string_view what = word(rest, after);
            rest = after;
            if (what == "turn" ? !next(rest, item.turn) : what != "scale" || !next(rest, item.scale)) return false;
        }
        return true;
    case Kind::Anim:
        item.name = word(rest, after);
        for (rest = after; !rest.empty();) {
            const std::string_view what = word(rest, after);
            rest = after;
            if (what == "once") item.once = true;
            else if (what != "blend" || !next(rest, item.blend)) return false;
        }
        return !item.name.empty();
    case Kind::Face:
        item.name = word(rest, after);
        return !item.name.empty() && number(after, item.weight);
    case Kind::Sound:
    case Kind::Voice:
    case Kind::Effect:
        item.name = word(rest, after);
        for (rest = after; !rest.empty();) {
            const std::string_view what = word(rest, after);
            if (what == "at" && !after.empty()) return item.object = after, true;
            rest = after;
            if (what != "for" || !next(rest, item.seconds) || !inTime(item.seconds)) return false;
        }
        return !item.name.empty();
    case Kind::Subtitle: {
        if (!next(rest, item.seconds) || !inTime(item.seconds) || rest.empty()) return false;
        const std::string_view who = word(rest, after);
        if (who.size() > 1 && who.back() == ':' && !after.empty()) item.object = who.substr(0, who.size() - 1), rest = after;
        item.name = rest;
        return true;
    }
    }
    return false;
}

std::string said(f32 v) { // no more digits than it has, and no "-0"
    char text[32];
    std::snprintf(text, sizeof(text), "%.3f", static_cast<double>(v));
    std::string s = text;
    while (s.ends_with('0')) s.pop_back();
    if (s.ends_with('.')) s.pop_back();
    return s == "-0" ? "0" : s;
}
std::string said(Vec3 v) { return said(v.x) + " " + said(v.y) + " " + said(v.z); }

std::string written(const StageItem& i) {
    std::string s = std::string(wordOf(i.kind)) + " " + said(std::clamp(i.at, 0.0f, kLongest));
    const std::string seconds = said(std::clamp(i.seconds, 0.0f, kLongest));
    switch (i.kind) {
    case Kind::Show:
    case Kind::Hide: break;
    case Kind::Event: s += " " + i.name; break;
    case Kind::Key:
        s += " " + said(i.position);
        if (const std::string turn = said(i.turn); turn != "0 0 0") s += " turn " + turn;
        if (const std::string scale = said(i.scale); scale != "1") s += " scale " + scale;
        break;
    case Kind::Anim:
        s += " " + i.name + (i.once ? " once" : "");
        if (const std::string blend = said(i.blend); blend != "0.2") s += " blend " + blend;
        break;
    case Kind::Face: s += " " + i.name + " " + said(i.weight); break;
    case Kind::Subtitle: s += " " + seconds + " " + (i.object.empty() ? "" : i.object + ": ") + i.name; break;
    case Kind::Sound:
    case Kind::Voice:
    case Kind::Effect:
        s += " " + i.name + (seconds == "0" ? "" : " for " + seconds) + (i.object.empty() ? "" : " at " + i.object);
        break;
    }
    return s;
}

// The file says it has what only version 2 knows
void raiseVersion(std::vector<std::string>& lines) {
    for (std::string& line : lines) {
        std::string_view rest, version;
        if (word(line, rest) != "@format") continue;
        f32 number1 = 0.0f;
        if (word(rest, version) == "cutscene" && number(version, number1) && number1 < 2.0f) line = "@format cutscene 2" + lineEnd(line);
        return;
    }
}

struct Parsed {
    StageFile file;
    std::vector<StageProblem> problems;
};
Parsed parse(std::string_view text) {
    Parsed out;
    StageFile& file = out.file;
    const std::vector<std::string> lines = split(text);
    bool inTrack = false, known = false; // known: the track's own line was right
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string_view rest;
        const std::string_view key = word(lines[i], rest);
        if (key.empty() || key[0] == '#' || key[0] == '@') continue;
        const auto wrong = [&](const char* expected) { out.problems.push_back({static_cast<int>(i) + 1, expected}); };
        StageItem item;
        item.line = i;
        if (indented(lines[i])) {
            if (!inTrack) {
                wrong("actor <name> <model>");
                continue;
            }
            if (!known) continue;
            StageTrack& track = file.tracks.back();
            track.last = i;
            if (key == "straight" && rest.empty()) track.smooth = false;
            else if (!kindOf(key, item.kind) || !underTrack(item.kind)) wrong("key, straight, anim, face, show, hide");
            else if (read(rest, item)) track.items.push_back(std::move(item));
            else
                wrong(item.kind == Kind::Key    ? "key <seconds> <x> <y> <z> [turn <x> <y> <z>] [scale <times>]"
                      : item.kind == Kind::Anim ? "anim <seconds> <animation> [once] [blend <seconds>]"
                      : item.kind == Kind::Face ? "face <seconds> <shape key> <weight>"
                      : item.kind == Kind::Show ? "show <seconds>"
                                                : "hide <seconds>");
            continue;
        }
        inTrack = key == "actor" || key == "object";
        if (inTrack) {
            StageTrack track;
            std::string_view model;
            track.name = key == "actor" ? word(rest, model) : rest;
            track.model = model;
            track.line = track.last = i;
            known = !track.name.empty() && (key == "object" || !model.empty());
            if (!known) wrong(key == "actor" ? "actor <name> <model>" : "object <name>");
            else file.tracks.push_back(std::move(track));
            continue;
        }
        if (key == "hidePlayers") file.hidePlayers = rest == "true";
        else if (key == "length") number(rest, file.length);
        else if (kindOf(key, item.kind) && !underTrack(item.kind)) {
            if (read(rest, item)) file.cues.push_back(std::move(item));
            else
                wrong(item.kind == Kind::Event      ? "event <seconds> <reaction>"
                      : item.kind == Kind::Subtitle ? "subtitle <seconds> <how long> [<who>:] <text>"
                      : item.kind == Kind::Sound    ? "sound <seconds> <name> [for <seconds>] [at <object>]"
                      : item.kind == Kind::Voice    ? "voice <seconds> <name> [for <seconds>] [at <object>]"
                                                    : "effect <seconds> <name> [for <seconds>] [at <object>]");
        } else if (underTrack(item.kind) && kindOf(key, item.kind)) wrong("actor <name> <model>");
    }
    const auto sooner = [](const StageItem& a, const StageItem& b) { return a.at < b.at; };
    std::stable_sort(file.cues.begin(), file.cues.end(), sooner);
    for (StageTrack& t : file.tracks) std::stable_sort(t.items.begin(), t.items.end(), sooner);
    return out;
}

bool oneWord(std::string_view s) { return !s.empty() && s.find_first_of(" \t\r\n") == std::string_view::npos; }
bool oneLine(std::string_view s) { return !trimmed(s).empty() && s.find_first_of("\r\n") == std::string_view::npos; }

Quat unit(Quat q) {
    const f32 size = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return size > 0.0f ? Quat{q.x / size, q.y / size, q.z / size, q.w / size} : Quat{};
}
Quat turned(Vec3 degrees) { // about z, then x, then y, as the inspector's numbers (AppShared.h fromEuler)
    const auto product = [](Quat a, Quat b) {
        return Quat{a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                    a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    };
    const Vec3 half = degrees * (kDegrees * 0.5f);
    return unit(product(product({0, std::sin(half.y), 0, std::cos(half.y)}, {std::sin(half.x), 0, 0, std::cos(half.x)}), {0, 0, std::sin(half.z), std::cos(half.z)}));
}
Quat between(Quat a, Quat b, f32 t) { // the engine's nlerp
    const f32 sign = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f ? -1.0f : 1.0f, s = 1.0f - t;
    return unit({a.x * s + b.x * t * sign, a.y * s + b.y * t * sign, a.z * s + b.z * t * sign, a.w * s + b.w * t * sign});
}

} // namespace

bool StageTrack::has(Kind kind) const {
    return std::any_of(items.begin(), items.end(), [&](const StageItem& i) { return i.kind == kind; });
}

const StageTrack* StageFile::find(std::string_view name) const {
    for (const StageTrack& t : tracks)
        if (t.name == name) return &t;
    return nullptr;
}

const StageItem* StageFile::item(size_t line, const StageTrack** track) const {
    if (track) *track = nullptr;
    for (const StageItem& i : cues)
        if (i.line == line) return &i;
    for (const StageTrack& t : tracks)
        for (const StageItem& i : t.items)
            if (i.line == line) {
                if (track) *track = &t;
                return &i;
            }
    return nullptr;
}

bool StageFile::staged() const {
    return !tracks.empty() || hidePlayers || std::any_of(cues.begin(), cues.end(), [](const StageItem& i) { return i.kind != Kind::Event; });
}

f32 StageFile::end(f32 camera) const {
    if (length > 0.0f) return length;
    if (!staged()) return camera;
    f32 end = camera;
    for (const StageItem& i : cues) end = std::max(end, i.at + i.seconds);
    for (const StageTrack& t : tracks)
        if (!t.items.empty()) end = std::max(end, t.items.back().at);
    return end;
}

StageFile stageFile(std::string_view text) { return parse(text).file; }
std::vector<StageProblem> stageProblems(std::string_view text) { return parse(text).problems; }

bool stageItemOk(const StageItem& i) {
    switch (i.kind) {
    case Kind::Key:
    case Kind::Show:
    case Kind::Hide: return true;
    case Kind::Subtitle: return oneLine(i.name) && (i.object.empty() || (oneWord(i.object) && !i.object.ends_with(':')));
    case Kind::Sound:
    case Kind::Voice:
    case Kind::Effect: return oneWord(i.name) && (i.object.empty() || oneLine(i.object));
    default: return oneWord(i.name);
    }
}

std::string stageSet(std::string_view text, const StageItem& item) {
    std::vector<std::string> lines = split(text);
    if (item.line >= lines.size() || !stageItemOk(item)) return std::string(text);
    std::string& line = lines[item.line];
    line = line.substr(0, line.find_first_not_of(" \t")) + written(item) + lineEnd(line);
    return join(lines);
}

std::string stageAdd(std::string_view text, const std::string& track, const StageItem& item, size_t* lineOut) {
    const StageFile file = stageFile(text);
    const StageTrack* owner = track.empty() ? nullptr : file.find(track);
    if (!stageItemOk(item) || (!track.empty() && !owner) || underTrack(item.kind) != (owner != nullptr)) return std::string(text);
    std::vector<std::string> lines = split(text);
    size_t after = lines.size(); // the new line's place
    std::string indent;
    const auto place = [&](const std::vector<StageItem>& items) { // by time: after the one before it, else before the first
        bool any = false;
        for (const StageItem& i : items)
            if (i.kind == item.kind && (i.at <= item.at || !any)) after = i.at <= item.at ? i.line + 1 : i.line, any = true;
    };
    if (owner) {
        indent = "  ";
        // With its own kind, in the order of time; else at the end of the track
        after = owner->last + 1;
        for (const StageItem& i : owner->items) indent = lines[i.line].substr(0, lines[i.line].find_first_not_of(" \t"));
        place(owner->items);
    } else {
        place(file.cues);
        if (after == lines.size() && !file.tracks.empty() && item.kind == Kind::Event) after = file.tracks.front().line; // with the camera's
    }
    const std::string end = newLine(text);
    if (after > 0 && lineEnd(lines[after - 1]).empty()) lines[after - 1] += end;
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(after), indent + written(item) + end);
    if (item.kind != Kind::Event) raiseVersion(lines);
    if (lineOut) *lineOut = after;
    return join(lines);
}

std::string stageRemove(std::string_view text, size_t line) {
    std::vector<std::string> lines = split(text);
    if (line >= lines.size()) return std::string(text);
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(line));
    return join(lines);
}

std::string stageAddTrack(std::string_view text, const std::string& name, const std::string& model, size_t* lineOut) {
    const StageFile file = stageFile(text);
    if (file.find(name) || !oneLine(name) || trimmed(name).size() != name.size() || (!model.empty() && (!oneWord(name) || !oneLine(model)))) return std::string(text);
    std::vector<std::string> lines = split(text);
    // After the other tracks, else at the end: a cue line in between would end a track
    const size_t after = file.tracks.empty() ? lines.size() : file.tracks.back().last + 1;
    const std::string end = newLine(text);
    if (after > 0 && lineEnd(lines[after - 1]).empty()) lines[after - 1] += end;
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(after), (model.empty() ? "object " + name : "actor " + name + " " + model) + end);
    raiseVersion(lines);
    if (lineOut) *lineOut = after;
    return join(lines);
}

std::string stageRemoveTrack(std::string_view text, const std::string& name) {
    const StageFile file = stageFile(text);
    const StageTrack* track = file.find(name);
    if (!track) return std::string(text);
    std::vector<std::string> lines = split(text);
    for (StageItem cue : file.cues) // the scene may have an object of an actor's name, but it was the actor that was meant
        if (cue.object == name && cue.kind != Kind::Subtitle) {
            cue.object.clear();
            lines[cue.line] = written(cue) + lineEnd(lines[cue.line]);
        }
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(track->line), lines.begin() + static_cast<std::ptrdiff_t>(track->last) + 1);
    return join(lines);
}

std::string stageSmooth(std::string_view text, const std::string& name, bool smooth) {
    const StageFile file = stageFile(text);
    const StageTrack* track = file.find(name);
    if (!track || track->smooth == smooth) return std::string(text);
    std::vector<std::string> lines = split(text);
    if (smooth) {
        for (size_t i = track->last; i > track->line; --i)
            if (trimmed(lines[i]) == "straight") lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i));
    } else {
        if (lineEnd(lines[track->line]).empty()) lines[track->line] += newLine(text);
        lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(track->line) + 1, "  straight" + newLine(text));
    }
    return join(lines);
}

std::string stageVersion2(std::string_view text) {
    std::vector<std::string> lines = split(text);
    raiseVersion(lines);
    return join(lines);
}

std::string stageActorName(const StageFile& file, std::string_view model) {
    std::string_view stem = model.substr(model.find_last_of('/') + 1);
    stem = stem.substr(0, stem.find_last_of('.'));
    std::string base;
    for (const char c : stem) base += c == ' ' || c == '\t' || c == ':' || c == '#' ? '_' : c;
    if (base.empty()) base = "Actor";
    base[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(base[0])));
    std::string name = base;
    for (int n = 2; file.find(name); ++n) name = base + std::to_string(n);
    return name;
}

bool stageVisible(const StageTrack& track, f32 seconds) {
    bool on = true, first = true;
    for (const StageItem& i : track.items) {
        if (i.kind != Kind::Show && i.kind != Kind::Hide) continue;
        const bool show = i.kind == Kind::Show;
        if (first) on = !show, first = false; // before the first one it is the other way round
        if (i.at <= seconds) on = show;
    }
    return on;
}

bool stagePlace(const StageTrack& track, f32 seconds, StagePlace& out) {
    std::vector<const StageItem*> keys;
    for (const StageItem& i : track.items)
        if (i.kind == Kind::Key) keys.push_back(&i);
    if (keys.empty()) return false;
    size_t b = 0;
    while (b < keys.size() && keys[b]->at <= seconds) ++b;
    const StageItem& from = *keys[b == 0 ? 0 : b - 1];
    out = {from.position, from.turn, turned(from.turn), from.scale};
    if (b == 0 || b == keys.size()) return true;
    const StageItem& to = *keys[b];
    const f32 span = to.at - from.at, u = span > 0.0f ? (seconds - from.at) / span : 1.0f;
    out.position = from.position + (to.position - from.position) * u;
    out.rotation = between(out.rotation, turned(to.turn), u);
    out.scale = from.scale + (to.scale - from.scale) * u;
    const auto still = [](const StageItem& x, const StageItem& y) {
        const Vec3 d = x.position - y.position;
        return dot(d, d) < 1e-10f;
    };
    if (track.smooth && !still(from, to)) { // a camera's curve (CameraKeys.cpp)
        const auto tangent = [&](size_t i) {
            if (i == 0 || i + 1 == keys.size() || still(*keys[i], *keys[i - 1]) || still(*keys[i], *keys[i + 1])) return Vec3{};
            return (keys[i + 1]->position - keys[i - 1]->position) * (1.0f / (keys[i + 1]->at - keys[i - 1]->at));
        };
        const f32 u2 = u * u, u3 = u2 * u;
        out.position = from.position * (2.0f * u3 - 3.0f * u2 + 1.0f) + tangent(b - 1) * ((u3 - 2.0f * u2 + u) * span) + to.position * (-2.0f * u3 + 3.0f * u2) +
                       tangent(b) * ((u3 - u2) * span);
    }
    return true;
}

bool stagePose(const StageTrack& track, const Skeleton& skeleton, const std::vector<AnimationClip>& clips, f32 seconds, std::vector<JointPose>& pose) {
    restPose(skeleton, pose);
    std::vector<JointPose> over;
    bool any = false;
    for (const StageItem& i : track.items) { // each fades in over what the ones before it made
        if (i.kind != Kind::Anim) continue;
        if (i.at > seconds) break;
        const AnimationClip* clip = findClip(clips, i.name);
        if (!clip) continue;
        const f32 since = seconds - i.at, weight = any && i.blend > 0.0f ? std::min(1.0f, since / i.blend) : 1.0f;
        samplePose(skeleton, *clip, i.once ? std::min(since, clip->duration) : since, !i.once, over);
        if (weight >= 1.0f) pose = over;
        else blendPoses(pose, over, weight, pose);
        any = true;
    }
    return any;
}

std::vector<StageFace> stageFaces(const StageTrack& track, f32 seconds) {
    std::vector<StageFace> out;
    for (const StageItem& i : track.items)
        if (i.kind == Kind::Face && i.at <= seconds) out.push_back({i.name, i.weight, std::min(1.0f, (seconds - i.at) / kFaceSeconds)});
    return out;
}

} // namespace mkrender::tool
