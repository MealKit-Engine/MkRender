#include "mkfx/Effect.h"

#include "mkfx/Graph.h"
#include "mkfx/Sim.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <system_error>
#include <utility>

#if defined(__APPLE__) || defined(__ANDROID__)
#include <cerrno>
#include <cstdlib>
#ifdef __APPLE__
#include <xlocale.h>
#else
#include <locale.h>
#endif
#endif

namespace mkfx {

const char* readFloat(const char* text, const char* end, float& out) {
#if defined(__APPLE__) || defined(__ANDROID__) // the libc++ of Xcode 16.4 and of NDK 27 has no std::from_chars for float
    const char* stop = text; // from_chars takes no space, + or hexadecimal number
    while (stop < end && *stop != ' ' && *stop != '\t' && *stop != 'x' && *stop != 'X') ++stop;
    if (stop == text || *text == '+') return nullptr;
    const std::string word(text, stop);
    static const locale_t plain = newlocale(LC_ALL_MASK, "C", nullptr);
    char* last = nullptr;
    errno = 0;
    const float v = strtof_l(word.c_str(), &last, plain);
    if (last == word.c_str() || (errno == ERANGE && (v == 0.0f || v > 1.0f || v < -1.0f))) return nullptr; // too small or too big; a denormal is fine
    out = v;
    return text + (last - word.c_str());
#else
    const std::from_chars_result r = std::from_chars(text, end, out);
    return r.ec == std::errc{} ? r.ptr : nullptr;
#endif
}

namespace {

#define MKFX_FIELD(key, kind, label, tip, group, lo, hi, log) {#key, Kind::kind, label, tip, group, lo, hi, log, offsetof(Emitter, key), {}}
#define MKFX_CHOICE(key, label, tip, group, ...) {#key, Kind::Choice, label, tip, group, 0, 0, false, offsetof(Emitter, key), {__VA_ARGS__}}
#define MKFX_CHOICE_AS(key, label, tip, group, showIf, showAs, ...) {#key, Kind::Choice, label, tip, group, 0, 0, false, offsetof(Emitter, key), {__VA_ARGS__}, showIf, showAs}
#define MKFX_CHOICE_IF(key, label, tip, group, showIf, ...) {#key, Kind::Choice, label, tip, group, 0, 0, false, offsetof(Emitter, key), {__VA_ARGS__}, showIf}
#define MKFX_FIELD_IF(key, kind, label, tip, group, lo, hi, log, ...) {#key, Kind::kind, label, tip, group, lo, hi, log, offsetof(Emitter, key), {}, __VA_ARGS__}

constexpr std::string_view kBlank = " \t";

std::string_view trim(std::string_view t) {
    while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.remove_prefix(1);
    while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r')) t.remove_suffix(1);
    return t;
}

// Values separated by spaces, nothing else after them
bool parseFloats(std::string_view text, float* out, int count) {
    const char* p = text.data();
    const char* const end = p + text.size();
    for (int i = 0; i < count; ++i) {
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        if (p < end && *p == '+') ++p;
        p = readFloat(p, end, out[i]);
        if (!p) return false;
    }
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    return p == end;
}

void writeFloats(std::string& out, const float* values, int count) {
    for (int i = 0; i < count; ++i) {
        if (i) out += ' ';
        char text[32];
        const float v = values[i] == 0.0f ? 0.0f : values[i]; // -0 becomes 0
        const std::to_chars_result r = std::to_chars(text, text + sizeof(text), v);
        out.append(text, r.ptr);
    }
}

std::string floatText(float v) {
    std::string out;
    writeFloats(out, &v, 1);
    return out;
}

std::string colorText(Color c) {
    char text[16];
    if (c.a() == 0xFF) std::snprintf(text, sizeof(text), "#%02X%02X%02X", c.r(), c.g(), c.b());
    else std::snprintf(text, sizeof(text), "#%02X%02X%02X%02X", c.r(), c.g(), c.b(), c.a());
    return text;
}

bool parseColor(std::string_view text, Color& out) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != '#') return false;
    uint32_t h = 0;
    const std::from_chars_result r = std::from_chars(text.data() + 1, text.data() + text.size(), h, 16);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return false;
    const bool alpha = text.size() == 9;
    const uint32_t cr = alpha ? h >> 24 : h >> 16, cg = (alpha ? h >> 16 : h >> 8) & 0xFF, cb = (alpha ? h >> 8 : h) & 0xFF;
    const uint32_t ca = alpha ? h & 0xFF : 0xFF;
    out = Color::rgb(static_cast<uint8_t>(cr & 0xFF), static_cast<uint8_t>(cg), static_cast<uint8_t>(cb), static_cast<uint8_t>(ca));
    return true;
}

bool parseUInt(std::string_view text, uint32_t& out) {
    unsigned long long x = 0;
    const std::from_chars_result r = std::from_chars(text.data(), text.data() + text.size(), x);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return false;
    out = static_cast<uint32_t>(std::min<unsigned long long>(x, UINT32_MAX));
    return true;
}

bool parseBursts(std::string_view text, std::vector<Burst>& out);
std::string burstsText(const std::vector<Burst>& bursts);

bool parseColliders(std::string_view text, std::vector<Collider>& out);
std::string collidersText(const std::vector<Collider>& colliders);

bool parseOne(std::string_view text, float& out) { return parseFloats(text, &out, 1); }
bool parseOne(std::string_view text, Color& out) { return parseColor(text, out); }
std::string oneText(float v) { return floatText(v); }
std::string oneText(Color c) { return colorText(c); }

// The first word of rest, which moves on to the one after it
std::string_view nextWord(std::string_view& rest) {
    const size_t end = std::min(rest.find_first_of(kBlank), rest.size());
    const std::string_view word = rest.substr(0, end);
    rest = trim(rest.substr(end));
    return word;
}

// "<seconds> <count>, <seconds> <count> ...", later ones after earlier ones; "none": no burst
bool parseBursts(std::string_view text, std::vector<Burst>& out) {
    std::vector<Burst> bursts;
    text = trim(text);
    for (bool more = text != "none"; more;) {
        const size_t comma = text.find(',');
        more = comma != std::string_view::npos;
        std::string_view one = trim(text.substr(0, comma));
        if (more) text = text.substr(comma + 1);
        Burst b;
        if (!parseOne(nextWord(one), b.at) || !(b.at >= 0.0f) || !std::isfinite(b.at) || (!bursts.empty() && b.at <= bursts.back().at) || !parseUInt(nextWord(one), b.count)) return false;
        std::string_view word = nextWord(one);
        if (word == "every") {
            if (!parseOne(nextWord(one), b.every) || !(b.every >= kMinBurstEvery) || !std::isfinite(b.every)) return false;
            word = nextWord(one);
            if (word.size() > 1 && word[0] == 'x') {
                if (!parseUInt(word.substr(1), b.times) || b.times == 0) return false;
                word = nextWord(one);
            }
        }
        if (word.size() > 1 && word.back() == '%') {
            if (!parseOne(word.substr(0, word.size() - 1), b.chance) || !(b.chance >= 0.0f && b.chance <= 100.0f)) return false;
            word = nextWord(one);
        }
        if (!word.empty() || !one.empty()) return false;
        bursts.push_back(b);
    }
    out = std::move(bursts);
    return true;
}

std::string burstsText(const std::vector<Burst>& bursts) {
    std::string out;
    for (const Burst& b : bursts) {
        out += (out.empty() ? "" : ", ") + floatText(b.at) + " " + std::to_string(b.count);
        if (b.every > 0.0f) out += " every " + floatText(b.every) + (b.times ? " x" + std::to_string(b.times) : std::string());
        if (b.chance != 100.0f) out += " " + floatText(b.chance) + "%";
    }
    return out.empty() ? "none" : out;
}

