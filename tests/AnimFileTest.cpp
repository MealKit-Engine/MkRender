#include "AnimFile.h"
#include "CutsceneStage.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace mkrender::tool;

namespace {
int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) std::printf("FAILED line %d: %s\n", __LINE__, #x), ++g_failed; \
    } while (false)

// What is on a cutscene's timeline: read as the engine reads it, and only the changed line changes
void cutsceneTimeline() {
    using Kind = StageItem::Kind;
    const std::string old = "# intro\r\n@format cutscene 1\r\nfile models/a.glb\r\nblendOut 0.6\r\nevent 0 Start\r\n";
    StageFile f = stageFile(old);
    CHECK(f.cues.size() == 1 && f.cues[0].line == 4 && f.cues[0].name == "Start" && !f.staged() && f.end(3.0f) == 3.0f);
    StageItem late;
    late.at = 2.5f, late.name = "Whoosh";
    size_t line = 0;
    const std::string two = stageAdd(old, {}, late, &line);
    CHECK(two == old + "event 2.5 Whoosh\r\n" && line == 5); // an old file stays one
    CHECK(stageRemove(two, 5) == old);

    std::string t = stageAddTrack(old, "Mina", "models/mina.vrm");
    CHECK(t.find("@format cutscene 2\r\n") != std::string::npos && t.ends_with("actor Mina models/mina.vrm\r\n"));
    CHECK(stageAddTrack(t, "Mina", "models/b.glb") == t && stageAddTrack(t, "two words", "models/b.glb") == t);
    t = stageAddTrack(t, "Big Gate", {});
    StageItem key;
    key.kind = Kind::Key, key.at = 2.0f, key.position = {0, 0, 4};
    t = stageAdd(t, "Mina", key);
    key.at = 0.0f, key.position = {0, 0, 0}, key.turn = {0, 90, 0}, key.scale = 2.0f;
    t = stageAdd(t, "Mina", key);
    CHECK(t.find("mina.vrm\r\n  key 0 0 0 0 turn 0 90 0 scale 2\r\n  key 2 0 0 4\r\nobject Big Gate\r\n") != std::string::npos);
    StageItem hide;
    hide.kind = Kind::Hide, hide.at = 3.0f;
    t = stageAdd(t, "Big Gate", hide);
    CHECK(stageAdd(t, {}, hide) == t && stageAdd(t, "Nobody", hide) == t);
    StageItem said;
    said.kind = Kind::Subtitle, said.at = 1.0f, said.seconds = 2.5f, said.object = "Mina", said.name = "Hello there: you";
    t = stageAdd(t, {}, said);
    StageItem spark;
    spark.kind = Kind::Effect, spark.at = 0.5f, spark.seconds = 6.0f, spark.object = "Big Gate", spark.name = "spark";
    t = stageAdd(t, {}, spark);
    f = stageFile(t);
    CHECK(f.staged() && f.tracks.size() == 2 && f.tracks[0].actor() && !f.tracks[1].actor() && f.end(3.0f) == 6.5f && stageProblems(t).empty());
    CHECK(f.cues[2].name == "Hello there: you" && f.cues[2].object == "Mina" && f.cues[1].object == "Big Gate" && f.cues[1].seconds == 6.0f);
    for (const StageTrack& track : f.tracks) // what was read writes the same line
        for (const StageItem& i : track.items) CHECK(stageSet(t, i) == t);
    for (const StageItem& i : f.cues) CHECK(stageSet(t, i) == t);
    StageItem moved = f.cues[1];
    moved.name = "two words";
    CHECK(stageSet(t, moved) == t);
    CHECK(stageSmooth(stageSmooth(t, "Mina", false), "Mina", true) == t && !stageFile(stageSmooth(t, "Mina", false)).tracks[0].smooth);
    const std::string without = stageRemoveTrack(t, "Big Gate");
    CHECK(without.find("Gate") == std::string::npos && without.find("effect 0.5 spark for 6\r\n") != std::string::npos);
    CHECK(stageActorName(f, "models/mina.vrm") == "Mina2" && stageActorName(f, "models/old man.glb") == "Old_man");
    CHECK(cutsceneSet(t, "length", "4").find("blendOut 0.6\r\nlength 4\r\nevent 0") != std::string::npos);

    // The moment
    CHECK(stageVisible(f.tracks[1], 2.9f) && !stageVisible(f.tracks[1], 3.0f));
    StagePlace at;
    CHECK(!stagePlace(f.tracks[1], 1.0f, at) && stagePlace(f.tracks[0], 1.0f, at) && std::fabs(at.position.z - 2.0f) < 1e-5f && std::fabs(at.scale - 1.5f) < 1e-5f);
    CHECK(stagePlace(f.tracks[0], 0.0f, at) && mkrender::length(rotate(at.rotation, {0, 0, 1}) - mkrender::Vec3{1, 0, 0}) < 1e-5f);
    CHECK(stagePlace(f.tracks[0], 9.0f, at) && at.position.z == 4.0f);

    // Lines that say nothing are named, and the rest is read
    const std::string broken = "@format cutscene 2\nactor Mina\n  key 0 0 0 0\nobject Gate\n  key 1 2\n  dance 1\n  show 1\nsound x door\nsound 1 door at Gate\n  key 0 0 0 0\n";
    f = stageFile(broken);
    CHECK(f.tracks.size() == 1 && f.tracks[0].items.size() == 1 && f.cues.size() == 1 && f.cues[0].object == "Gate");
    const auto problems = stageProblems(broken);
    CHECK(problems.size() == 5 && problems[0].line == 2 && problems[1].line == 5 && problems[4].line == 10);
}
} // namespace

