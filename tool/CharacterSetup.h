#pragma once

#include "Model.h"
#include "SceneFile.h"

#include <string>
#include <string_view>
#include <vector>

// Makes a model somebody dropped in a character of the game: what one would otherwise do by hand in six files, and a list of what is left to do.
// Everything it does is a change of a text file the other windows edit too, so nothing here is special about the result:
//   <model>.import         animation files whose clips the character lacks, a standing capsule to collide with, hair that swings (a VRM brings its own)
//   view.tuning            the game's setting for the character's model
//   animation/<set>.anim   jumping, falling and landing, when the states don't know the ground yet
//   game.tuning            the height of the game's body
//   materials/*.material   toon shading, for a model that brings none
//   the start scene        light and tone mapping that show painted colors (setAnimeLook)
// How the game is set up is read from its own files: the settings are the MEALKIT_FIELD lines of source/view/ViewTuning.h and source/sim/Tuning.h.
// No window, no GPU. plan() changes nothing; apply() writes and undo() takes it back.
namespace mkrender::tool::character {

// What the setup needs to know of the model
struct Facts {
    std::string path; // relative to assets
    VrmAbout vrm;     // version 0: not a VRM
    f32 height = 0.0f, radius = 0.3f; // standing, meters, import scale included
    u32 triangles = 0, materials = 0, toonMaterials = 0, unlitMaterials = 0;
    u32 textureSize = 0; // the longest side
    std::vector<std::string> materialNames; // as in the file
    Skeleton skeleton;
    std::vector<std::string> clips, shapeKeys; // names. clips: also of its animation files
    bool human() const { return !skeleton.human.empty(); }
};
Facts factsOf(const std::string& path, const ModelData& model, const VrmAbout& vrm);
// Bones a person can't do without that the skeleton doesn't have (names of VRM 1.0). Empty for no human at all
std::vector<std::string> missingBones(const Skeleton& skeleton);
// Joints hair, tails and skirts hang from, by their names: the topmost ones, which take along all below them
std::vector<std::string> looseJoints(const Skeleton& skeleton);

// A setting of the game that says which model a character has, with the ones that belong to it
struct Slot {
    std::string model;   // "pawn.playerModel": the line in view.tuning
    std::string label;   // what the game's code calls it
    std::string set;     // the setting for its animation states ("pawn.playerAnimSet")
    std::string setName; // its value now
    std::string now;     // the model it has now, "" none
    std::string foot;    // body center to the feet, "" when the game has no such setting
    std::string paint;   // "pawn.tint" or "character.playerColor": whether players are told apart by painting the model, "" unknown
};
// Settings of a MEALKIT_STRUCT, those of the structs inside it too ("camera.farPlane")
struct Setting {
    std::string key, type, value, label; // value: as in the code
};
std::vector<Setting> settings(std::string_view header, std::string_view rootStruct);
// The ones for characters, the player's first
std::vector<Slot> slots(std::string_view viewTuningHeader, std::string_view viewTuning);
std::vector<Slot> projectSlots(const std::string& project);

// Text with "key value" set: its line, or a new one at the end. Line ends stay as they are
std::string setLine(std::string text, std::string_view key, std::string_view value);
std::string lineValue(std::string_view text, std::string_view key, std::string_view otherwise = {});
// Animation states with states for the air; the same text when they have one already, or nothing to add it to
std::string addAirStates(const std::string& anim);
// The states a game without any gets
std::string firstStates();

struct Options {
    std::string slot;       // Slot::model; empty: only the model itself is set up, the game doesn't get it
    bool animations = true;
    bool air = true;        // jump, fall and land
    bool collision = true;
    bool hair = true;       // swinging, for a model that isn't a VRM
    bool toon = true;       // for a model without toon materials
    bool body = true;       // the game's body as tall as the character
    bool scene = true;      // the start scene's light
    bool openScene = false; // the start scene is open in the editor, which changes it itself
};

struct Change {
    std::string file;          // relative to the project
    std::string before, after; // texts
    bool existed = false;
    std::string copyOf;        // a file (full path) to copy instead
};
struct Note {
    enum Kind { Done, Hand, Info } kind = Done; // Hand: somebody has to look at it
    std::string id; // one word, for the window's buttons and the tests
    std::string text; // in the tool's language
};
struct Plan {
    std::vector<Change> changes;
    std::vector<Note> notes;
    bool sceneLook = false; // Options::openScene: the editor should give its scene the look
    std::string error;
};
Plan plan(const std::string& project, const Facts& facts, const Options& options);
// "" or why it stopped; files written before that are put back
std::string apply(const std::string& project, const std::vector<Change>& changes);
// Puts back what apply wrote. A file that changed since is left alone: its name is in kept
std::string undo(const std::string& project, const std::vector<Change>& changes, std::vector<std::string>& kept);

} // namespace mkrender::tool::character