// "plane <point> <normal> [kill], sphere <middle> <radius> [kill], box <middle> <sides> [kill]", each point, normal and side three numbers;
// "none": no collider
bool parseColliders(std::string_view text, std::vector<Collider>& out) {
    std::vector<Collider> colliders;
    text = trim(text);
    for (bool more = text != "none"; more;) {
        const size_t comma = text.find(',');
        more = comma != std::string_view::npos;
        std::string_view one = trim(text.substr(0, comma));
        if (more) text = text.substr(comma + 1);
        Collider c;
        const std::string_view name = nextWord(one);
        const auto shape = std::find(std::begin(kColliderNames), std::end(kColliderNames), name);
        if (shape == std::end(kColliderNames)) return false;
        c.shape = static_cast<Collider::Shape>(shape - std::begin(kColliderNames));
        const int count = c.shape == Collider::Shape::Sphere ? 4 : 6;
        float v[6] = {};
        for (int i = 0; i < count; ++i)
            if (!parseOne(nextWord(one), v[i]) || !std::isfinite(v[i])) return false;
        c.at = {v[0], v[1], v[2]};
        c.size = {v[3], v[4], v[5]};
        if (c.shape == Collider::Shape::Plane && v[3] == 0.0f && v[4] == 0.0f && v[5] == 0.0f) return false; // no side to stay on
        if (c.shape != Collider::Shape::Plane && (v[3] < 0.0f || v[4] < 0.0f || v[5] < 0.0f)) return false;
        std::string_view word = nextWord(one);
        if (word == "kill") c.kill = true, word = nextWord(one);
        if (!word.empty() || !one.empty()) return false;
        colliders.push_back(c);
    }
    out = std::move(colliders);
    return true;
}

std::string collidersText(const std::vector<Collider>& colliders) {
    std::string out;
    for (const Collider& c : colliders) {
        out += (out.empty() ? "" : ", ") + std::string(kColliderNames[static_cast<size_t>(c.shape)]) + " ";
        writeFloats(out, &c.at.x, 3);
        out += " ";
        writeFloats(out, &c.size.x, c.shape == Collider::Shape::Sphere ? 1 : 3);
        if (c.kill) out += " kill";
    }
    return out.empty() ? "none" : out;
}

// "<value>" or "<at> <value> [ease], <at> <value> [ease] ..."
template <class V>
bool parseKeys(std::string_view text, std::vector<Key<V>>& out) {
    out.clear();
    V single{};
    text = trim(text);
    if (text.find(',') == std::string_view::npos && parseOne(text, single)) {
        out.push_back({0.0f, single, Ease::Linear});
        return true;
    }
    for (bool more = true; more;) {
        const size_t comma = text.find(',');
        more = comma != std::string_view::npos;
        std::string_view point = trim(text.substr(0, comma));
        if (more) text = text.substr(comma + 1);
        Key<V> key;
        if (!parseOne(nextWord(point), key.at) || !(key.at >= 0.0f && key.at <= 1.0f) || (!out.empty() && key.at <= out.back().at)) return false;
        if (!parseOne(nextWord(point), key.value)) return false;
        if (!point.empty()) {
            const auto ease = std::find(std::begin(kEaseNames), std::end(kEaseNames), point);
            if (ease == std::end(kEaseNames)) return false;
            key.ease = static_cast<Ease>(ease - std::begin(kEaseNames));
        }
        out.push_back(key);
    }
    return true;
}

template <class V>
bool parseTrack(std::string_view text, Track<V>& out) {
    const size_t bar = text.find('|');
    Track<V> track;
    if (!parseKeys(text.substr(0, bar), track.keys)) return false;
    if (bar != std::string_view::npos && !parseKeys(text.substr(bar + 1), track.to)) return false;
    out = std::move(track);
    return true;
}

template <class V>
std::string keysText(const std::vector<Key<V>>& keys) {
    if (keys.empty()) return oneText(V{});
    if (keys.size() == 1 && keys[0].at == 0.0f) return oneText(keys[0].value);
    std::string out;
    for (const Key<V>& key : keys) {
        if (!out.empty()) out += ", ";
        out += floatText(key.at) + " " + oneText(key.value);
        if (key.ease != Ease::Linear) out += std::string(" ") + kEaseNames[static_cast<size_t>(key.ease)];
    }
    return out;
}

template <class V>
std::string trackText(const Track<V>& track) {
    return keysText(track.keys) + (track.to.empty() ? std::string() : " | " + keysText(track.to));
}

// The place between two points, and which: the segment a curve is in at `at`
template <class V, class Mix>
V sampleKeys(const std::vector<Key<V>>& keys, float at, Mix&& mix) {
    if (keys.empty()) return V{};
    if (at < keys[0].at) return keys[0].value;
    for (size_t i = 1; i < keys.size(); ++i) {
        const Key<V>&from = keys[i - 1], &to = keys[i];
        if (at < to.at) return mix(from.value, to.value, eased(from.ease, (at - from.at) / (to.at - from.at)));
    }
    return keys.back().value;
}

float mixFloat(float a, float b, float t) { return a + (b - a) * t; }
Color mixOne(Color a, Color b, float t) { return Color{mixColor(a, b, t)}; }

// What the game can use as written (Sim.cpp, Particle.hlsl, render::particleSoftFlags). Speed, gravity, drag and spin may be anything: below 0
// they turn around
struct Range {
    std::string_view key;
    float lo, hi;
};
constexpr float kNoLimit = std::numeric_limits<float>::infinity();
constexpr Range kRanges[] = {
    {"count", 0.0f, static_cast<float>(kMaxParticles)}, {"rate", 0.0f, kNoLimit}, {"rateOverTime", 0.0f, kNoLimit}, {"distance", 0.0f, kNoLimit}, {"duration", 0.01f, kNoLimit},
    {"prewarm", 0.0f, kMaxPrewarm}, {"noiseSize", 0.01f, kNoLimit}, {"bounce", 0.0f, 1.0f}, {"friction", 0.0f, 1.0f}, {"hitLoss", 0.0f, 1.0f}, {"delay", 0.0f, kNoLimit}, {"lifetime", 0.01f, kNoLimit}, {"lifetimeRandom", 0.0f, 1.0f},
    {"radius", 0.0f, kNoLimit}, {"arc", 0.0f, 360.0f}, {"shell", 0.0f, 1.0f}, {"spread", 0.0f, 1.0f}, {"speedRandom", 0.0f, 1.0f}, {"size", 0.0f, kNoLimit}, {"aspect", 0.0f, kNoLimit}, {"softness", 0.0f, 1.0f},
    {"speedRange", 0.001f, kNoLimit}, {"sizeBySpeed", 0.0f, kNoLimit},
    {"softDepth", 0.0f, 65.5f}, {"stretch", 0.0f, kNoLimit}, {"beamNoise", 0.0f, kNoLimit}, {"beamParts", 1.0f, 64.0f}, {"columns", 1.0f, 64.0f}, {"rows", 1.0f, 64.0f},
    {"fps", 0.0f, kNoLimit}, {"pictureLength", 0.0f, kNoLimit}, {"distortRing", 0.0f, 1.0f}, {"distortWobble", 0.0f, 1.0f}, {"light", 0.0f, kNoLimit}, {"lightRange", 0.0f, kNoLimit},
    {"sizeStart", 0.0f, kNoLimit}, {"sizeEnd", 0.0f, kNoLimit}, {"sizeKeys", 0.0f, kNoLimit}, // format 1
};

// Why the game can't use these values of a line as written, empty when it can
std::string rangeProblem(std::string_view key, std::string_view text, const std::vector<float>& values, bool whole = false) {
    const std::string shown = std::string(key) + " " + std::string(text);
    if (std::any_of(values.begin(), values.end(), [](float v) { return !std::isfinite(v); })) return shown + " is not a finite number";
    for (const Range& r : kRanges) {
        if (r.key != key || std::all_of(values.begin(), values.end(), [&](float v) { return v >= r.lo && v <= r.hi; })) continue;
        if (r.hi == kNoLimit) return shown + " is out of range (" + floatText(r.lo) + " or more)";
        return shown + " is out of range (" + floatText(r.lo) + " to " + (whole ? std::to_string(static_cast<uint32_t>(r.hi)) : floatText(r.hi)) + ")";
    }
    return {};
}

std::string rangeProblem(const Emitter& emitter, const Field& field, std::string_view text) {
    const void* p = at(emitter, field);
    std::vector<float> values;
    switch (field.kind) {
    case Kind::UInt: { // from the text: the field holds only the low 32 bits of a bigger number
        unsigned long long x = 0;
        std::from_chars(text.data(), text.data() + text.size(), x);
        if (emitter.gpu == YesNo::Yes && std::string_view(field.key) == "count" && x <= kMaxGpuCount) return {};
        values.push_back(static_cast<float>(x));
        break;
    }
    case Kind::Float: values.push_back(*static_cast<const float*>(p)); break;
    case Kind::Vec3: {
        const Vec3 v = *static_cast<const Vec3*>(p);
        values = {v.x, v.y, v.z};
        break;
    }
    case Kind::Curve:
        for (const CurveKey& key : static_cast<const Curve*>(p)->keys) values.push_back(key.value);
        for (const CurveKey& key : static_cast<const Curve*>(p)->to) values.push_back(key.value);
        break;
    case Kind::Gradient:
    case Kind::Text:
    case Kind::Bursts:
    case Kind::Colliders:
    case Kind::Graph:
    case Kind::Choice: return {};
    }
    return rangeProblem(field.key, text, values, field.kind == Kind::UInt);
}