int main() {
    const std::string text = "@format anim 1\r\n# pawn\r\nstate move\r\n  blend speed\r\n    idle 0\r\n    run 3\r\n  event 0.25 Step # left\r\n  -> idle if speed < 0.3\r\n\r\nstate wave\r\n  clip wave\r\n  loop false\r\n  -> move if end";
    const auto states = animStates(text);
    CHECK(states.size() == 2);
    CHECK(states[0].uses("run") && states[0].uses("idle") && !states[0].uses("wave"));
    CHECK(states[0].events.size() == 1 && states[0].events[0].at == 0.25f && states[0].events[0].name == "Step");
    CHECK(states[1].uses("wave") && states[1].events.empty());

    // Only the changed line changes; its comment and line end stay
    std::string moved = animSetEvent(text, 0, 0, 0.5f, "Footstep");
    CHECK(moved.find("  event 0.5 Footstep # left\r\n") != std::string::npos);
    CHECK(animSetEvent(moved, 0, 0, 0.25f, "Step") == text);
    CHECK(animSetEvent(text, 0, 0, 0.5f, "two words") == text);

    // A second event goes after the first, a first one before the transitions; removing gives the file back
    const std::string two = animAddEvent(text, 0, 0.75f, "Step");
    CHECK(two.find("# left\r\n  event 0.75 Step\r\n  -> idle") != std::string::npos);
    CHECK(animRemoveEvent(two, 0, 1) == text);
    const std::string waved = animAddEvent(text, 1, 1.5f, "Hello");
    CHECK(waved.find("  loop false\r\n  event 1 Hello\r\n  -> move if end") != std::string::npos);
    CHECK(animRemoveEvent(waved, 1, 0) == text);

    // A state at the end of a file without a last line end
    const std::string bare = animAddEvent("state a\n  clip a", 0, 0.0f, "Go");
    CHECK(bare == "state a\n  clip a\n  event 0 Go\n");
    CHECK(animStates("").empty());
    CHECK(animAddEvent(text, 7, 0.0f, "Go") == text);
    // Cutscene files: seconds, and settings
    const std::string cut = "# intro\r\n@format cutscene 1\r\nfile models/a.glb\r\nblendOut 0.6\r\nevent 0 Start\r\n";
    CHECK(cutsceneValue(cut, "file") == "models/a.glb" && cutsceneValue(cut, "clip").empty());
    CHECK(cutsceneSet(cut, "blendOut", "1").find("\r\nblendOut 1\r\n") != std::string::npos);
    CHECK(cutsceneSet(cut, "clip", "fly").find("blendOut 0.6\r\nclip fly\r\nevent 0 Start") != std::string::npos);
    cutsceneTimeline();
    // A model held at a joint: z flipped like the palette, the object's transform on top, the joint's scale left out
    {
        const auto near = [](mkrender::Vec3 a, mkrender::Vec3 b) { return mkrender::length(a - b) < 1e-5f; };
        const float h = std::sqrt(0.5f);
        JointPose pose;
        pose.translation = {1, 2, 3};
        pose.rotation = {h, 0, 0, h}; // 90 degrees about glTF x: y to +z
        pose.scale = {0.01f, 0.01f, 0.01f};
        const mkrender::Quat turn{0, h, 0, h}; // the object, 90 degrees about y: z to x, x to -z
        JointPlace at = jointPlace(composeTrs(pose), {10, 0, 0}, {}, {1, 1, 1});
        CHECK(near(at.position, {11, 2, -3}));
        CHECK(near(rotate(at.rotation, {0, 1, 0}), {0, 0, -1}) && near(rotate(at.rotation, {1, 0, 0}), {1, 0, 0}));
        at = jointPlace(composeTrs(pose), {10, 0, 0}, turn, {2, 2, 2});
        CHECK(near(at.position, {4, 4, -2}));
        CHECK(near(rotate(at.rotation, {0, 1, 0}), {-1, 0, 0}) && near(rotate(at.rotation, {1, 0, 0}), {0, 0, -1}));
        // Half turns (the other branches of the matrix to quaternion step)
        for (const mkrender::Quat q : {mkrender::Quat{1, 0, 0, 0}, mkrender::Quat{0, 1, 0, 0}, mkrender::Quat{0, 0, 1, 0}}) {
            JointPose half;
            half.rotation = q;
            const mkrender::Quat got = jointPlace(composeTrs(half), {}, {}, {1, 1, 1}).rotation;
            const mkrender::Quat flipped{-q.x, -q.y, q.z, q.w}; // S·R·S
            for (const mkrender::Vec3 v : {mkrender::Vec3{1, 0, 0}, mkrender::Vec3{0, 1, 0}, mkrender::Vec3{0, 0, 1}})
                CHECK(near(rotate(got, v), rotate(flipped, v)));
        }
        Skeleton skeleton;
        skeleton.joints.resize(3);
        skeleton.joints[0].name = "hand", skeleton.joints[1].name = "arm", skeleton.joints[2].name = "hand";
        CHECK(jointNamed(skeleton, "hand", 2) == 2 && jointNamed(skeleton, "hand", 1) == 0);
        CHECK(jointNamed(skeleton, "arm", -1) == 1 && jointNamed(skeleton, "leg", 9) == -1);
    }
    if (!g_failed) std::printf("anim file tests passed\n");
    // The state preview's blend weights, as the engine's (AnimStates.cpp weightsOf)
    {
        const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-5f; };
        const auto one = animStates("state m\n  blend speed\n    run 3\n    idle 0\n    walk 1 # note\n    jog 1\n  blendIn 0.5\n");
        // A comment after a point makes the engine leave the line out; points are sorted, equal values keep their order
        CHECK(one[0].points.size() == 3 && one[0].points[0].clip == "idle" && one[0].points[1].clip == "jog" && one[0].points[2].clip == "run");
        CHECK(one[0].blendParam == "speed" && one[0].blendParam2.empty() && one[0].blendIn == 0.5f);
        auto w = animBlendWeights(one[0], -5.0f, 0.0f);
        CHECK(w.size() == 1 && w[0].point == 0 && w[0].weight == 1.0f);
        w = animBlendWeights(one[0], 9.0f, 0.0f);
        CHECK(w.size() == 1 && w[0].point == 2);
        w = animBlendWeights(one[0], 0.25f, 0.0f);
        CHECK(w.size() == 2 && w[0].point == 0 && near(w[0].weight, 0.75f) && w[1].point == 1 && near(w[1].weight, 0.25f));
        w = animBlendWeights(one[0], 2.0f, 0.0f);
        CHECK(w.size() == 2 && w[0].point == 1 && near(w[0].weight, 0.5f) && w[1].point == 2 && near(w[1].weight, 0.5f));
        w = animBlendWeights(one[0], 1.0f, 0.0f); // on a point
        CHECK(w.size() == 2 && near(w[0].weight, 0.0f) && w[1].point == 1 && near(w[1].weight, 1.0f));

        const auto two = animStates("state s\n\tblend x y\n\t\tb 2 0\n\t\ta 0 0\n\t\tc 0 1\n\tloop false\n\t-> s if x > 1 and end\n");
        CHECK(two[0].points.size() == 3 && two[0].points[0].clip == "b" && !two[0].loop); // 2D: the file's order
        CHECK(two[0].transitions.size() == 1 && two[0].transitions[0].when == "if x > 1 and end");
        w = animBlendWeights(two[0], 1.0f, 0.0f); // squared distances 1, 1, 2
        CHECK(w.size() == 3 && near(w[0].weight, 0.4f) && near(w[1].weight, 0.4f) && near(w[2].weight, 0.2f));
        w = animBlendWeights(two[0], 0.0f, 1.0f);
        CHECK(w.size() == 1 && w[0].point == 2 && w[0].weight == 1.0f);
    }
    // Playback: a cycle lasts the weighted mean of the clips' lengths, a new state fades in over its blendIn
    {
        const auto states = animStates("state m\n  blend v\n    a 0\n    b 2\nstate w\n  clip b\n  loop false\n  blendIn 0.5\n  rootMotion hips\n");
        Skeleton skeleton;
        skeleton.joints.resize(1);
        skeleton.joints[0].name = "hips";
        std::vector<AnimationClip> clips(2);
        for (int c = 0; c < 2; ++c) {
            clips[c].name = c ? "b" : "a";
            clips[c].frames = 2;
            clips[c].duration = c ? 3.0f : 1.0f;
            clips[c].poses.resize(2);
            for (auto& p : clips[c].poses) p.translation = {c ? 4.0f : 2.0f, c ? 4.0f : 2.0f, 0.0f};
        }
        AnimPreview preview;
        preview.advance(states, clips, {{"v", 1.0f}}, 0.5f);
        CHECK(std::fabs(preview.phase - 0.25f) < 1e-5f); // 2 s a cycle
        std::vector<mkrender::tool::JointPose> pose;
        preview.pose(states, skeleton, clips, pose);
        CHECK(std::fabs(pose[0].translation.x - 3.0f) < 1e-5f);
        preview.go(states, 1);
        preview.advance(states, clips, {{"v", 1.0f}}, 0.25f);
        CHECK(preview.from == 0 && std::fabs(preview.fade - 0.5f) < 1e-5f && std::fabs(preview.fromPhase - 0.375f) < 1e-5f);
        preview.pose(states, skeleton, clips, pose); // half way: from (3, 3) to the root motion state's (0, 4)
        CHECK(std::fabs(pose[0].translation.x - 1.5f) < 1e-5f && std::fabs(pose[0].translation.y - 3.5f) < 1e-5f);
        preview.advance(states, clips, {}, 10.0f);
        CHECK(preview.phase == 1.0f && preview.fade == 1.0f); // not looping: it stays at the end
    }
    // Layers: the engine's rules (module-asset AssetTests animation_layers has the same numbers)
    {
        const std::string file = "state run\n  clip run\nlayer upper\n  mask spine\n  mask arm 0.5\n  weight aiming\nstate none\n  empty\n  blendIn 0.5\n"
                                 "state shoot\n  clip shoot\n  blendIn 0.5\nlayer aim\n  additive shoot\nstate run\n  clip up\n";
        std::vector<AnimFileLayer> layers;
        const auto states = animStates(file, &layers);
        CHECK(states.size() == 4 && layers.size() == 2 && states[0].layer == -1 && states[1].layer == 0 && states[2].layer == 0 && states[3].layer == 1);
        CHECK(states[1].empty && !states[2].empty && layers[0].mask.size() == 2 && layers[0].mask[1].second == 0.5f && layers[0].weightParam == "aiming");
        CHECK(layers[1].additive && layers[1].additiveFrom == "shoot" && layers[1].mask.empty() && layers[1].weight == 1.0f);
        // An event of the last state before a layer stays in front of the layer
        CHECK(animAddEvent(file, 0, 0.5f, "Step").starts_with("state run\n  clip run\n  event 0.5 Step\nlayer upper\n"));
        Skeleton skeleton;
        skeleton.joints.resize(4);
        const std::pair<const char*, int> joints[] = {{"hips", -1}, {"spine", 0}, {"arm", 1}, {"leg", 0}};
        for (size_t j = 0; j < 4; ++j) skeleton.joints[j].name = joints[j].first, skeleton.joints[j].parent = joints[j].second;
        std::vector<AnimationClip> clips(3);
        const std::pair<const char*, float> places[] = {{"run", 1.0f}, {"shoot", 5.0f}, {"up", 9.0f}};
        for (size_t c = 0; c < 3; ++c) {
            clips[c].name = places[c].first;
            clips[c].frames = 2;
            clips[c].duration = 1.0f;
            clips[c].poses.resize(8);
            for (auto& p : clips[c].poses) p.translation.x = places[c].second;
        }
        AnimPreview base, upper, aim;
        upper.state = upper.from = 1;
        aim.state = aim.from = 3;
        std::vector<mkrender::tool::JointPose> pose;
        const auto is = [&](float hips, float spine, float arm, float leg) {
            const float want[] = {hips, spine, arm, leg};
            for (size_t j = 0; j < 4; ++j)
                if (std::fabs(pose[j].translation.x - want[j]) > 1e-4f) return false;
            return true;
        };
        const auto posed = [&](float weight) {
            base.pose(states, skeleton, clips, pose);
            upper.poseLayer(states, layers[0], weight, skeleton, clips, pose);
        };
        posed(1.0f);
        CHECK(is(1, 1, 1, 1)); // empty
        upper.go(states, 2);
        upper.advance(states, clips, {}, 0.25f);
        posed(1.0f);
        CHECK(is(1, 3, 2, 1)); // half faded in, the arm at half of that
        upper.advance(states, clips, {}, 0.125f);
        upper.go(states, 1); // back before it was in: it goes out from there
        posed(1.0f);
        CHECK(is(1, 4, 2.5f, 1));
        upper.go(states, 2);
        upper.advance(states, clips, {}, 1.0f);
        posed(0.5f);
        CHECK(is(1, 3, 2, 1));
        base.pose(states, skeleton, clips, pose);
        aim.poseLayer(states, layers[1], 0.5f, skeleton, clips, pose);
        CHECK(is(3, 3, 3, 3)); // half of up - shoot on top
    }
    // What an effect's events say at a moment
    {
        const std::vector<AnimFileEvent> events{{0, 0.2f, "On"}, {0, 0.6f, "Off"}};
        const auto on = [&](float phase, bool loop, const char* from = "On", const char* to = "Off") { return animEventOn({{&events, phase, loop}}, from, to); };
        CHECK(!on(0.1f, true) && on(0.3f, true) && !on(0.7f, true) && on(0.3f, false) && !on(0.1f, false) && on(0.0f, false, "", ""));
        CHECK(on(0.1f, true, "Off", "On") && !on(0.1f, false, "Off", "On") && on(0.9f, false, "On", "") && !on(0.9f, true, "Never", ""));
        AnimFileState once;
        once.points = {{"c"}}, once.loop = false, once.speed = 2.0f;
        std::vector<AnimationClip> clips(1);
        clips[0].name = "c", clips[0].duration = 1.0f;
        AnimPreview p;
        p.phase = 0.5f;
        CHECK(p.rewind({once}, clips, 0.2f) && std::fabs(p.phase - 0.1f) < 1e-5f && !p.rewind({once}, clips, 0.2f));
        once.loop = true;
        p.phase = 0.1f;
        CHECK(p.rewind({once}, clips, 0.2f) && std::fabs(p.phase - 0.7f) < 1e-5f);
    }
    // Transitions: read as the engine reads them, the first that passes wins, and an edit changes only its line
    {
        AnimWhen w;
        CHECK(animWhen("if speed > 0.5 and !air and end", w) && w.all.size() == 3 && w.all[1].op == AnimCondition::Less && w.all[2].op == AnimCondition::End);
        CHECK(animWhen("on push", w) && w.trigger == "push");
        CHECK(!animWhen("if speed >", w) && !animWhen("on a b", w) && !animWhen("when x", w) && !animWhen("if a and", w) && !animWhen("if x = 1", w));
        CHECK(animWhenTyped(" speed  >= 2 ") == "if speed >= 2" && animWhenTyped("on push") == "on push" && animWhenTyped("if end") == "if end");
        CHECK(animWhenTyped("speed>0.5").empty() && animWhenTyped("").empty() && animWhenTyped("a # b").empty() && animWhenTyped("a\nstate x").empty());

        const std::string machine = "@format anim 1\r\nstate idle\r\n  clip idle\r\n  -> move if speed > 0.6\r\n  # note\r\n  -> wave on push\r\n\r\nstate move\r\n"
                                    "  blend speed\r\n    idle 0\r\n    run 3\r\nstate wave\r\n  clip wave\r\n  loop false\r\n  -> idle if end\r\nlayer up\r\n  mask spine\r\nstate none\r\n  empty";
        const auto m = animStates(machine);
        CHECK(m.size() == 4 && m[0].transitions.size() == 2 && m[3].layer == 0);
        size_t to = 99;
        CHECK(animTaken(m, 0, 0.0f, {}, {}, &to) == -1);
        CHECK(animTaken(m, 0, 0.0f, {{"speed", 1.0f}}, {"push"}, &to) == 0 && to == 1); // priority: the first line
        CHECK(animTaken(m, 0, 0.0f, {}, {"push"}, &to) == 1 && to == 2);
        CHECK(animTaken(m, 2, 0.9f, {}, {}, &to) == -1 && animTaken(m, 2, 1.0f, {}, {}, &to) == 0 && to == 0);

        const std::string added = animAddTransition(machine, 1, "idle", "if speed < 0.4");
        CHECK(added.find("    run 3\r\n  -> idle if speed < 0.4\r\nstate wave") != std::string::npos);
        CHECK(animStates(added)[1].transitions.size() == 1 && animStates(added)[1].points.size() == 2);
        CHECK(animRemoveTransition(added, 1, 0) == machine);
        CHECK(animAddTransition(machine, 1, "move", "on x") == machine);  // itself
        CHECK(animAddTransition(machine, 1, "none", "on x") == machine);  // another layer's
        CHECK(animAddTransition(machine, 1, "idle", "if x >") == machine);
        const std::string last = animAddTransition(machine, 3, "none", "on x");
        CHECK(last == machine); // its only state
        const std::string set = animSetTransition(machine, 0, 1, "move", "on go");
        CHECK(set.find("  # note\r\n  -> move on go\r\n") != std::string::npos);
        CHECK(animSetTransition(set, 0, 1, "wave", "on push") == machine);
        const std::string swapped = animMoveTransition(machine, 0, 1, -1);
        CHECK(swapped.find("  -> wave on push\r\n  # note\r\n  -> move if speed > 0.6\r\n") != std::string::npos);
        CHECK(animMoveTransition(swapped, 0, 0, 1) == machine);
        CHECK(animMoveTransition(machine, 0, 0, -1) == machine && animMoveTransition(machine, 0, 1, 1) == machine);
    }
    return g_failed ? 1 : 0;
}