// ---------------------------------------------------------------- Format 1: the look was a start value, keys between, and an end value

struct Old {
    float sizeStart = 0.25f, sizeEnd = 0.05f;
    std::vector<CurveKey> sizeKeys;
    Color colorStart = Color::rgb(255, 220, 140), colorEnd = Color::rgb(255, 80, 20, 0);
    std::vector<ColorKey> colorKeys;
};

// "<at> <value> <at> <value> ...", places above 0 and below 1
template <class V>
bool parseOldKeys(std::string_view text, std::vector<Key<V>>& out) {
    std::vector<Key<V>> keys;
    for (std::string_view rest = trim(text); !rest.empty();) {
        Key<V> key;
        if (!parseOne(nextWord(rest), key.at) || !(key.at > (keys.empty() ? 0.0f : keys.back().at) && key.at < 1.0f) || !parseOne(nextWord(rest), key.value)) return false;
        keys.push_back(key);
    }
    out = std::move(keys);
    return true;
}

template <class V>
Track<V> joined(V start, const std::vector<Key<V>>& keys, V end) {
    if (keys.empty() && start == end) return Track<V>(start);
    Track<V> track(start);
    track.keys.insert(track.keys.end(), keys.begin(), keys.end());
    track.keys.push_back({1.0f, end, Ease::Linear});
    return track;
}

// One line of format 1 that format 2 writes differently. Nothing: not such a line; false: a bad value
std::optional<bool> parseOld(Old& old, Emitter& emitter, std::string_view key, std::string_view value, std::string& range) {
    std::vector<float> values;
    bool ok = false;
    if (key == "sizeStart" || key == "sizeEnd") {
        float& v = key == "sizeStart" ? old.sizeStart : old.sizeEnd;
        ok = parseOne(value, v);
        values.push_back(v);
    } else if (key == "sizeKeys") {
        ok = parseOldKeys(value, old.sizeKeys);
        for (const CurveKey& k : old.sizeKeys) values.push_back(k.value);
    } else if (key == "colorStart" || key == "colorEnd") ok = parseColor(value, key == "colorStart" ? old.colorStart : old.colorEnd);
    else if (key == "colorKeys") ok = parseOldKeys(value, old.colorKeys);
    else if (key == "additive") {
        const bool on = value == "true" || value == "1";
        ok = on || value == "false" || value == "0";
        if (ok) emitter.blend = on ? Blend::Add : Blend::Alpha;
    } else return std::nullopt;
    if (ok) range = rangeProblem(key, value, values);
    return ok;
}

// "<value> * <param>" cut in two; param is empty without one
std::string_view cutParam(std::string_view text, std::string_view& param) {
    const size_t star = text.rfind('*');
    param = {};
    if (star == std::string_view::npos) return text;
    param = trim(text.substr(star + 1));
    return trim(text.substr(0, star));
}

bool parseParam(std::string_view text, Param& out) {
    out = {};
    std::string_view rest = trim(text);
    out.name = std::string(nextWord(rest));
    if (!validName(out.name)) return false;
    if (!rest.empty() && rest[0] == '#') {
        out.isColor = true;
        return parseColor(rest, out.color);
    }
    float v[3];
    if (parseFloats(rest, v, 3)) {
        out.value = v[0], out.lo = v[1], out.hi = v[2];
        return out.lo <= out.hi;
    }
    return parseFloats(rest, &out.value, 1);
}

std::string paramText(const Param& p) {
    if (p.isColor) return p.name + " " + colorText(p.color);
    return p.name + " " + floatText(p.value) + (p.lo < p.hi ? " " + floatText(p.lo) + " " + floatText(p.hi) : std::string());
}

Color multiply(Color a, Color b) {
    const auto ch = [](uint8_t x, uint8_t y) { return static_cast<uint8_t>((static_cast<uint32_t>(x) * y + 127u) / 255u); };
    return Color::rgb(ch(a.r(), b.r()), ch(a.g(), b.g()), ch(a.b(), b.b()), ch(a.a(), b.a()));
}

} // namespace

const std::vector<Field>& fields() {
    // The order of the lines in a file and of the rows in an inspector
    static const std::vector<Field> list = {
        MKFX_FIELD(from, Text, "Played by", "Another emitter: this one plays at each of its particles instead of with the effect", "Emission", 0, 0, false),
        MKFX_CHOICE_IF(when, "When", "The moment of the other emitter's particles that plays this one", "Emission", "from", "birth", "death", "collision"),
        MKFX_CHOICE(gpu, "GPU particles", "Moved by the graphics card, for thousands of particles (up to 262144). View only: they bounce off what the camera sees, and play no other emitters", "Emission", "no", "yes"),
        MKFX_FIELD(count, UInt, "Count", "Particles at full strength", "Emission", 0, 512, true),
        MKFX_FIELD(delay, Float, "Delay", "Starts this long after the effect (s)", "Emission", 0, 5, false),
        MKFX_FIELD(rate, Float, "Rate", "Particles per second while it runs", "Emission", 0, 200, false),
        MKFX_FIELD_IF(rateOverTime, Curve, "Rate over time", "The rate times this, from the start of the duration to its end (1: as it is)", "Emission", 0, 2, false, "rate"),
        MKFX_FIELD(bursts, Bursts, "Bursts", "More particles at a time: seconds and count, like 0.2 10, 0.5 20. Again: 0.2 10 every 0.1 x5. By chance: 0.2 10 50%", "Emission", 0, 0, false),
        MKFX_FIELD(distance, Float, "Per meter", "Particles per meter the effect moves", "Emission", 0, 20, false),
        MKFX_FIELD(duration, Float, "Duration", "How long rate, bursts and per meter run (s)", "Emission", 0.05f, 10, false),
        MKFX_CHOICE(loop, "Loop", "Starts again after its duration until the game stops it. An effect the game doesn't hold plays once", "Emission", "no", "yes"),
        MKFX_FIELD(prewarm, Float, "Prewarm", "Starts as if it had been running this long (s)", "Emission", 0, 10, false),
        MKFX_FIELD(lifetime, Float, "Lifetime", "Lifetime (s)", "Emission", 0.02f, 5.0f, true),
        MKFX_FIELD(lifetimeRandom, Float, "Lifetime random", "Lifetime random part (0 to 1)", "Emission", 0, 1, false),
        MKFX_CHOICE(shape, "Shape", "Where particles start", "Emission", "sphere", "cone", "box", "ring", "edge", "mesh"),
        MKFX_FIELD(radius, Float, "Radius", "Size of the sphere, the cone's disc or the ring (m)", "Emission", 0, 5, false),
        MKFX_FIELD_IF(shapeSize, Vec3, "Shape size", "Sides of the box, or the edge from end to end (m)", "Emission", 0, 10, false, "shape"),
        MKFX_FIELD_IF(shapeMesh, Text, "Shape model", "The model whose surface particles start on (a file under assets)", "Emission", 0, 0, false, "shape", "mesh"),
        MKFX_FIELD(direction, Vec3, "Direction", "Main direction", "Emission", -1, 1, false),
        MKFX_FIELD(spread, Float, "Spread", "Spread (0 straight, 1 every way)", "Emission", 0, 1, false),
        MKFX_FIELD(offset, Vec3, "Offset", "Where this emitter is, from the effect's place (m)", "Emission", -20, 20, false),
        MKFX_FIELD(arc, Float, "Arc", "Degrees around the main direction that particles start in (sphere, cone, ring)", "Emission", 0, 360, false),
        MKFX_FIELD(shell, Float, "Shell", "0: anywhere inside the sphere or the cone's disc. 1: only on its surface or rim", "Emission", 0, 1, false),
        MKFX_FIELD(speed, Float, "Speed", "Speed (m/s)", "Motion", 0, 30, false),
        MKFX_FIELD(speedRandom, Float, "Speed random", "Speed random part (0 to 1)", "Motion", 0, 1, false),
        MKFX_FIELD(speedScale, Curve, "Speed over life", "Share of its velocity that moves a particle: 1 all of it, 0 it stands still", "Motion", 0, 2, false),
        MKFX_FIELD(orbit, Curve, "Orbit", "Turns per second around the main direction (below 0: the other way)", "Motion", -3, 3, false),
        MKFX_FIELD(radial, Curve, "Radial speed", "Moves away from the emitter's place (m/s, below 0: toward it)", "Motion", -10, 10, false),
        MKFX_FIELD(gravity, Curve, "Gravity", "Gravity (m/s2, down)", "Motion", -20, 30, false),
        MKFX_FIELD(drag, Curve, "Drag", "Drag (1/s)", "Motion", 0, 10, false),
        MKFX_CHOICE(space, "Space", "World: particles stay where they are when the effect moves. Local: they move and turn with it", "Motion", "world", "local"),
        MKFX_FIELD(inherit, Float, "Inherit velocity", "Share of the effect's own velocity its particles start with", "Motion", 0, 1, false),
        MKFX_FIELD(wind, Vec3, "Wind", "Moving air (m/s): drag pulls particles along with it", "Motion", -20, 20, false),
        MKFX_FIELD(vortex, Float, "Vortex", "Push around the main direction (m/s2, below 0: the other way)", "Motion", -30, 30, false),
        MKFX_FIELD(attract, Float, "Attract", "Pull to a point (m/s2, below 0: away from it)", "Motion", -30, 30, false),
        MKFX_FIELD_IF(attractTo, Vec3, "Attract to", "The point, from the effect's place (m)", "Motion", -10, 10, false, "attract"),
        MKFX_FIELD(noise, Float, "Turbulence", "Swirling push (m/s2)", "Motion", 0, 30, false),
        MKFX_FIELD_IF(noiseSize, Float, "Swirl size", "How far apart the swirls are (m)", "Motion", 0.1f, 5, false, "noise"),
        MKFX_FIELD_IF(noiseSpeed, Float, "Swirl speed", "How fast the swirls change", "Motion", 0, 3, false, "noise"),
        MKFX_CHOICE(collide, "Collide", "What particles bounce off: a floor under the effect, or the world as the game gives it (view only)", "Motion", "none", "floor", "world"),
        MKFX_FIELD_IF(floor, Float, "Floor height", "The floor's height above the effect (m)", "Motion", -5, 5, false, "collide", "floor"),
        MKFX_FIELD_IF(bounce, Float, "Bounce", "Speed left after a hit (0 to 1)", "Motion", 0, 1, false, "collide"),
        MKFX_FIELD_IF(friction, Float, "Friction", "Speed along the surface lost at a hit (0 to 1)", "Motion", 0, 1, false, "collide"),
        MKFX_FIELD_IF(hitLoss, Float, "Life lost at a hit", "Share of its lifetime a particle loses at a hit (1: it is gone)", "Motion", 0, 1, false, "collide"),
        MKFX_FIELD(colliders, Colliders, "Colliders", "Planes, spheres and boxes in the way, from the effect's place: particles bounce off them, or are gone where they touch one", "Motion", 0, 0, false),
        MKFX_FIELD(graph, Graph, "Node graph", "Your own behavior for its particles, made of nodes: forces, paths, sizes and colors. It works on top of the settings", "Motion", 0, 0, false),
        MKFX_CHOICE(draw, "Draw as", "Sprite: faces the camera. Stretched: along its way. Ribbon: a band through the particles in the order they were born. Beam: a line to a point. Mesh: a model. Distortion: bends the picture behind it", "Look", "sprite", "stretched", "ribbon", "beam", "mesh", "distortion"),
        MKFX_CHOICE_IF(facing, "Facing", "Camera: it turns to the viewer. Flat: it lies across the main direction, on the ground for one that points up", "Look", nullptr, "camera", "flat"),
        MKFX_FIELD_IF(stretch, Float, "Stretch", "As long as the way of this time (s)", "Look", 0, 0.3f, false, "draw", "stretched"),
        MKFX_FIELD_IF(beamTo, Vec3, "Beam to", "Where the beam ends, from the effect's place (m). A game can aim it", "Look", -10, 10, false, "draw", "beam"),
        MKFX_FIELD_IF(beamNoise, Float, "Beam jitter", "How far the beam strays from its line (m)", "Look", 0, 1, false, "draw", "beam"),
        MKFX_FIELD_IF(beamParts, UInt, "Beam parts", "Pieces of the beam: more follow the jitter closer", "Look", 1, 64, false, "draw", "beam"),
        MKFX_FIELD_IF(model, Text, "Model", "The model each particle is (a file under assets). Size 1 is as big as it is", "Look", 0, 0, false, "draw", "mesh"),
        MKFX_CHOICE_AS(orient, "Orientation", "Tumbling: each turns about an axis of its own. Fixed: as the angle below says. Along its way: the model's up points where it moves", "Look", "draw", "mesh", "tumble", "fixed", "velocity"),
        MKFX_FIELD_IF(meshAngle, Vec3, "Model angle", "Degrees the model is turned by about X, then Y, then Z", "Look", -180, 180, false, "draw", "mesh"),
        MKFX_FIELD_IF(distort, Float, "Bend", "How far it bends the picture (share of the screen's height, below 0: inward)", "Look", -0.1f, 0.1f, false, "draw", "distortion"),
        MKFX_FIELD_IF(distortRing, Float, "Ring", "0: the whole disc, else a ring this share of its radius wide", "Look", 0, 1, false, "draw", "distortion"),
        MKFX_FIELD_IF(distortWobble, Float, "Wobble", "Ripples instead of an even push, like hot air (0 to 1)", "Look", 0, 1, false, "draw", "distortion"),
        MKFX_FIELD(texture, Text, "Picture", "An image (PNG under assets) instead of a round spot", "Look", 0, 0, false),
        MKFX_FIELD_IF(columns, UInt, "Columns", "Cells of a flipbook beside each other", "Look", 1, 16, false, "texture"),
        MKFX_FIELD_IF(rows, UInt, "Rows", "Cells of a flipbook below each other", "Look", 1, 16, false, "texture"),
        MKFX_FIELD_IF(fps, Float, "Cells per second", "0: all cells once over the particle's life", "Look", 0, 60, false, "texture"),
        MKFX_CHOICE_IF(frameBlend, "Blend cells", "Each cell fades into the next one", "Look", "texture", "no", "yes"),
        MKFX_CHOICE_IF(frameStart, "First cell", "Every particle starts at the first cell, or each at another one", "Look", "texture", "first", "random"),
        MKFX_FIELD(pictureLength, Float, "Picture length", "Ribbons and beams: length of one picture along them (m, 0: one over all)", "Look", 0, 5, false),
        MKFX_CHOICE(lit, "Lit", "Lit by the sun, the sky and point lights, like smoke; no: it shines by itself", "Look", "no", "yes"),
        MKFX_FIELD(shader, Text, "Shader", "A shader of the project: assets/shaders/<name>.particle.hlsl", "Look", 0, 0, false),
        MKFX_FIELD(size, Curve, "Size", "Size (m)", "Look", 0, 3, false),
        MKFX_FIELD_IF(aspect, Curve, "Height", "A sprite's height: its size (the width) times this. 1: as high as wide", "Look", 0, 4, false, "draw", "sprite"),
        MKFX_FIELD(color, Gradient, "Color", "Color and opacity", "Look", 0, 1, false),
        MKFX_FIELD(softness, Float, "Softness", "Edge softness (0 to 1)", "Look", 0, 1, false),
        MKFX_FIELD(softDepth, Float, "Soft depth", "Soft depth fade (m, 0: hard where it meets a surface)", "Look", 0, 2, false),
        MKFX_FIELD(spin, Curve, "Spin", "Spin (turns per second, random sign)", "Look", 0, 5, false),
        MKFX_CHOICE(upright, "Upright", "Particles start the way their picture or model is drawn, like a flame; no: each is turned by chance", "Look", "no", "yes"),
        MKFX_FIELD_IF(angle, Float, "Start angle", "How far an upright picture is turned at its birth (degrees)", "Look", -180, 180, false, "upright"),
        MKFX_FIELD(sizeBySpeed, Curve, "Size by speed", "Size times this, from standing still (left) to the speed range (right)", "Look", 0, 3, false),
        MKFX_FIELD(colorBySpeed, Gradient, "Color by speed", "Color times this, from standing still (left) to the speed range (right)", "Look", 0, 1, false),
        MKFX_FIELD(speedRange, Float, "Speed range", "The speed at which size and color by speed reach their right end (m/s)", "Look", 0.5f, 30, false),
        MKFX_CHOICE(blend, "Blend", "How particles mix with what is behind them: add glows, alpha covers, multiply darkens", "Look", "add", "alpha", "multiply"),
        MKFX_CHOICE(sort, "Sort", "What is in front: the ones born later, or the ones nearer to the camera", "Look", "birth", "distance"),
        MKFX_FIELD(light, Float, "Gives light", "Each particle lights what is around it in its color (0: no). The game takes the strongest ones", "Look", 0, 5, false),
        MKFX_FIELD_IF(lightRange, Float, "Light range", "How far the light reaches (m)", "Look", 0.1f, 15, false, "light"),
    };
    return list;
}

const Field* findField(std::string_view key) {
    for (const Field& f : fields())
        if (key == f.key) return &f;
    return nullptr;
}

bool shown(const Emitter& emitter, const Field& field) {
    if (!field.showIf) return true;
    // Bounce, friction and the life lost are the colliders' too
    if (!emitter.colliders.empty() && std::string_view(field.showIf) == "collide" && std::string_view(field.key) != "floor") return true;
    static const Emitter defaults;
    const Field* by = findField(field.showIf);
    const std::string value = formatValue(emitter, *by);
    return field.showAs ? value == field.showAs : value != formatValue(defaults, *by);
}

uint32_t burstFirings(const Burst& burst, float duration) {
    if (!(burst.at <= duration)) return 0;
    if (!(burst.every > 0.0f)) return 1;
    // The first one even at the very end, the later ones only before it (the next round starts there)
    const double more = std::ceil((static_cast<double>(duration) - 1e-5 - static_cast<double>(burst.at)) / static_cast<double>(burst.every)) - 1.0;
    const auto count = static_cast<uint32_t>(std::clamp(more, 0.0, 4.0e9)) + 1u;
    return burst.times ? std::min(count, burst.times) : count;
}

RateSlices::RateSlices(float duration) : m_round(std::max(static_cast<double>(duration), 0.01)) {
    width = m_round / std::ceil(m_round / std::max(m_round / 256.0, 0.001) - 1e-9);
}

float RateSlices::factor(const Curve& curve, double seconds, float mix) const {
    const double slice = std::floor((seconds + 1e-9) / width);
    return std::max(sample(curve, static_cast<float>(std::min((slice + 0.5) * width / m_round, 1.0)), mix), 0.0f);
}

float rateMean(const Emitter& emitter) {
    float sum = 0.0f;
    for (int i = 0; i < 64; ++i) sum += std::max(sample(emitter.rateOverTime, (static_cast<float>(i) + 0.5f) / 64.0f, 0.5f), 0.0f);
    return sum / 64.0f;
}

int sourceOf(const Effect& effect, size_t emitter) {
    const auto parent = [&](size_t i) {
        const std::string& from = effect.emitters[i].from;
        for (size_t k = 0; !from.empty() && k < effect.emitters.size(); ++k)
            if (effect.emitters[k].name == from) return static_cast<int>(k);
        return -1;
    };
    const int source = parent(emitter);
    int at = source;
    for (size_t steps = 0; at >= 0; ++steps) { // up to an emitter the effect plays; longer than there are emitters: a circle
        if (steps >= effect.emitters.size()) return -1;
        if (effect.emitters[static_cast<size_t>(at)].from.empty()) return source;
        at = parent(static_cast<size_t>(at));
    }
    return -1;
}

bool sourceMissing(const Effect& effect, size_t emitter) { return !effect.emitters[emitter].from.empty() && sourceOf(effect, emitter) < 0; }

void renameEmitter(Effect& effect, size_t emitter, const std::string& name) {
    const std::string before = std::exchange(effect.emitters[emitter].name, name);
    for (Emitter& e : effect.emitters)
        if (e.from == before) e.from = name;
}

const char* gpuProblem(const Effect& effect, size_t emitter) {
    const Emitter& e = effect.emitters[emitter];
    if (e.gpu != YesNo::Yes) return nullptr;
    if (!e.from.empty()) return "it is played by another emitter";
    for (const Emitter& other : effect.emitters)
        if (other.from == e.name) return "its particles play another emitter";
    if (e.draw != Draw::Sprite && e.draw != Draw::Stretched) return "only sprites and stretched particles can be drawn there";
    if (e.shape == Shape::Mesh) return "particles can't start on a model there";
    if (e.prewarm > 0.0f) return "it has a prewarm";
    if (e.light > 0.0f) return "its particles give light";
    if (e.sort == Sort::Distance) return "it is sorted by distance";
    if (e.facing == Facing::Flat && e.draw == Draw::Sprite) return "its particles lie flat";
    if (e.draw == Draw::Sprite && hasHeight(e)) return "its sprites have a height of their own";
    if (!e.colliders.empty()) return "it has colliders";
    const Emitter plain;
    if (e.angle != 0.0f && e.upright == YesNo::Yes) return "it has a start angle";
    if (!(e.sizeBySpeed == plain.sizeBySpeed) || !(e.colorBySpeed == plain.colorBySpeed)) return "it changes size or color by speed";
    if (!(e.offset == plain.offset) || e.arc != plain.arc || e.shell != plain.shell) return "it has an offset, an arc or a shell";
    if (!(e.speedScale == plain.speedScale) || !(e.orbit == plain.orbit) || !(e.radial == plain.radial)) return "it has a speed over life, an orbit or a radial speed";
    return nullptr;
}

bool hasHeight(const Emitter& e) { return !e.aspect.keys.empty() && !(e.aspect.constant() && e.aspect.keys[0].value == 1.0f); }

bool hasLook(const Emitter& e) {
    return e.draw != Draw::Sprite || hasHeight(e) || e.facing == Facing::Flat || !e.texture.empty() || e.lit == YesNo::Yes || !e.shader.empty() || e.blend == Blend::Multiply;
}

std::vector<UsedFile> usedFiles(const Effect& effect) {
    std::vector<UsedFile> out;
    const auto add = [&](const std::string& file, size_t emitter, const char* field) {
        if (!file.empty() && std::none_of(out.begin(), out.end(), [&](const UsedFile& u) { return u.file == file; })) out.push_back({file, emitter, field});
    };
    for (size_t i = 0; i < effect.emitters.size(); ++i) {
        const Emitter& e = effect.emitters[i];
        if (e.shape == Shape::Mesh) add(e.shapeMesh, i, "shapeMesh");
        if (e.draw == Draw::Mesh) add(e.model, i, "model");
        else if (e.draw != Draw::Distortion) {
            add(e.texture, i, "texture");
            if (!e.shader.empty()) add("shaders/" + e.shader + kShaderSuffix, i, "shader");
        }
    }
    return out;
}

bool bindable(const Field& field, bool colorParam) {
    if (colorParam) return field.kind == Kind::Gradient;
    return field.kind == Kind::UInt || field.kind == Kind::Float || field.kind == Kind::Curve;
}

float eased(Ease ease, float t) {
    switch (ease) {
    case Ease::Linear: return t;
    case Ease::Smooth: return t * t * (3.0f - 2.0f * t);
    case Ease::In: return t * t;
    case Ease::Out: return 1.0f - (1.0f - t) * (1.0f - t);
    case Ease::Hold: return 0.0f;
    }
    return t;
}

uint32_t mixColor(Color a, Color b, float t) {
    auto ch = [&](uint32_t shift) {
        const float x = static_cast<float>((a.value >> shift) & 0xFF), y = static_cast<float>((b.value >> shift) & 0xFF);
        return static_cast<uint32_t>(x + (y - x) * t + 0.5f) << shift;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

float sample(const std::vector<CurveKey>& keys, float at) { return sampleKeys(keys, at, mixFloat); }
Color sample(const std::vector<ColorKey>& keys, float at) { return sampleKeys(keys, at, mixOne); }
float sample(const Curve& curve, float at, float mix) {
    const float a = sample(curve.keys, at);
    return curve.to.empty() ? a : mixFloat(a, sample(curve.to, at), mix);
}
Color sample(const Gradient& gradient, float at, float mix) {
    const Color a = sample(gradient.keys, at);
    return gradient.to.empty() ? a : mixOne(a, sample(gradient.to, at), mix);
}

const Param* findParam(const Effect& effect, std::string_view name) {
    for (const Param& p : effect.params)
        if (p.name == name) return &p;
    return nullptr;
}

const std::string* boundParam(const Emitter& emitter, std::string_view field) {
    for (const Binding& b : emitter.bindings)
        if (b.field == field) return &b.param;
    return nullptr;
}

void bindParam(Emitter& emitter, std::string_view field, std::string_view param) {
    std::erase_if(emitter.bindings, [&](const Binding& b) { return b.field == field; });
    if (param.empty()) return;
    emitter.bindings.push_back({std::string(field), std::string(param)});
    // In the order of the fields, so that two emitters with the same bindings are equal however they were made
    const auto place = [](const Binding& b) { return findField(b.field); };
    std::stable_sort(emitter.bindings.begin(), emitter.bindings.end(), [&](const Binding& a, const Binding& b) { return place(a) < place(b); });
}

Emitter resolved(const Emitter& emitter, const std::vector<Param>& params) {
    Emitter out = emitter;
    out.bindings.clear();
    out.graph = {};
    for (const Binding& b : emitter.bindings) {
        const Field* field = findField(b.field);
        const auto param = std::find_if(params.begin(), params.end(), [&](const Param& p) { return p.name == b.param; });
        if (!field || param == params.end() || !bindable(*field, param->isColor)) continue;
        void* p = at(out, *field);
        const float by = param->value;
        switch (field->kind) {
        case Kind::UInt: {
            uint32_t& v = *static_cast<uint32_t*>(p);
            v = static_cast<uint32_t>(std::clamp(static_cast<float>(v) * by + 0.5f, 0.0f, static_cast<float>(kMaxGpuCount)));
            break;
        }
        case Kind::Float: *static_cast<float*>(p) *= by; break;
        case Kind::Curve:
            for (std::vector<CurveKey>* keys : {&static_cast<Curve*>(p)->keys, &static_cast<Curve*>(p)->to})
                for (CurveKey& key : *keys) key.value *= by;
            break;
        case Kind::Gradient:
            for (std::vector<ColorKey>* keys : {&static_cast<Gradient*>(p)->keys, &static_cast<Gradient*>(p)->to})
                for (ColorKey& key : *keys) key.value = multiply(key.value, param->color);
            break;
        case Kind::Vec3:
        case Kind::Text:
        case Kind::Bursts:
        case Kind::Colliders:
        case Kind::Graph:
        case Kind::Choice: break;
        }
    }
    return out;
}

std::string formatValue(const Emitter& emitter, const Field& field) {
    const void* p = at(emitter, field);
    std::string out;
    switch (field.kind) {
    case Kind::UInt: out = std::to_string(*static_cast<const uint32_t*>(p)); break;
    case Kind::Float: writeFloats(out, static_cast<const float*>(p), 1); break;
    case Kind::Vec3: writeFloats(out, &static_cast<const Vec3*>(p)->x, 3); break;
    case Kind::Curve: out = trackText(*static_cast<const Curve*>(p)); break;
    case Kind::Gradient: out = trackText(*static_cast<const Gradient*>(p)); break;
    case Kind::Text: out = static_cast<const std::string*>(p)->empty() ? "none" : *static_cast<const std::string*>(p); break;
    case Kind::Bursts: out = burstsText(*static_cast<const std::vector<Burst>*>(p)); break;
    case Kind::Colliders: out = collidersText(*static_cast<const std::vector<Collider>*>(p)); break;
    case Kind::Graph: {
        const std::string lines = writeGraph(*static_cast<const Graph*>(p));
        out = lines.empty() ? "none" : lines.substr(0, lines.size() - 1);
        break;
    }
    case Kind::Choice: out = field.choices[std::min<size_t>(*static_cast<const uint32_t*>(p), field.choices.size() - 1)]; break;
    }
    if (const std::string* param = boundParam(emitter, field.key)) out += " * " + *param;
    return out;
}

bool parseValue(Emitter& emitter, const Field& field, std::string_view text) {
    if (field.kind == Kind::Text) { // the whole rest of the line: a file name may hold anything
        const std::string_view t = trim(text);
        *static_cast<std::string*>(at(emitter, field)) = t == "none" ? std::string() : std::string(t);
        return !t.empty();
    }
    if (field.kind == Kind::Graph) {
        Graph graph;
        const bool ok = trim(text) == "none" || readGraph(graph, text);
        if (ok) *static_cast<Graph*>(at(emitter, field)) = std::move(graph);
        return ok;
    }
    std::string_view param;
    const std::string_view value = cutParam(trim(text), param);
    if (value.size() != trim(text).size() && (!validName(param) || (!bindable(field, false) && !bindable(field, true)))) return false;
    void* p = at(emitter, field);
    bool ok = false;
    switch (field.kind) {
    case Kind::UInt: ok = parseUInt(value, *static_cast<uint32_t*>(p)); break;
    case Kind::Float: {
        float v = 0.0f;
        if ((ok = parseOne(value, v))) *static_cast<float*>(p) = v;
        break;
    }
    case Kind::Vec3: {
        float v[3];
        if ((ok = parseFloats(value, v, 3))) *static_cast<Vec3*>(p) = Vec3{v[0], v[1], v[2]};
        break;
    }
    case Kind::Curve: ok = parseTrack(value, *static_cast<Curve*>(p)); break;
    case Kind::Gradient: ok = parseTrack(value, *static_cast<Gradient*>(p)); break;
    case Kind::Bursts: ok = parseBursts(value, *static_cast<std::vector<Burst>*>(p)); break;
    case Kind::Colliders: ok = parseColliders(value, *static_cast<std::vector<Collider>*>(p)); break;
    case Kind::Graph:
    case Kind::Text: break; // above
    case Kind::Choice:
        for (size_t i = 0; i < field.choices.size(); ++i)
            if (value == field.choices[i]) *static_cast<uint32_t*>(p) = static_cast<uint32_t>(i), ok = true;
        break;
    }
    if (ok) bindParam(emitter, field.key, param);
    return ok;
}

std::string formatCurve(const Curve& curve) { return trackText(curve); }
std::string formatGradient(const Gradient& gradient) { return trackText(gradient); }
bool parseCurve(std::string_view text, Curve& curve) { return parseTrack(text, curve); }
bool parseGradient(std::string_view text, Gradient& gradient) { return parseTrack(text, gradient); }

uint32_t versionOf(std::string_view text) {
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size());
        std::string_view line = trim(text.substr(start, end - start));
        start = end + 1;
        if (line.empty() || line[0] == '#') continue;
        if (line.substr(0, 8) != "@format ") return 1;
        line = trim(line.substr(8));
        nextWord(line);
        uint32_t version = 1;
        parseUInt(line, version);
        return version;
    }
    return 1;
}

constexpr std::string_view kHeaderStart = "# MealKit particle effect"; // kHeader and what older versions wrote there: not a comment of the user

namespace {

constexpr int kMaxBases = 16; // one after another

std::vector<std::string> splitWords(std::string_view text) {
    std::vector<std::string> words;
    for (std::string_view rest = trim(text); !rest.empty();) words.emplace_back(nextWord(rest));
    return words;
}

Emitter* findEmitter(Effect& effect, std::string_view name) {
    const auto it = std::find_if(effect.emitters.begin(), effect.emitters.end(), [&](const Emitter& e) { return e.name == name; });
    return it == effect.emitters.end() ? nullptr : &*it;
}

bool parseAt(std::string_view text, Effect& effect, std::vector<Problem>* problems, std::vector<Problem>* outOfRange, const FindBase& findBase, int depth) {
    const auto report = [&](int line, std::string message) {
        if (problems) problems->push_back({line, std::move(message)});
    };
    const uint32_t version = versionOf(text);
    effect = {};
    effect.emitters.clear();
    std::vector<int> lineOf; // of each emitter
    std::vector<std::string> order;
    int orderLine = 0;
    std::string comment; // lines not given to the effect or an emitter yet
    const auto keepComment = [&](std::string& to) {
        to += comment;
        comment.clear();
    };
    Old old;
    if (version < 2) effect.emitters.emplace_back();
    struct Bound { // checked at the end: a param line may come after the emitter that uses it
        int line;
        const Field* field;
        std::string param;
    };
    std::vector<Bound> bound;
    size_t current = 0;                  // the emitter whose block this is
    std::vector<std::string> own;        // emitters and parameters with a line of their own ("e " and "p " before the name)
    bool blocks = false; // an emitter line was there
    bool inGraph = false; // and then a `graph` line
    const auto again = [&](const std::string& what) {
        const bool known = std::find(own.begin(), own.end(), what) != own.end();
        if (!known) own.push_back(what);
        return known;
    };
    size_t start = 0;
    int lineNo = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = trim(text.substr(start, end - start));
        start = end + 1;
        ++lineNo;
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (line.substr(0, kHeaderStart.size()) != kHeaderStart) comment += std::string(line) + "\n";
            continue;
        }
        if (version < 2 || line[0] == '@') keepComment(effect.comment);
        if (line[0] == '@') { // "@format effect 2" (engine core/TextFormat.h readFormatLine)
            std::string_view rest = trim(line.substr(1));
            if (nextWord(rest) != "format") {
                report(lineNo, "unknown line '" + std::string(line) + "'");
                continue;
            }
            const std::string_view kind = nextWord(rest);
            if (kind != kFormatKind) {
                report(lineNo, "this is a '" + std::string(kind) + "' file, not an effect");
                effect = {};
                return false;
            }
            if (version > kFormatVersion) report(lineNo, "format version " + std::to_string(version) + " is newer than this reads; only known keys are read");
            continue;
        }
        std::string_view value = line;
        const std::string_view key = nextWord(value);
        if (version >= 2 && key == "param") {
            keepComment(effect.comment);
            Param param;
            if (!parseParam(value, param)) report(lineNo, "bad parameter '" + std::string(value) + "' (a name, then a number and maybe its range, or a color; line ignored)");
            else if (again("p " + param.name)) report(lineNo, "a second parameter '" + param.name + "' (line ignored)");
            else if (const auto it = std::find_if(effect.params.begin(), effect.params.end(), [&](const Param& p) { return p.name == param.name; }); it != effect.params.end())
                *it = std::move(param); // the base has it
            else effect.params.push_back(std::move(param));
            continue;
        }
        if (version >= 2 && key == "base") {
            keepComment(effect.comment);
            if (!effect.base.empty() || !own.empty() || !validEffectName(value)) {
                report(lineNo, validEffectName(value) ? "`base` has to stand once, before parameters and emitters (line ignored)" : "'" + std::string(value) + "' can't name an effect (line ignored)");
                continue;
            }
            Effect base;
            std::string source;
            const std::string name(value);
            std::vector<Problem> inner;
            const bool read = findBase && depth < kMaxBases && findBase(name, source) && parseAt(source, base, &inner, nullptr, findBase, depth + 1);
            if (read && !(std::any_of(inner.begin(), inner.end(), [](const Problem& p) { return p.message.rfind("base ", 0) == 0; }))) {
                effect.params = std::move(base.params), effect.emitters = std::move(base.emitters);
                effect.priority = base.priority, effect.cap = base.cap, effect.reachFull = base.reachFull, effect.reachNone = base.reachNone;
                for (Emitter& e : effect.emitters) e.comment.clear(); // the base's to say
                lineOf.assign(effect.emitters.size(), lineNo);
            } else report(lineNo, "base '" + name + "' can't be read, or goes around in a circle");
            effect.base = name;
            continue;
        }
        if (version >= 2 && key == "tags") {
            keepComment(effect.comment);
            effect.tags = splitWords(value);
            continue;
        }
        if (version >= 2 && key == "drop") {
            keepComment(effect.comment);
            const std::string name(value);
            const auto it = std::find_if(effect.emitters.begin(), effect.emitters.end(), [&](const Emitter& e) { return e.name == name; });
            if (it == effect.emitters.end() || std::find(own.begin(), own.end(), "e " + name) != own.end()) {
                report(lineNo, "the base has no emitter '" + name + "' to drop");
                continue;
            }
            const size_t dropped = static_cast<size_t>(it - effect.emitters.begin());
            lineOf.erase(lineOf.begin() + static_cast<std::ptrdiff_t>(dropped));
            effect.emitters.erase(it);
            if (blocks && dropped < current) --current; // the lines below still belong to the emitter above (which can't be the dropped one: it has a block)
            continue;
        }
        if (version >= 2 && key == "order") {
            keepComment(effect.comment);
            order = splitWords(value);
            orderLine = lineNo;
            continue;
        }
        if (version >= 2 && (key == "priority" || key == "cap" || key == "reach")) { // effect lines
            keepComment(effect.comment);
            float v[2] = {};
            bool ok = false;
            if (key == "reach") {
                if ((ok = parseFloats(value, v, 2) && v[0] >= 0.0f && v[1] >= v[0] && std::isfinite(v[1]))) effect.reachFull = v[0], effect.reachNone = v[1];
            } else if (key == "cap") ok = parseUInt(value, effect.cap);
            else {
                const std::from_chars_result r = std::from_chars(value.data(), value.data() + value.size(), effect.priority);
                ok = r.ec == std::errc{} && r.ptr == value.data() + value.size();
            }
            if (!ok) report(lineNo, "bad value '" + std::string(value) + "' for " + std::string(key) + " (line ignored)");
            continue;
        }
        if (version >= 2 && key == "emitter") {
            inGraph = false;
            Emitter e;
            e.name = std::string(value);
            if (Emitter* known = findEmitter(effect, e.name); known && !again("e " + e.name)) { // the base's: the lines below change it
                keepComment(known->comment);
                current = static_cast<size_t>(known - effect.emitters.data());
                lineOf[current] = lineNo;
                blocks = true;
                continue;
            }
            if (!validName(e.name)) {
                report(lineNo, "'" + e.name + "' can't name an emitter (letters, digits, _ and -)");
                e.name = freeEmitterName(effect, "emitter");
            } else if (const std::string free = freeEmitterName(effect, e.name); free != e.name) {
                report(lineNo, "a second emitter '" + e.name + "' (read as " + free + ")");
                e.name = free;
            }
            keepComment(e.comment);
            if (std::find(own.begin(), own.end(), "e " + e.name) == own.end()) own.push_back("e " + e.name);
            effect.emitters.push_back(std::move(e));
            current = effect.emitters.size() - 1;
            lineOf.push_back(lineNo);
            blocks = true;
            continue;
        }
        if (version >= 2 && (!blocks || effect.emitters.empty())) {
            report(lineNo, "'" + std::string(key) + "' before the first emitter (line ignored)");
            continue;
        }
        Emitter& emitter = effect.emitters[current];
        keepComment(emitter.comment);
        std::string range;
        if (version < 2) {
            if (const std::optional<bool> ok = parseOld(old, emitter, key, value, range)) {
                if (!*ok) report(lineNo, "bad value '" + std::string(value) + "' for " + std::string(key) + " (line ignored)");
                else if (outOfRange && !range.empty()) outOfRange->push_back({lineNo, std::move(range)});
                continue;
            }
        }
        if (key == "graph" && value.empty()) { // its lines follow. It is the whole graph, also where the base has one
            emitter.graph = {};
            inGraph = true;
            continue;
        }
        if (inGraph && isGraphLine(line)) {
            if (std::string why; !readGraphLine(emitter.graph, line, &why)) report(lineNo, "graph: " + why + " (line ignored)");
            continue;
        }
        const Field* field = findField(key);
        if (!field) {
            report(lineNo, "unknown field '" + std::string(key) + "' (line ignored)");
            continue;
        }
        if (!parseValue(emitter, *field, value)) {
            report(lineNo, "bad value '" + std::string(value) + "' for " + field->key + " (line ignored)");
            continue;
        }
        if (const std::string* param = boundParam(emitter, field->key)) bound.push_back({lineNo, field, *param});
        if (outOfRange) {
            std::string_view param;
            range = rangeProblem(emitter, *field, cutParam(value, param));
            if (!range.empty()) outOfRange->push_back({lineNo, std::move(range)});
        }
    }
    keepComment(version < 2 || !blocks ? effect.comment : effect.emitters[current].comment);
    if (!order.empty()) { // the named ones first, in that order; others stay behind them as they were
        std::vector<Emitter> sorted;
        std::vector<int> lines;
        for (const std::string& name : order) {
            const auto it = std::find_if(effect.emitters.begin(), effect.emitters.end(), [&](const Emitter& e) { return e.name == name; });
            if (it == effect.emitters.end()) {
                report(orderLine, "no emitter '" + name + "' to put in order");
                continue;
            }
            lines.push_back(lineOf[static_cast<size_t>(it - effect.emitters.begin())]);
            sorted.push_back(std::move(*it));
            lineOf.erase(lineOf.begin() + (it - effect.emitters.begin()));
            effect.emitters.erase(it);
        }
        for (size_t i = 0; i < effect.emitters.size(); ++i) sorted.push_back(std::move(effect.emitters[i])), lines.push_back(lineOf[i]);
        effect.emitters = std::move(sorted);
        lineOf = std::move(lines);
    }
    if (version < 2) {
        effect.emitters[0].size = joined(old.sizeStart, old.sizeKeys, old.sizeEnd);
        effect.emitters[0].color = joined(old.colorStart, old.colorKeys, old.colorEnd);
    }
    for (const Bound& b : bound) {
        const Param* param = findParam(effect, b.param);
        if (!param) report(b.line, "no parameter named '" + b.param + "' (" + b.field->key + " is not multiplied)");
        else if (!bindable(*b.field, param->isColor))
            report(b.line, std::string(b.field->key) + " can't be multiplied by " + (param->isColor ? "the color " : "the number ") + b.param);
    }
    lineOf.resize(effect.emitters.size(), 1); // format 1 has no line for its emitter
    for (size_t i = 0; i < effect.emitters.size(); ++i) {
        const Emitter& e = effect.emitters[i];
        if (sourceMissing(effect, i)) report(lineOf[i], "emitter " + e.name + " is never played: no emitter '" + e.from + "' that the effect plays");
        if (!outOfRange) continue;
        std::vector<GraphProblem> graph;
        compile(e.graph, effect.params, &graph);
        for (const GraphProblem& p : graph) outOfRange->push_back({lineOf[i], "graph of emitter " + e.name + (p.node ? ", node " + std::to_string(p.node) : std::string()) + ": " + p.message});
        const bool runs = e.rate > 0.0f || !e.bursts.empty() || e.distance > 0.0f;
        if (e.count == 0 && !runs) outOfRange->push_back({lineOf[i], "emitter " + e.name + " has no particles (count, rate, bursts and distance are all 0)"});
        if (e.shape == Shape::Mesh && e.shapeMesh.empty()) outOfRange->push_back({lineOf[i], "emitter " + e.name + " has the shape mesh but no shapeMesh"});
        if (const char* why = gpuProblem(effect, i)) outOfRange->push_back({lineOf[i], "emitter " + e.name + " is not moved by the graphics card: " + why});
        if (e.draw == Draw::Mesh && e.model.empty()) outOfRange->push_back({lineOf[i], "emitter " + e.name + " is drawn as mesh but has no model"});
        if (!e.shader.empty() && !validName(e.shader)) outOfRange->push_back({lineOf[i], "'" + e.shader + "' can't name a shader (letters, digits, _ and -)"});
        if (!e.from.empty() && (!e.bursts.empty() || e.distance > 0.0f || e.loop == Loop::Yes || e.prewarm > 0.0f))
            outOfRange->push_back({lineOf[i], "emitter " + e.name + " is played by another: bursts, distance, loop and prewarm do nothing"});
        if (!e.from.empty() && e.rate > 0.0f && e.when != When::Birth) outOfRange->push_back({lineOf[i], "emitter " + e.name + ": a rate needs `when birth` (it follows a living particle)"});
        if (const int source = sourceOf(effect, i); source >= 0 && e.when == When::Collision && effect.emitters[static_cast<size_t>(source)].collide == Collide::None &&
            effect.emitters[static_cast<size_t>(source)].colliders.empty())
            outOfRange->push_back({lineOf[i], "emitter " + e.name + " waits for a collision, but " + e.from + " doesn't collide"});
    }
    if (effect.emitters.empty()) report(std::max(lineNo, 1), "no emitter: the effect draws nothing");
    return true;
}

} // namespace

bool parse(std::string_view text, Effect& effect, std::vector<Problem>* problems, std::vector<Problem>* outOfRange, const FindBase& findBase) {
    return parseAt(text, effect, problems, outOfRange, findBase, 0);
}

std::string baseOf(std::string_view text) {
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size());
        std::string_view line = trim(text.substr(start, end - start));
        start = end + 1;
        const std::string_view key = nextWord(line);
        if (key == "base") return std::string(line);
        if (key == "emitter") break;
    }
    return {};
}

std::string write(const Effect& effect, const Effect* base) {
    static const Effect nothing = [] {
        Effect e;
        e.emitters.clear();
        return e;
    }();
    const Effect& from = base && !effect.base.empty() ? *base : nothing;
    const auto baseEmitter = [&](const std::string& name) -> const Emitter* {
        for (const Emitter& e : from.emitters)
            if (e.name == name) return &e;
        return nullptr;
    };
    std::string out = std::string("# ") + kHeader + "\n" + effect.comment + "@format " + kFormatKind + " " + std::to_string(kFormatVersion) + "\n";
    if (!effect.tags.empty()) {
        out += "tags";
        for (const std::string& tag : effect.tags) out += " " + tag;
        out += "\n";
    }
    if (!effect.base.empty()) out += "base " + effect.base + "\n";
    for (const Param& p : effect.params)
        if (const Param* same = findParam(from, p.name); !same || !(*same == p)) out += "param " + paramText(p) + "\n";
    if (effect.priority != from.priority) out += "priority " + std::to_string(effect.priority) + "\n";
    if (effect.cap != from.cap) out += "cap " + std::to_string(effect.cap) + "\n";
    if (effect.reachFull != from.reachFull || effect.reachNone != from.reachNone) out += "reach " + floatText(effect.reachFull) + " " + floatText(effect.reachNone) + "\n";
    std::vector<std::string> usual, now; // the order without an `order` line, and the wanted one
    for (const Emitter& e : from.emitters) {
        if (std::any_of(effect.emitters.begin(), effect.emitters.end(), [&](const Emitter& x) { return x.name == e.name; })) usual.push_back(e.name);
        else out += "drop " + e.name + "\n";
    }
    for (const Emitter& e : effect.emitters) {
        now.push_back(e.name);
        if (!baseEmitter(e.name)) usual.push_back(e.name);
    }
    if (usual != now) {
        out += "order";
        for (const std::string& name : now) out += " " + name;
        out += "\n";
    }
    static const Emitter defaults;
    for (const Emitter& e : effect.emitters) {
        const Emitter* same = baseEmitter(e.name);
        std::string lines;
        for (const Field& f : fields()) {
            const std::string value = formatValue(e, f);
            if (value == formatValue(same ? *same : defaults, f)) continue;
            lines += std::string("  ") + f.key;
            if (f.kind != Kind::Graph || e.graph.empty()) lines += " " + value + "\n";
            else { // a line for each of its lines
                lines += "\n";
                for (size_t start = 0; start < value.size();) {
                    const size_t end = std::min(value.find('\n', start), value.size());
                    lines += "    " + value.substr(start, end - start) + "\n";
                    start = end + 1;
                }
            }
        }
        if (!same || !lines.empty() || !e.comment.empty()) out += "\n" + e.comment + "emitter " + e.name + "\n" + lines;
    }
    return out;
}

std::string copyEmitters(const Effect& effect, const std::vector<size_t>& emitters) {
    Effect part;
    part.emitters.clear();
    for (const size_t i : emitters) {
        if (i >= effect.emitters.size()) continue;
        part.emitters.push_back(effect.emitters[i]);
        std::vector<std::string> used = graphParams(effect.emitters[i].graph);
        for (const Binding& b : effect.emitters[i].bindings) used.push_back(b.param);
        for (const Param& p : effect.params) // a formula may name one too
            if (std::any_of(effect.emitters[i].graph.nodes.begin(), effect.emitters[i].graph.nodes.end(), [&](const GraphNode& n) { return n.kind == "formula" && n.text.find(p.name) != std::string::npos; })) used.push_back(p.name);
        for (const std::string& name : used)
            if (const Param* p = findParam(effect, name); p && !findParam(part, name)) part.params.push_back(*p);
    }
    return write(part);
}

int pasteEmitters(Effect& effect, std::string_view text, size_t before) {
    Effect part;
    if (text.find("@format effect ") == std::string_view::npos || !parse(text, part) || part.emitters.empty()) return -1;
    before = std::min(before, effect.emitters.size());
    std::vector<std::pair<std::string, std::string>> renamed;
    size_t place = before;
    for (Emitter& e : part.emitters) {
        const std::string name = freeEmitterName(effect, e.name);
        renamed.emplace_back(e.name, name);
        e.name = name;
        effect.emitters.insert(effect.emitters.begin() + static_cast<std::ptrdiff_t>(place++), e);
    }
    for (size_t i = before; i < place; ++i) // those that play each other still do
        for (const auto& [was, name] : renamed)
            if (effect.emitters[i].from == was) {
                effect.emitters[i].from = name;
                break;
            }
    for (Param& p : part.params)
        if (!findParam(effect, p.name)) effect.params.push_back(std::move(p));
    return static_cast<int>(before);
}

bool validName(std::string_view name) {
    if (name.empty() || name.size() > 64) return false;
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

bool validEffectName(std::string_view name) {
    for (;;) {
        const size_t slash = name.find('/');
        if (!validName(name.substr(0, slash))) return false;
        if (slash == std::string_view::npos) return true;
        name = name.substr(slash + 1);
    }
}

std::string freeEmitterName(const Effect& effect, std::string_view base) {
    std::string name(base);
    for (int i = 2; std::any_of(effect.emitters.begin(), effect.emitters.end(), [&](const Emitter& e) { return e.name == name; }); ++i) name = std::string(base) + std::to_string(i);
    return name;
}

} // namespace mkfx
